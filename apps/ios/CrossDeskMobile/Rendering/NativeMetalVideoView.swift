import AVFoundation
import AVKit
import CoreMedia
import CoreVideo
import SwiftUI
import UIKit

/// Presents decoded NV12 frames through iOS's native video display path.
///
/// `AVSampleBufferDisplayLayer` handles YUV conversion and drawable scheduling
/// itself. This avoids the Core Image -> MTKView path, which can remain black
/// on a physical device even though VideoToolbox is producing valid frames.
struct NativeVideoView: UIViewRepresentable {
    @Environment(\.scenePhase) private var scenePhase
    let pixelBuffer: CVPixelBuffer?
    let frameID: UInt64
    let captureUptime: TimeInterval
    let onFrameSubmitted: (UInt64, TimeInterval) -> Void
    let pictureInPicture: RemotePictureInPicture

    func makeUIView(context: Context) -> SampleBufferVideoView {
        SampleBufferVideoView(frame: .zero)
    }

    func updateUIView(_ uiView: SampleBufferVideoView, context: Context) {
        pictureInPicture.attach(uiView)
        // Background frames go straight from the RTC delegate to the display
        // layer: SwiftUI does not promise view updates while backgrounded.
        guard scenePhase != .background, !pictureInPicture.isPaused else { return }
        if uiView.display(pixelBuffer, isActive: true) {
            onFrameSubmitted(frameID, captureUptime)
        }
    }

    static func dismantleUIView(_ uiView: SampleBufferVideoView, coordinator: ()) {
        _ = uiView.display(nil, isActive: false)
    }
}

/// Uses actual live remote video for background playback, including when muted.
/// Closing/pausing PiP removes that background execution opportunity; it does
/// not fabricate silent audio or repeatedly request background task time.
final class RemotePictureInPicture: NSObject, AVPictureInPictureControllerDelegate,
                                    AVPictureInPictureSampleBufferPlaybackDelegate {
    private static let automaticStartKey = "crossdesk.mobile.auto-picture-in-picture"
    /// Off by default: this fork keeps picture in picture manual, entered from
    /// the session menu, unless the user asks for it.
    @Published var automaticStartEnabled = UserDefaults.standard.object(forKey: automaticStartKey) as? Bool ?? false {
        didSet {
            UserDefaults.standard.set(automaticStartEnabled, forKey: Self.automaticStartKey)
            updateController()
        }
    }

    private let audioQueue: DispatchQueue
    private var controller: AVPictureInPictureController?
    private var videoView: SampleBufferVideoView?
    private var sessionActive = false
    private var starting = false
    private var paused = false
    private var userRequested = false
    private var readinessTimer: Timer?
    private var startDeadline: DispatchWorkItem?
    var requestFrame: (() -> Void)?
    var restoreInterface: (() -> Bool)?
    var playbackChanged: ((Bool) -> Void)?
    /// Fired only for a user-requested window, once it is actually on screen.
    var didStart: (() -> Void)?
    var didStop: (() -> Void)?
    var failed: (() -> Void)?

    init(audioQueue: DispatchQueue) {
        self.audioQueue = audioQueue
        super.init()
    }

    var isRendering: Bool {
        sessionActive && !paused && (starting || controller?.isPictureInPictureActive == true)
    }
    var isPaused: Bool { paused && controller?.isPictureInPictureActive == true }
    /// True while the system window is on screen.
    var isActive: Bool { controller?.isPictureInPictureActive == true }

    func attach(_ view: SampleBufferVideoView) {
        guard sessionActive, videoView !== view else { return }
        removeController()
        videoView = view
    }

    func beginSession() {
        guard !sessionActive else { return }
        sessionActive = true
    }

    private func updateController() {
        // The inline auto-start flag alone does not unregister full-screen video from PiP.
        guard automaticStartEnabled, sessionActive else {
            removeController()
            return
        }
        guard controller == nil, let videoView, AVPictureInPictureController.isPictureInPictureSupported() else { return }
        // PiP needs audio even when muted. Serialize activation with playback
        // and disconnect so the first frame never waits on AVAudioSession.
        audioQueue.async { [weak self, weak videoView] in
            if !CrossDeskRTCBridge.activatePlaybackAudio() {
                NSLog("CrossDesk could not activate Picture in Picture audio session")
            }
            DispatchQueue.main.async {
                guard let self, let videoView, self.videoView === videoView,
                      self.sessionActive, self.automaticStartEnabled, self.controller == nil else { return }
                self.installController(for: videoView)
            }        }
    }

    private func installController(for videoView: SampleBufferVideoView) {
        let source = AVPictureInPictureController.ContentSource(
            sampleBufferDisplayLayer: videoView.videoLayer, playbackDelegate: self)
        let controller = AVPictureInPictureController(contentSource: source)
        self.controller = controller
        controller.delegate = self
        controller.requiresLinearPlayback = true
        controller.canStartPictureInPictureAutomaticallyFromInline = true
        controller.invalidatePlaybackState()
    }

    private func removeController() {
        let previous = controller
        controller = nil
        starting = false
        paused = false
        previous?.delegate = nil
        previous?.canStartPictureInPictureAutomaticallyFromInline = false
        previous?.stopPictureInPicture()
        previous?.contentSource = nil    }

    func endSession() {
        sessionActive = false
        starting = false
        paused = false
        userRequested = false
        controller?.canStartPictureInPictureAutomaticallyFromInline = false
        controller?.stopPictureInPicture()
        controller?.invalidatePlaybackState()
        teardownController()
        _ = videoView?.display(nil, isActive: false)
        videoView = nil
    }

    func didBecomeActive() {
        paused = false
        if controller?.isPictureInPictureActive == true { controller?.stopPictureInPicture() }
        controller?.invalidatePlaybackState()
        playbackChanged?(true)
    }

    /// PiP is entered from the session menu. `startPictureInPicture` is a no-op
    /// unless the system reports it is possible, so the caller can offer the
    /// menu item unconditionally and let this report whether it took.
    @discardableResult
    func start() -> Bool {
        guard sessionActive, let view = videoView,
              !(controller?.isPictureInPictureActive ?? false) else { return false }
        if controller == nil { makeController(for: view) }
        guard let controller else { return false }
        userRequested = true
        starting = true
        attemptStart()
        if controller.isPictureInPictureActive { return true }
        // A controller built for this tap is not ready immediately. Watching
        // isPictureInPicturePossible alone is not enough: the property can flip
        // before the observation is installed, which made the first tap do
        // nothing while the second one worked. Poll it instead.
        startReadinessTimer()
        return true
    }

    private func attemptStart() {
        guard let controller, userRequested, sessionActive,
              !controller.isPictureInPictureActive,
              controller.isPictureInPicturePossible else { return }
        stopReadinessTimer()
        controller.startPictureInPicture()
    }

    private func startReadinessTimer() {
        stopReadinessTimer()
        let timer = Timer.scheduledTimer(withTimeInterval: 0.2, repeats: true) { [weak self] _ in
            guard let self else { return }
            self.attemptStart()
            if self.controller?.isPictureInPictureActive == true || !self.userRequested {
                self.stopReadinessTimer()
            }
        }
        readinessTimer = timer
        startDeadline?.cancel()
        let deadline = DispatchWorkItem { [weak self] in
            guard let self, self.controller?.isPictureInPictureActive != true else { return }
            self.stopReadinessTimer()
            self.starting = false
            self.userRequested = false
            self.failed?()
        }
        startDeadline = deadline
        DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: deadline)
    }

    private func stopReadinessTimer() {
        readinessTimer?.invalidate()
        readinessTimer = nil
        startDeadline?.cancel()
        startDeadline = nil
    }

    private func makeController(for view: SampleBufferVideoView) {
        guard AVPictureInPictureController.isPictureInPictureSupported() else { return }
        let source = AVPictureInPictureController.ContentSource(
            sampleBufferDisplayLayer: view.videoLayer, playbackDelegate: self)
        let controller = AVPictureInPictureController(contentSource: source)
        controller.delegate = self
        controller.requiresLinearPlayback = true
        controller.canStartPictureInPictureAutomaticallyFromInline = false
        self.controller = controller
    }

    private func teardownController() {
        stopReadinessTimer()
        controller?.delegate = nil
        if controller?.isPictureInPictureActive == true { controller?.stopPictureInPicture() }
        controller = nil
    }

    /// Some iOS versions still promote an active sample-buffer layer to PiP as
    /// the app backgrounds, even with the automatic flag off. If the user never
    /// asked for a window, close it rather than leave live-stream chrome over
    /// the home screen.
    func enforceManualOnly() {
        guard !userRequested, controller?.isPictureInPictureActive == true else { return }
        controller?.stopPictureInPicture()
    }

    @discardableResult
    func display(_ buffer: CVPixelBuffer) -> Bool {
        guard isRendering else { return false }
        return videoView?.display(buffer, isActive: true) ?? false
    }

    func pictureInPictureControllerWillStartPictureInPicture(_ controller: AVPictureInPictureController) {
        guard self.controller === controller, sessionActive else { return }
        starting = true
        requestFrame?()
    }

    func pictureInPictureControllerDidStartPictureInPicture(_ controller: AVPictureInPictureController) {
        guard self.controller === controller else { return }
        starting = false
        // The menu item is the only way in. Anything the system opens by itself
        // is closed here, so leaving the app can never leave a window up.
        guard sessionActive, userRequested else {
            stopReadinessTimer()
            controller.stopPictureInPicture()
            return
        }
        stopReadinessTimer()
        requestFrame?()
        didStart?()
    }

    func pictureInPictureController(_ controller: AVPictureInPictureController,
                                   failedToStartPictureInPictureWithError error: Error) {
        guard self.controller === controller else { return }
        starting = false
        stopReadinessTimer()
        NSLog("CrossDesk Picture in Picture could not start: %@", error.localizedDescription)
        failed?()
    }

    func pictureInPictureControllerDidStopPictureInPicture(_ controller: AVPictureInPictureController) {
        guard self.controller === controller else { return }
        starting = false
        paused = false
        userRequested = false
        stopReadinessTimer()
        playbackChanged?(true)
        didStop?()
        // Drop the controller once the window is gone, so a later backgrounding
        // cannot revive it.
        DispatchQueue.main.async { [weak self] in self?.teardownController() }
    }

    func pictureInPictureController(_ controller: AVPictureInPictureController,
                                   restoreUserInterfaceForPictureInPictureStopWithCompletionHandler completion: @escaping (Bool) -> Void) {
        completion(sessionActive && (restoreInterface?() ?? false))
    }

    func pictureInPictureController(_ controller: AVPictureInPictureController, setPlaying playing: Bool) {
        paused = !playing
        playbackChanged?(playing)
        if playing { requestFrame?() }
        controller.invalidatePlaybackState()
    }

    func pictureInPictureControllerTimeRangeForPlayback(_ controller: AVPictureInPictureController) -> CMTimeRange {
        // An infinite range tells the system this is live, and it then draws the
        // LIVE badge plus skip controls that cannot mean anything for a desktop.
        // A finite range drops that chrome in exchange for a progress bar that
        // cannot seek, which is the trade the user picked.
        sessionActive
            ? CMTimeRange(start: .zero, duration: CMTime(seconds: 3600, preferredTimescale: 600))
            : .invalid
    }

    func pictureInPictureControllerIsPlaybackPaused(_ controller: AVPictureInPictureController) -> Bool {
        !sessionActive || paused
    }

    func pictureInPictureController(_ controller: AVPictureInPictureController,
                                   didTransitionToRenderSize newRenderSize: CMVideoDimensions) { }

    func pictureInPictureController(_ controller: AVPictureInPictureController,
                                   skipByInterval skipInterval: CMTime, completion: @escaping () -> Void) {
        completion() // Live desktop video has no seekable history.
    }
}

final class SampleBufferVideoView: UIView {
    override class var layerClass: AnyClass {
        AVSampleBufferDisplayLayer.self
    }

    var videoLayer: AVSampleBufferDisplayLayer {
        layer as! AVSampleBufferDisplayLayer
    }

    private var lastPixelBuffer: CVPixelBuffer?
    private var renderingActive = false
    private var submittedFrames: UInt64 = 0
    private var droppedFrames: UInt64 = 0

    override init(frame: CGRect) {
        super.init(frame: frame)
        configureLayer()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        configureLayer()
    }

    private func configureLayer() {
        backgroundColor = .black
        isOpaque = true
        videoLayer.backgroundColor = UIColor.black.cgColor
        // The SwiftUI host gives this view the exact aspect-fit video rect.
        // Filling that rect avoids a second, independently rounded aspect-fit
        // calculation inside AVSampleBufferDisplayLayer. That rounding becomes
        // visibly amplified when the remote desktop is zoomed up to 10x.
        videoLayer.videoGravity = .resize
        var timebase: CMTimebase?
        if CMTimebaseCreateWithSourceClock(allocator: kCFAllocatorDefault,
                                          sourceClock: CMClockGetHostTimeClock(),
                                          timebaseOut: &timebase) == noErr, let timebase {
            CMTimebaseSetTime(timebase, time: CMClockGetTime(CMClockGetHostTimeClock()))
            CMTimebaseSetRate(timebase, rate: 1)
            videoLayer.controlTimebase = timebase
        }
    }

    /// True only when a new buffer was submitted; no presentation timestamp is
    /// exposed by this display layer, so latency ends at submission like the
    /// desktop renderer's submission fallback.
    func display(_ pixelBuffer: CVPixelBuffer?, isActive: Bool) -> Bool {
        if renderingActive != isActive {
            renderingActive = isActive
            // Backgrounding can invalidate the display layer without changing
            // the retained frame. Clear the queue and allow that frame to be
            // submitted again when the scene becomes active.
            lastPixelBuffer = nil
            videoLayer.flushAndRemoveImage()
        }

        guard let pixelBuffer else {
            lastPixelBuffer = nil
            submittedFrames = 0
            droppedFrames = 0
            videoLayer.flushAndRemoveImage()
            return false
        }
        guard renderingActive else { return false }

        // Check recovery before deduplicating frames: a failed layer may need
        // to display the same buffer again even if no new decoded frame arrives.
        if videoLayer.status == .failed || videoLayer.requiresFlushToResumeDecoding {
            NSLog("CrossDesk video layer failed: %@",
                  videoLayer.error?.localizedDescription ?? "unknown error")
            videoLayer.flush()
            lastPixelBuffer = nil
        }

        // SwiftUI can refresh for unrelated status fields. Only deduplicate a
        // frame after it was actually submitted to a healthy, active layer.
        guard lastPixelBuffer !== pixelBuffer else { return false }

        // Never let AVSampleBufferDisplayLayer turn temporary rendering
        // pressure into seconds of latency. Its queued buffers are already
        // stale by the time it stops accepting more data, so discard them and
        // present the newest decoded IOSurface instead.
        if !videoLayer.isReadyForMoreMediaData {
            droppedFrames &+= 1
            videoLayer.flush()
            if droppedFrames == 1 || droppedFrames.isMultiple(of: 300) {
                NSLog("CrossDesk dropped stale display frames: %llu",
                      droppedFrames)
            }
        }
        guard videoLayer.isReadyForMoreMediaData else { return false }

        var formatDescription: CMVideoFormatDescription?
        guard CMVideoFormatDescriptionCreateForImageBuffer(
            allocator: kCFAllocatorDefault,
            imageBuffer: pixelBuffer,
            formatDescriptionOut: &formatDescription
        ) == noErr, let formatDescription else {
            NSLog("CrossDesk could not create a video format description")
            return false
        }

        var timing = CMSampleTimingInfo(
            duration: .invalid,
            presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()),
            decodeTimeStamp: .invalid
        )
        var sampleBuffer: CMSampleBuffer?
        guard CMSampleBufferCreateReadyWithImageBuffer(
            allocator: kCFAllocatorDefault,
            imageBuffer: pixelBuffer,
            formatDescription: formatDescription,
            sampleTiming: &timing,
            sampleBufferOut: &sampleBuffer
        ) == noErr, let sampleBuffer else {
            NSLog("CrossDesk could not create a video sample buffer")
            return false
        }

        if let attachments = CMSampleBufferGetSampleAttachmentsArray(
            sampleBuffer,
            createIfNecessary: true
        ), CFArrayGetCount(attachments) > 0 {
            let attachment = unsafeBitCast(
                CFArrayGetValueAtIndex(attachments, 0),
                to: CFMutableDictionary.self
            )
            CFDictionarySetValue(
                attachment,
                Unmanaged.passUnretained(kCMSampleAttachmentKey_DisplayImmediately).toOpaque(),
                Unmanaged.passUnretained(kCFBooleanTrue).toOpaque()
            )
        }

        videoLayer.enqueue(sampleBuffer)
        lastPixelBuffer = pixelBuffer
        submittedFrames &+= 1
        if submittedFrames == 1 || submittedFrames.isMultiple(of: 300) {
            NSLog("CrossDesk presented video frame %llu (%zu x %zu)",
                  submittedFrames,
                  CVPixelBufferGetWidth(pixelBuffer),
                  CVPixelBufferGetHeight(pixelBuffer))
        }
        if submittedFrames == 1 {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
                guard let self else { return }
                NSLog("CrossDesk video layer status=%ld error=%@",
                      self.videoLayer.status.rawValue,
                      self.videoLayer.error?.localizedDescription ?? "none")
            }
        }
        return true
    }
}
