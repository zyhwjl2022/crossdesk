import GameController
import SwiftUI
import UIKit

enum RemoteVideoGeometry {
    private static func pixelAligned(_ rect: CGRect) -> CGRect {
        let scale = max(UIScreen.main.scale, 1)
        let minX = (rect.minX * scale).rounded() / scale
        let minY = (rect.minY * scale).rounded() / scale
        let maxX = (rect.maxX * scale).rounded() / scale
        let maxY = (rect.maxY * scale).rounded() / scale
        return CGRect(x: minX, y: minY,
                      width: max(0, maxX - minX),
                      height: max(0, maxY - minY))
    }

    static func aspectFitRect(containerSize: CGSize,
                              videoSize: CGSize) -> CGRect? {
        guard containerSize.width > 0, containerSize.height > 0,
              videoSize.width > 0, videoSize.height > 0 else { return nil }
        let videoAspect = videoSize.width / videoSize.height
        let containerAspect = containerSize.width / containerSize.height
        if videoAspect > containerAspect {
            let height = containerSize.width / videoAspect
            return pixelAligned(
                CGRect(x: 0, y: (containerSize.height - height) / 2,
                       width: containerSize.width, height: height)
            )
        }
        let width = containerSize.height * videoAspect
        return pixelAligned(
            CGRect(x: (containerSize.width - width) / 2, y: 0,
                   width: width, height: containerSize.height)
        )
    }

    static func transformedRect(containerSize: CGSize,
                                videoSize: CGSize,
                                scale: CGFloat,
                                offset: CGSize) -> CGRect? {
        guard let baseRect = aspectFitRect(containerSize: containerSize,
                                           videoSize: videoSize) else {
            return nil
        }
        // SwiftUI scales the video around the center of its own pixel-aligned
        // frame. That center can differ fractionally from the container center
        // after edge alignment, and the difference is amplified at 10x.
        let center = CGPoint(x: baseRect.midX, y: baseRect.midY)
        return CGRect(
            x: center.x + (baseRect.minX - center.x) * scale + offset.width,
            y: center.y + (baseRect.minY - center.y) * scale + offset.height,
            width: baseRect.width * scale,
            height: baseRect.height * scale
        )
    }

    /// Panning follows the pointer only once the desktop is actually zoomed in;
    /// at 1x the whole picture is visible, so moving it would just be drift.
    static func canPanForPointer(scale: CGFloat, fixedPicture: Bool) -> Bool {
        scale > 1.001 && !fixedPicture
    }

    /// Never pull an edge of the picture away from the surface: the pan stops at
    /// the image boundary instead of revealing empty space.
    static func boundedPointerPan(_ delta: CGSize, video: CGRect, surface: CGRect) -> CGSize {
        CGSize(width: min(max(delta.width, min(0, surface.maxX - video.maxX)),
                          max(0, surface.minX - video.minX)),
               height: min(max(delta.height, min(0, surface.maxY - video.maxY)),
                           max(0, surface.minY - video.minY)))
    }

    // Leave enough room for the cursor glyph around its hotspot.
    static let pointerInset: CGFloat = 18

    static func pointerPan(position: CGFloat, length: CGFloat) -> CGFloat {
        let margin = min(pointerInset, length / 2)
        return min(max(position, margin), length - margin) - position
    }
}

struct RemoteTouchInputView: UIViewRepresentable {
    let mouseInput: RemoteMouseInput
    let keyboardGeometry: RemoteKeyboardGeometry?
    let hardwareInputEnabled: Bool
    let captureKeyboard: Bool
    let sendKey: (UInt, Bool) -> Void
    let videoSize: CGSize
    let nativeTouch: Bool
    let sendTouch: ([[NSNumber]]) -> Void
    let fixedPicture: Bool
    let virtualMousePan: CGSize?
    let controlMode: MouseControlMode
    let remoteCursorPosition: CGPoint?
    let remoteCursorPositionRevision: UInt64
    let gestureHint: (String?) -> Void
    let viewportScale: CGFloat
    let viewportOffset: CGSize
    let viewportChanged: (CGFloat, CGSize) -> Void
    let move: (Float, Float) -> Void
    let leftDown: (Float, Float) -> Void
    let leftUp: (Float, Float) -> Void
    let rightClick: (Float, Float) -> Void
    let scroll: (Float, Float, Int, Int) -> Void

    func makeUIView(context: Context) -> RemoteTouchSurface {
        RemoteTouchSurface()
    }

    func updateUIView(_ view: RemoteTouchSurface, context: Context) {
        view.mouseInput = mouseInput
        view.keyboardGeometry = keyboardGeometry
        view.keyboard.send = sendKey
        view.configureHardwareInput(enabled: hardwareInputEnabled, captureKeyboard: captureKeyboard)
        view.videoSize = videoSize
        view.nativeTouch = nativeTouch
        view.sendTouch = sendTouch
        view.fixedPicture = fixedPicture
        view.virtualMousePan = virtualMousePan
        view.controlMode = controlMode
        view.onGestureHint = gestureHint
        view.setViewport(scale: viewportScale, offset: viewportOffset)
        view.onViewportChanged = viewportChanged
        view.onMove = move
        view.onLeftDown = leftDown
        view.onLeftUp = leftUp
        view.onRightClick = rightClick
        view.onScroll = scroll
        view.synchronizeRemoteCursor(remoteCursorPosition,
                                     revision: remoteCursorPositionRevision)
    }
}

/// Keep the initial finger spacing until a pinch is recognized, including short pinches.
private final class FingerPinchGestureRecognizer: UIGestureRecognizer {
    /// Spacing change that starts a pinch. A two-finger slide drifts by a few
    /// points, so the threshold alone cannot separate the two gestures.
    private let spanTolerance: CGFloat = 6
    private var fingers: [UITouch] = []
    private var referenceSpan: CGFloat = 0
    private var referenceCenter: CGPoint = .zero

    private var span: CGFloat {
        let first = fingers[0].location(in: view)
        let second = fingers[1].location(in: view)
        return max(spanTolerance, hypot(second.x - first.x, second.y - first.y))
    }

    /// Midpoint of the two fingers, used to pan the picture while pinching.
    var centroid: CGPoint {
        guard fingers.count == 2 else { return .zero }
        let first = fingers[0].location(in: view)
        let second = fingers[1].location(in: view)
        return CGPoint(x: (first.x + second.x) / 2, y: (first.y + second.y) / 2)
    }

    /// True while the pair is clearly spreading or closing rather than sliding,
    /// including the moment before this recognizer formally begins. The scroll
    /// path consults it so a pinch never also scrolls, no matter which
    /// recognizer UIKit calls first for a given touch event.
    var isPinching: Bool {
        guard fingers.count == 2 else { return false }
        if state == .began || state == .changed { return true }
        let spanChange = abs(span - referenceSpan)
        let travel = hypot(centroid.x - referenceCenter.x,
                           centroid.y - referenceCenter.y)
        return spanChange >= spanTolerance && spanChange > travel
    }

    func takeScaleFactor() -> CGFloat {
        let current = span
        let factor = current / referenceSpan
        referenceSpan = current
        return factor
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        for touch in touches {
            if fingers.count < 2 {
                fingers.append(touch)
                if fingers.count == 2 {
                    referenceSpan = span
                    referenceCenter = centroid
                }
            } else {
                ignore(touch, for: event)
            }
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent) {
        guard fingers.count == 2 else { return }
        if state == .possible {
            // Recognize a pinch only when the spacing changes clearly more than
            // the pair travels. Sliding both fingers together changes the
            // spacing too, and that drift used to start this recognizer, which
            // diverted the slide away from scrolling.
            if isPinching { state = .began }
        } else if state == .began || state == .changed {
            state = .changed
        }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        state = state == .possible ? .failed : .ended
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) {
        state = state == .possible ? .failed : .cancelled
    }

    override func reset() {
        super.reset()
        fingers.removeAll(keepingCapacity: true)
    }
}

final class RemoteTouchSurface: UIView, UIGestureRecognizerDelegate {
    weak var keyboardGeometry: RemoteKeyboardGeometry?
    var mouseInput: RemoteMouseInput? {
        didSet {
            guard oldValue !== mouseInput else { return }
            oldValue?.cancelSurfaceInput = nil
            mouseInput?.cancelSurfaceInput = { [weak self] in
                self?.cancelContacts()
                self?.resetHardwareInput()
            }
        }
    }
    var sendTouch: (([[NSNumber]]) -> Void)?
    private var contactIDs: [ObjectIdentifier: Int] = [:]
    /// Last known picture position per active contact id.
    private var liveContacts: [Int: (Float, Float)] = [:]
    var nativeTouch = false {
        didSet { if oldValue && !nativeTouch { cancelContacts() } }
    }

    func cancelContacts() {
        guard !contactIDs.isEmpty else { return }
        // Emit an explicit cancel per live contact. Sending an empty frame only
        // said "nothing here"; a host tracking held fingers needs to be told to
        // lift them, or the touches stay down after the surface goes away.
        var frame: [[NSNumber]] = []
        for id in contactIDs.values {
            frame.append([NSNumber(value: id), NSNumber(value: 3),
                          NSNumber(value: 0.0), NSNumber(value: 0.0)])
        }
        contactIDs.removeAll()
        liveContacts.removeAll()
        if !frame.isEmpty { sendTouch?(frame) }
        sendTouch?([])
    }

    /// Sends one frame describing **every** finger currently down.
    ///
    /// The protocol is a full-state snapshot: a host turns the contacts it receives
    /// into exactly that many pointers, so a frame carrying only the finger that
    /// moved makes the others vanish. That is why a second finger never reached the
    /// remote — each move mentioned just one contact.
    private func forward(_ touches: Set<UITouch>, phase: Int) {
        guard nativeTouch else { return }
        guard let rect = renderRect(), !rect.isEmpty else { cancelContacts(); return }

        // Fold this batch into the tracked set.
        var lifting: Set<ObjectIdentifier> = []
        for touch in touches where touch.type == .direct {
            let key = ObjectIdentifier(touch)
            let point = normalise(touch.location(in: self), in: rect)
            if phase == 0 {
                guard contactIDs[key] == nil,
                      let id = (0..<10).first(where: { liveContacts[$0] == nil })
                else { continue }
                contactIDs[key] = id
                liveContacts[id] = (point.0, point.1)
            } else if let id = contactIDs[key] {
                if phase >= 2 { lifting.insert(key) }
                liveContacts[id] = (point.0, point.1)
            }
        }

        var frame: [[NSNumber]] = []
        for (id, point) in liveContacts.sorted(by: { $0.key < $1.key }) {
            let ending = lifting.contains { contactIDs[$0] == id }
            let contactPhase = ending ? max(phase, 2) : phase
            frame.append([NSNumber(value: id), NSNumber(value: contactPhase),
                          NSNumber(value: Double(point.0)), NSNumber(value: Double(point.1))])
        }

        for key in lifting {
            if let id = contactIDs[key] { liveContacts[id] = nil }
            contactIDs[key] = nil
        }

        guard !frame.isEmpty else { return }
        if mouseInput?.showsHardwareCursor == true { mouseInput?.showsHardwareCursor = false }
        sendTouch?(frame)
    }

    /// Picture coordinates for a touch, clamped to its edges so a finger sliding
    /// outside still reports a usable position instead of vanishing.
    private func normalise(_ point: CGPoint, in rect: CGRect) -> (Float, Float) {
        (Float(min(1, max(0, (point.x - rect.minX) / rect.width))),
         Float(min(1, max(0, (point.y - rect.minY) / rect.height))))
    }

    let keyboard = RemotePhysicalKeyboard()
    private var hardwareEnabled = false
    private var keyboardEnabled = false
    private var hardwareDragActive = false

    func configureHardwareInput(enabled: Bool, captureKeyboard: Bool) {
        if hardwareEnabled && !enabled { resetHardwareInput() }
        hardwareEnabled = enabled
        let needsKeyboard = enabled && captureKeyboard
        if keyboardEnabled != needsKeyboard {
            keyboardEnabled = needsKeyboard
            updateKeyboardFocus()
        }
    }

    override var canBecomeFirstResponder: Bool { keyboardEnabled }

    @objc private func updateKeyboardFocus() {
        if keyboardEnabled && window?.isKeyWindow == true {
            becomeFirstResponder()
        } else if isFirstResponder {
            _ = resignFirstResponder()
        }
    }

    override func resignFirstResponder() -> Bool {
        let resigned = super.resignFirstResponder()
        if resigned { keyboard.releaseAll() }
        return resigned
    }

    @objc private func resetHardwareInput() {
        releaseKeyboard()
        releasePointer()
    }

    @objc private func releaseKeyboard() { keyboard.releaseAll() }

    @objc private func releasePointer() {
        mouseInput?.setHardwareButtons(0)
        hardwareDragActive = false
        hoverLastLocation = nil
    }

    override func willMove(toWindow newWindow: UIWindow?) {
        if let window {
            NotificationCenter.default.removeObserver(self, name: UIWindow.didBecomeKeyNotification, object: window)
            NotificationCenter.default.removeObserver(self, name: UIWindow.didResignKeyNotification, object: window)
            resetHardwareInput()
        }
        // Also on removal: a view leaving the hierarchy drops any finger it was
        // still tracking, and the host has to be told to lift it.
        cancelContacts()
        super.willMove(toWindow: newWindow)
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        guard let window else { return }
        NotificationCenter.default.addObserver(self, selector: #selector(updateKeyboardFocus),
                                               name: UIWindow.didBecomeKeyNotification, object: window)
        NotificationCenter.default.addObserver(self, selector: #selector(resetHardwareInput),
                                               name: UIWindow.didResignKeyNotification, object: window)
        updateKeyboardFocus()
    }

    private func unhandledPresses(_ presses: Set<UIPress>, down: Bool) -> Set<UIPress> {
        guard keyboardEnabled, isFirstResponder, window?.isKeyWindow == true else { return presses }
        var remaining = presses
        // UIKit can deliver a chord in one set. Send modifiers first on press and last on release.
        for modifier in [down, !down] {
            for press in presses {
                guard let usage = press.key?.keyCode,
                      (0xE0...0xE7).contains(usage.rawValue) == modifier else { continue }
                if keyboard.update(usage, down: down) { remaining.remove(press) }
            }
        }
        return remaining
    }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = unhandledPresses(presses, down: true)
        if !remaining.isEmpty { super.pressesBegan(remaining, with: event) }
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = unhandledPresses(presses, down: false)
        if !remaining.isEmpty { super.pressesEnded(remaining, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = unhandledPresses(presses, down: false)
        if !remaining.isEmpty { super.pressesCancelled(remaining, with: event) }
    }

    private func handleTouches(_ touches: Set<UITouch>, event: UIEvent?, phase: Int) {
        forward(touches, phase: phase)
        guard hardwareEnabled, window?.isKeyWindow == true,
              let touch = touches.first(where: { $0.type == .indirectPointer }) else { return }
        let location = touch.location(in: self)
        if phase == 0 {
            guard normalized(location) != nil else { return }
            hardwareDragActive = true
            if keyboardEnabled && !isFirstResponder { becomeFirstResponder() }
        }
        guard hardwareDragActive else { return }
        if phase != 3 { moveHardwarePointer(to: location) }
        if phase >= 2 {
            mouseInput?.setHardwareButtons(0)
            hardwareDragActive = false
        } else {
            mouseInput?.setHardwareButtons(Int(event?.buttonMask.rawValue ?? 0))
        }
    }

    private func moveHardwarePointer(to location: CGPoint) {
        panForAbsolutePointer(at: location)
        if let point = normalized(location) {
            if mouseInput?.showsHardwareCursor == false { mouseInput?.showsHardwareCursor = true }
            onMove?(point.0, point.1)
        }
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) { handleTouches(touches, event: event, phase: 0) }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) { handleTouches(touches, event: event, phase: 1) }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        handleTouches(touches, event: event, phase: 2)
        // All fingers are up, so the next two-finger gesture picks its own owner.
        if touches.contains(where: { $0.type == .direct }) {
            twoFingerOwner = .undecided
            setGestureHint(nil)
        }
    }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        handleTouches(touches, event: event, phase: 3)
        if touches.contains(where: { $0.type == .direct }) {
            twoFingerOwner = .undecided
            setGestureHint(nil)
        }
    }

    private var gestureRevisions: [ObjectIdentifier: UInt64] = [:]
    var videoSize = CGSize.zero {
        didSet { setNeedsLayout() }
    }
    var fixedPicture = false
    var virtualMousePan: CGSize?
    var controlMode: MouseControlMode = .absolute {
        didSet {
            guard oldValue != controlMode else { return }
            relativeCursorPoint = lastRemoteCursorPoint ?? (0.5, 0.5)
            relativePanActive = false
            heldDragPoint = nil
            heldDragLastLocation = nil
            hoverLastLocation = nil
        }
    }
    var onMove: ((Float, Float) -> Void)?
    var onLeftDown: ((Float, Float) -> Void)?
    var onLeftUp: ((Float, Float) -> Void)?
    var onRightClick: ((Float, Float) -> Void)?
    var onScroll: ((Float, Float, Int, Int) -> Void)?
    var onViewportChanged: ((CGFloat, CGSize) -> Void)?

    private var fallbackCursorPoint: (Float, Float) = (0.5, 0.5)
    private var relativeCursorPoint: (Float, Float) {
        get { mouseInput.map { ($0.x, $0.y) } ?? fallbackCursorPoint }
        set {
            fallbackCursorPoint = newValue
            mouseInput?.position(x: newValue.0, y: newValue.1)
        }
    }
    private var lastRemoteCursorPoint: (Float, Float)?
    private var lastRemoteCursorRevision: UInt64?
    private var relativePanActive = false
    private var heldDragPoint: (Float, Float)?
    private var heldDragLastLocation: CGPoint?
    private var hoverLastLocation: CGPoint?
    private var viewportScale: CGFloat = 1
    private var viewportOffset = CGSize.zero
    private var edgePanned = false
    private var needsViewportRestore = true
    private var pinchActive = false
    /// The direct-touch pinch recognizer, consulted by the scroll path so the
    /// two gestures cannot both act on one touch event.
    private weak var fingerPinch: FingerPinchGestureRecognizer?
    /// Last pinch focus, used to pan the picture with the finger pair.
    private var pinchCentroid: CGPoint?
    /// Which gesture claimed the current two-finger interaction. Two fingers
    /// cannot both slide and pinch, so the first one to act keeps the gesture
    /// until both fingers lift; otherwise a momentary spacing drift mid-slide
    /// would hand the gesture to the pinch and stop the scroll halfway.
    private enum TwoFingerOwner { case undecided, scroll, pinch }
    private var twoFingerOwner: TwoFingerOwner = .undecided
    /// Shows a small hint while a drag or a scroll is in progress.
    var onGestureHint: ((String?) -> Void)?
    private var gestureHintText: String?

    private func setGestureHint(_ text: String?) {
        guard gestureHintText != text else { return }
        gestureHintText = text
        onGestureHint?(text)
    }
    private let relativePointerSpeed: CGFloat = 1.35
    private let maximumViewportScale: CGFloat = 10
    private let minimumVisibleHeightFraction: CGFloat = 0.2

    override init(frame: CGRect) {
        super.init(frame: frame)
        NotificationCenter.default.addObserver(self, selector: #selector(releaseKeyboard),
                                               name: .GCKeyboardDidDisconnect, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(releasePointer),
                                               name: .GCMouseDidDisconnect, object: nil)
        backgroundColor = .clear
        isMultipleTouchEnabled = true
        keyboardLayoutGuide.followsUndockedKeyboard = true

        let tap = UITapGestureRecognizer(target: self, action: #selector(handleTap(_:)))
        tap.delegate = self
        tap.numberOfTouchesRequired = 1
        addGestureRecognizer(tap)

        let rightTap = UITapGestureRecognizer(target: self, action: #selector(handleRightTap(_:)))
        rightTap.delegate = self
        rightTap.numberOfTouchesRequired = 2
        tap.require(toFail: rightTap)
        addGestureRecognizer(rightTap)

        let drag = UIPanGestureRecognizer(target: self, action: #selector(handleDrag(_:)))
        drag.minimumNumberOfTouches = 1
        drag.maximumNumberOfTouches = 1
        drag.delegate = self
        addGestureRecognizer(drag)

        let heldDrag = UILongPressGestureRecognizer(
            target: self,
            action: #selector(handleHeldDrag(_:))
        )
        heldDrag.minimumPressDuration = 0.35
        heldDrag.allowableMovement = 14
        heldDrag.numberOfTouchesRequired = 1
        heldDrag.delegate = self
        addGestureRecognizer(heldDrag)

        let pinch = FingerPinchGestureRecognizer(target: self, action: #selector(handlePinch(_:)))
        pinch.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.direct.rawValue)]
        pinch.delegate = self
        addGestureRecognizer(pinch)
        fingerPinch = pinch
        rightTap.require(toFail: pinch)

        // Trackpads deliver their pinch through UIKit's indirect gesture path.
        let trackpadPinch = UIPinchGestureRecognizer(target: self, action: #selector(handlePinch(_:)))
        trackpadPinch.allowedTouchTypes = [UITouch.TouchType.indirect, .indirectPointer].map { NSNumber(value: $0.rawValue) }
        trackpadPinch.delegate = self
        addGestureRecognizer(trackpadPinch)

        let wheel = UIPanGestureRecognizer(target: self, action: #selector(handleWheel(_:)))
        wheel.minimumNumberOfTouches = 2
        wheel.maximumNumberOfTouches = 2
        wheel.delegate = self
        addGestureRecognizer(wheel)

        for scrollType: UIScrollTypeMask in [.discrete, .continuous] {
            let wheel = UIPanGestureRecognizer(target: self, action: #selector(handlePhysicalWheel(_:)))
            wheel.allowedTouchTypes = []
            wheel.allowedScrollTypesMask = scrollType
            wheel.delegate = self
            addGestureRecognizer(wheel)
        }

        let pointerHover = UIHoverGestureRecognizer(target: self, action: #selector(handleHardwareHover(_:)))
        pointerHover.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.indirectPointer.rawValue)]
        addGestureRecognizer(pointerHover)

        let pencilHover = UIHoverGestureRecognizer(target: self, action: #selector(handleHover(_:)))
        pencilHover.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.pencil.rawValue)]
        addGestureRecognizer(pencilHover)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        if needsViewportRestore { restoreEdgePanAllowance() }
        mouseInput?.viewportSize = renderRect()?.size ?? .zero
        let constrained = constrainedViewportOffset(viewportOffset,
                                                     scale: viewportScale)
        if constrained != viewportOffset {
            viewportOffset = constrained
            publishViewport()
        }
        publishVisiblePointerBounds()
    }

    func setViewport(scale: CGFloat, offset: CGSize) {
        let nextScale = min(max(scale, 1), maximumViewportScale)
        viewportScale = nextScale
        if nextScale == 1 && offset == .zero { edgePanned = false }
        viewportOffset = offset
        if needsViewportRestore { restoreEdgePanAllowance() }
        setNeedsLayout()
        mouseInput?.viewportSize = renderRect()?.size ?? .zero
    }

    private func restoreEdgePanAllowance() {
        // SwiftUI can restore state before assigning the new surface's bounds.
        guard let baseRect = baseRenderRect() else { return }
        needsViewportRestore = false
        if abs(viewportOffset.height) > baseRect.height * (viewportScale - 1) / 2 ||
            abs(viewportOffset.width) > baseRect.width * (viewportScale - 1) / 2 {
            edgePanned = true
        }
    }

    func synchronizeRemoteCursor(_ position: CGPoint?, revision: UInt64) {
        // SwiftUI refreshes this view for video frames and shape-only feedback
        // too. Consume each position update once, even when it arrives during
        // local movement, so a later refresh cannot restore an old coordinate.
        guard revision != lastRemoteCursorRevision else { return }
        lastRemoteCursorRevision = revision
        guard let position else {
            lastRemoteCursorPoint = nil
            return
        }
        let point = (
            Float(min(max(position.x, 0), 1)),
            Float(min(max(position.y, 0), 1))
        )
        lastRemoteCursorPoint = point
        // Deliberately does not feed the pointer in relative mode: the controller
        // drives it, and adopting the host's echo made the cursor stutter back.
        // The host's own cursor is still visible in the captured frame.
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive event: UIEvent) -> Bool {
        // Native touch forwards every finger verbatim through touchesBegan/Moved/
        // Ended. A recognizer that takes an event also cancels those touches
        // (cancelsTouchesInView defaults to true), which is why a second finger
        // stopped being forwarded: the two-finger pan claimed it and the surface
        // received a cancel instead. Keep every recognizer out of the way here.
        if nativeTouch { return false }
        if let pan = gestureRecognizer as? UIPanGestureRecognizer, !pan.allowedScrollTypesMask.isEmpty {
            return hardwareEnabled && event.type == .scroll
        }
        return true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldReceive touch: UITouch) -> Bool {
        if touch.type == .indirectPointer { return gestureRecognizer is UIPinchGestureRecognizer }
        if nativeTouch && touch.type == .direct { return false }
        if gestureRecognizer is UITapGestureRecognizer || gestureRecognizer is UILongPressGestureRecognizer {
            guard mouseInput?.hasVirtualButton != true else { return false }
            gestureRevisions[ObjectIdentifier(gestureRecognizer)] = mouseInput?.revision ?? 0
        }
        return true
    }

    private func allowsPointerGesture(_ recognizer: UIGestureRecognizer) -> Bool {
        mouseInput?.hasVirtualButton != true &&
            gestureRevisions[ObjectIdentifier(recognizer)] == (mouseInput?.revision ?? 0)
    }

    override func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
        if gestureRecognizer is UITapGestureRecognizer || gestureRecognizer is UILongPressGestureRecognizer {
            // Decline recognition before a stale long press can cancel the pan
            // used by the other finger to move a held virtual mouse button.
            return allowsPointerGesture(gestureRecognizer)
        }
        if gestureRecognizer is FingerPinchGestureRecognizer || gestureRecognizer is UIPinchGestureRecognizer {
            return mouseInput?.hasVirtualButton != true
        }
        return true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
        let recognizers = [gestureRecognizer, otherGestureRecognizer]
        let hasPinch = recognizers.contains { $0 is FingerPinchGestureRecognizer || $0 is UIPinchGestureRecognizer }
        let hasTwoFingerPan = recognizers.contains { recognizer in
            guard let pan = recognizer as? UIPanGestureRecognizer else {
                return false
            }
            return pan.minimumNumberOfTouches == 2
        }
        return hasPinch && hasTwoFingerPan
    }

    @objc private func handleTap(_ recognizer: UITapGestureRecognizer) {
        guard allowsPointerGesture(recognizer) else { return }
        let location = recognizer.location(in: self)
        guard recognizer.state == .ended,
              let point = pointerPoint(for: location) else { return }
#if DEBUG
        NSLog("CrossDesk tap location=%@ normalized=(%.5f, %.5f) " +
              "render=%@ scale=%.4f offset=%@ mode=%@",
              String(describing: location), point.0, point.1,
              renderRect().map { String(describing: $0) } ?? "nil",
              viewportScale, String(describing: viewportOffset),
              controlMode == .relative ? "relative" : "absolute")
#endif
        onMove?(point.0, point.1)
        onLeftDown?(point.0, point.1)
        onLeftUp?(point.0, point.1)
    }

    @objc private func handleRightTap(_ recognizer: UITapGestureRecognizer) {
        guard allowsPointerGesture(recognizer) else { return }
        guard recognizer.state == .ended,
              let point = pointerPoint(for: recognizer.location(in: self)) else { return }
        onMove?(point.0, point.1)
        onRightClick?(point.0, point.1)
    }

    @objc private func handleDrag(_ recognizer: UIPanGestureRecognizer) {
        if controlMode == .relative || (virtualMousePan != nil && mouseInput?.hasVirtualButton == true) {
            handleRelativeDrag(recognizer)
            return
        }

        switch recognizer.state {
        case .began, .changed:
            let location = recognizer.location(in: self)
            if recognizer.state == .changed { panForAbsolutePointer(at: location) }
            guard let point = normalized(location) else { return }
            if virtualMousePan != nil {
                mouseInput?.virtualPointer = CGPoint(x: CGFloat(point.0), y: CGFloat(point.1))
                mouseInput?.aimVirtualPointer()
            }
            onMove?(point.0, point.1)
        default:
            break
        }
    }

    @objc private func handleHeldDrag(_ recognizer: UILongPressGestureRecognizer) {
        guard allowsPointerGesture(recognizer) else {
            // A virtual button took ownership while the surface gesture was in flight.
            heldDragPoint = nil
            heldDragLastLocation = nil
            return
        }
        // Set before the relative/absolute split: relative mode returns early, so
        // a hint written inside the absolute branch never appeared.
        switch recognizer.state {
        case .began: setGestureHint(NSLocalizedString("拖动", comment: ""))
        case .ended, .cancelled, .failed: setGestureHint(nil)
        default: break
        }

        if controlMode == .relative {
            handleRelativeHeldDrag(recognizer)
            return
        }

        let location = recognizer.location(in: self)
        if recognizer.state == .changed { panForAbsolutePointer(at: location) }
        let point = pointerPoint(for: location) ?? heldDragPoint
        switch recognizer.state {
        case .began:
            guard let point else { return }
            heldDragPoint = point
            onMove?(point.0, point.1)
            onLeftDown?(point.0, point.1)
        case .changed:
            guard let point else { return }
            heldDragPoint = point
            onMove?(point.0, point.1)
        case .ended, .cancelled, .failed:
            if let point {
                onLeftUp?(point.0, point.1)
            }
            heldDragPoint = nil
        default:
            break
        }
    }

    @objc private func handlePinch(_ recognizer: UIGestureRecognizer) {
        guard mouseInput?.hasVirtualButton != true else { pinchActive = false; pinchCentroid = nil; return }
        let tip = virtualTipOnSurface
        let focus = recognizer.location(in: self)
        switch recognizer.state {
        case .began:
            // The full touch surface accepts pinches, including letterboxing.
            // If a two-finger slide already claimed this interaction, the pinch
            // stays out of it so the scroll is not interrupted mid-way.
            guard twoFingerOwner != .scroll else { return }
            pinchActive = bounds.contains(focus) && renderRect() != nil
            // Only claim the interaction when the pinch can actually act on it;
            // otherwise a pinch over letterboxing would block scrolling.
            if pinchActive { twoFingerOwner = .pinch }
            pinchCentroid = focus
            fallthrough
        case .changed:
            guard pinchActive else { return }
            // Moving the finger pair while pinching pans the picture, so
            // panning stays available now that a two-finger slide scrolls.
            if let previous = pinchCentroid, viewportScale > 1.001 {
                let panX = focus.x - previous.x
                let panY = focus.y - previous.y
                if panX != 0 || panY != 0 {
                    viewportOffset = constrainedViewportOffset(
                        CGSize(width: viewportOffset.width + panX,
                               height: viewportOffset.height + panY),
                        scale: viewportScale
                    )
                }
            }
            pinchCentroid = focus
            let factor: CGFloat
            if let pinch = recognizer as? FingerPinchGestureRecognizer {
                factor = pinch.takeScaleFactor()
            } else if let pinch = recognizer as? UIPinchGestureRecognizer {
                factor = pinch.scale
                pinch.scale = 1
            } else { return }
            let oldScale = viewportScale
            let newScale = min(max(oldScale * factor, 1),
                               maximumViewportScale)
            if newScale == 1 {
                // Pinching back to fit also ends any cursor-edge pan, even
                // when the gesture starts at 1x with an off-center image.
                viewportScale = 1
                viewportOffset = .zero
                edgePanned = false
                publishViewport(keepingTip: tip)
                return
            }
            guard abs(newScale - oldScale) > 0.0001 else {
                publishViewport(keepingTip: tip)
                return
            }

            let center = CGPoint(x: bounds.midX + (virtualMousePan?.width ?? 0),
                                 y: bounds.midY + (virtualMousePan?.height ?? 0))
            let ratio = newScale / oldScale
            let proposedOffset = CGSize(
                width: focus.x - center.x -
                    (focus.x - center.x - viewportOffset.width) * ratio,
                height: focus.y - center.y -
                    (focus.y - center.y - viewportOffset.height) * ratio
            )
            viewportScale = newScale
            viewportOffset = constrainedViewportOffset(proposedOffset,
                                                       scale: newScale)
            publishViewport(keepingTip: tip)
        case .ended, .cancelled, .failed:
            pinchActive = false
            pinchCentroid = nil
            if viewportScale <= 1.001 {
                viewportScale = 1
                viewportOffset = .zero
                edgePanned = false
                publishViewport(keepingTip: tip)
            }
        default:
            break
        }
    }

    /// A two-finger slide scrolls the remote. Pinching is the gesture that
    /// zooms and pans, so a slide keeps scrolling even while zoomed in.
    @objc private func handleWheel(_ recognizer: UIPanGestureRecognizer) {
        guard mouseInput?.hasVirtualButton != true else { return }
        // Measure before anything resets the translation.
        let translation = recognizer.translation(in: self)
        let travelled = hypot(translation.x, translation.y)
        // A pinch owns the two-finger gesture: it zooms and pans, so it must not
        // also scroll. Check the recognizer directly because its `.began` may
        // not have been delivered yet when this pan first receives the event.
        if pinchActive || twoFingerOwner == .pinch || fingerPinch?.isPinching == true {
            recognizer.setTranslation(.zero, in: self)
            return
        }
        // Resolve the pointer first: over letterboxing, or in relative mode
        // before the pointer may start, there is nothing to scroll. Claiming
        // the gesture before this check would latch it as `.scroll` while
        // emitting nothing, and the pinch would then refuse the same gesture.
        guard let point = pointerPoint(for: recognizer.location(in: self)) else { return }
        // A two-finger slide that has actually moved claims the interaction, so
        // a later spacing drift cannot turn it into a pinch halfway through.
        if twoFingerOwner == .undecided, travelled >= 6 {
            twoFingerOwner = .scroll
            setGestureHint(NSLocalizedString("滚动", comment: ""))
        }
        if recognizer.state == .ended || recognizer.state == .cancelled || recognizer.state == .failed {
            // The pan cancels touches in the view, so touchesEnded never runs for
            // this gesture; clear here instead.
            setGestureHint(nil)
            return
        }
        let deltaX = Int(-translation.x / 12)
        // Only Y is inverted. Upstream negated both axes, which made this
        // on-screen gesture scroll opposite to the paired-trackpad path
        // (handlePhysicalWheel) for the same finger movement; that path uses
        // `ticks(translation.y)`, un-negated. X already agreed with it, so the
        // fork divergence is deliberately one axis wide.
        let deltaY = Int(translation.y / 12)
        if deltaX != 0 || deltaY != 0 {
            // Horizontal already had a path all the way to the host (flag 8, the
            // horizontal wheel); name the dominant axis so the hint tells the two
            // apart, and refresh it when the slide changes direction.
            if abs(deltaY) >= abs(deltaX) {
                setGestureHint(NSLocalizedString("滚动", comment: ""))
                onScroll?(point.0, point.1, 0, deltaY.signum())
            } else {
                setGestureHint(NSLocalizedString("横向滚动", comment: ""))
                onScroll?(point.0, point.1, deltaX.signum(), 0)
            }
            recognizer.setTranslation(.zero, in: self)
        }
    }

    @objc private func handlePhysicalWheel(_ recognizer: UIPanGestureRecognizer) {
        guard hardwareEnabled, window?.isKeyWindow == true,
              recognizer.state == .began || recognizer.state == .changed || recognizer.state == .ended,
              let point = normalized(recognizer.location(in: self)) else { return }
        let translation = recognizer.translation(in: self)
        let discrete = recognizer.allowedScrollTypesMask == .discrete
        func ticks(_ distance: CGFloat) -> Int {
            let whole = Int(distance / 12)
            if discrete && whole == 0 && distance != 0 { return distance > 0 ? 1 : -1 }
            return whole
        }
        let dx = ticks(-translation.x), dy = ticks(translation.y)
        if dx != 0 { onScroll?(point.0, point.1, dx, 0) }
        if dy != 0 { onScroll?(point.0, point.1, 0, dy) }
        let remainder = CGPoint(x: translation.x + CGFloat(dx) * 12, y: translation.y - CGFloat(dy) * 12)
        recognizer.setTranslation(discrete ? .zero : remainder, in: self)
    }

    @objc private func handleHardwareHover(_ recognizer: UIHoverGestureRecognizer) {
        guard hardwareEnabled, window?.isKeyWindow == true, !hardwareDragActive,
              recognizer.state == .began || recognizer.state == .changed else { return }
        moveHardwarePointer(to: recognizer.location(in: self))
    }

    @objc private func handleHover(_ recognizer: UIHoverGestureRecognizer) {
        guard hardwareEnabled, window?.isKeyWindow == true, !hardwareDragActive else { return }
        let location = recognizer.location(in: self)
        if controlMode == .relative {
            switch recognizer.state {
            case .began:
                guard canStartRelativePointerGesture(at: location) else { return }
                hoverLastLocation = location
                onMove?(relativeCursorPoint.0, relativeCursorPoint.1)
            case .changed:
                let previous = hoverLastLocation ?? location
                hoverLastLocation = location
                if let point = updateRelativeCursor(
                    by: CGPoint(x: location.x - previous.x,
                                y: location.y - previous.y)
                ) {
                    onMove?(point.0, point.1)
                }
            default:
                hoverLastLocation = nil
            }
            return
        }

        if recognizer.state == .changed { panForAbsolutePointer(at: location) }
        guard recognizer.state == .began || recognizer.state == .changed,
              let point = normalized(location) else { return }
        onMove?(point.0, point.1)
    }

    private func handleRelativeDrag(_ recognizer: UIPanGestureRecognizer) {
        switch recognizer.state {
        case .began:
            let location = recognizer.location(in: self)
            relativePanActive = canStartRelativePointerGesture(at: location)
            recognizer.setTranslation(.zero, in: self)
            if relativePanActive {
                if virtualMousePan != nil { mouseInput?.aimVirtualPointer() }
                onMove?(relativeCursorPoint.0, relativeCursorPoint.1)
            }
        case .changed:
            guard relativePanActive else { return }
            let translation = recognizer.translation(in: self)
            recognizer.setTranslation(.zero, in: self)
            if let point = updateRelativeCursor(by: translation) {
                onMove?(point.0, point.1)
            }
        default:
            relativePanActive = false
        }
    }

    private func handleRelativeHeldDrag(_ recognizer: UILongPressGestureRecognizer) {
        let location = recognizer.location(in: self)
        switch recognizer.state {
        case .began:
            guard canStartRelativePointerGesture(at: location) else { return }
            heldDragLastLocation = location
            if virtualMousePan != nil { mouseInput?.aimVirtualPointer() }
            heldDragPoint = relativeCursorPoint
            onMove?(relativeCursorPoint.0, relativeCursorPoint.1)
            onLeftDown?(relativeCursorPoint.0, relativeCursorPoint.1)
        case .changed:
            guard let previous = heldDragLastLocation else { return }
            heldDragLastLocation = location
            if let point = updateRelativeCursor(
                by: CGPoint(x: location.x - previous.x,
                            y: location.y - previous.y)
            ) {
                heldDragPoint = point
                onMove?(point.0, point.1)
            }
        case .ended, .cancelled, .failed:
            if let point = heldDragPoint {
                onLeftUp?(point.0, point.1)
            }
            heldDragPoint = nil
            heldDragLastLocation = nil
        default:
            break
        }
    }

    private func pointerPoint(for location: CGPoint) -> (Float, Float)? {
        if mouseInput?.showsHardwareCursor == true { mouseInput?.showsHardwareCursor = false }
        if controlMode == .relative {
            guard canStartRelativePointerGesture(at: location) else { return nil }
            if virtualMousePan != nil, let point = mouseInput?.virtualPointer {
                return (Float(point.x), Float(point.y))
            }
            return relativeCursorPoint
        }
        guard let point = normalized(location) else { return nil }
        if virtualMousePan != nil {
            mouseInput?.virtualPointer = CGPoint(x: CGFloat(point.0), y: CGFloat(point.1))
        }
        return point
    }

    private func canStartRelativePointerGesture(at location: CGPoint) -> Bool {
        // The entire touch surface acts as a trackpad, including letterboxing.
        // A valid video rect is still required to scale pointer movement.
        bounds.contains(location) && renderRect() != nil
    }

    private func updateRelativeCursor(by translation: CGPoint) -> (Float, Float)? {
        guard let renderRect = renderRect(),
              renderRect.width > 0, renderRect.height > 0 else { return nil }
        if virtualMousePan != nil, let mouseInput {
            let speed = controlMode == .relative ? relativePointerSpeed : 1
            mouseInput.moveVirtualPointer(by: CGSize(width: translation.x * speed, height: translation.y * speed),
                                         sendMove: false)
            return (mouseInput.x, mouseInput.y)
        }
        let delta = CGPoint(x: translation.x * relativePointerSpeed,
                            y: translation.y * relativePointerSpeed)
        guard delta.x.isFinite, delta.y.isFinite else { return nil }
        guard delta != .zero else { return relativeCursorPoint }
        let (x, y) = relativeCursorPoint
        let nextX = Float(min(max(CGFloat(x) + delta.x / renderRect.width, 0), 1))
        let nextY = Float(min(max(CGFloat(y) + delta.y / renderRect.height, 0), 1))
        if RemoteVideoGeometry.canPanForPointer(scale: viewportScale, fixedPicture: fixedPicture) {
            let cursorY = renderRect.minY + CGFloat(y) * renderRect.height
            let cursorX = renderRect.minX + CGFloat(nextX) * renderRect.width
            let nextCursorY = renderRect.minY + CGFloat(nextY) * renderRect.height
            let panX = RemoteVideoGeometry.pointerPan(position: cursorX, length: bounds.width)
            let upperPoint = CGPoint(x: cursorX + panX, y: min(cursorY, nextCursorY))
            let visibleHeight = keyboardGeometry?.visibleHeight(in: self, at: upperPoint) ?? bounds.height
            let panY = visibleHeight > 0
                ? RemoteVideoGeometry.pointerPan(position: nextCursorY, length: visibleHeight) : 0
            panForPointer(dx: panX, dy: panY, video: renderRect)
        }
        relativeCursorPoint = (nextX, nextY)
        return relativeCursorPoint
    }

    private func panForAbsolutePointer(at point: CGPoint) {
        guard RemoteVideoGeometry.canPanForPointer(scale: viewportScale,
                                                   fixedPicture: fixedPicture) else { return }
        let height = keyboardGeometry?.visibleHeight(in: self, at: point) ?? bounds.height
        guard point.y >= 0, point.y < height,
              let rect = renderRect(), rect.contains(point) else { return }
        let dy = RemoteVideoGeometry.pointerPan(position: point.y, length: height)
        panForPointer(dx: 0, dy: dy, video: rect)
    }

    private func panForPointer(dx: CGFloat, dy: CGFloat, video: CGRect) {
        let delta = RemoteVideoGeometry.boundedPointerPan(CGSize(width: dx, height: dy),
                                                          video: video, surface: bounds)
        guard delta != .zero else { return }
        edgePanned = true
        let proposed = CGSize(width: viewportOffset.width + delta.width,
                              height: viewportOffset.height + delta.height)
        let next = constrainedViewportOffset(proposed, scale: viewportScale)
        if next != viewportOffset {
            viewportOffset = next
            publishViewport()
        }
    }

    private func normalized(_ point: CGPoint) -> (Float, Float)? {
        guard let renderRect = renderRect(), renderRect.contains(point) else { return nil }
        return (Float((point.x - renderRect.minX) / renderRect.width),
                Float((point.y - renderRect.minY) / renderRect.height))
    }

    /// The part of the picture that is actually on screen, in normalized
    /// coordinates. Identity when nothing is zoomed.
    private var visibleNormalizedRect: CGRect {
        guard let rect = renderRect(), rect.width > 0, rect.height > 0 else {
            return CGRect(x: 0, y: 0, width: 1, height: 1)
        }
        let visible = rect.intersection(bounds)
        guard !visible.isNull, visible.width > 0, visible.height > 0 else {
            return CGRect(x: 0, y: 0, width: 1, height: 1)
        }
        return CGRect(x: (visible.minX - rect.minX) / rect.width,
                      y: (visible.minY - rect.minY) / rect.height,
                      width: visible.width / rect.width,
                      height: visible.height / rect.height)
    }

    private func publishVisiblePointerBounds() {
        let rect = visibleNormalizedRect
        guard mouseInput?.visibleRect != rect else { return }
        mouseInput?.visibleRect = rect
    }

    private func renderRect() -> CGRect? {
        RemoteVideoGeometry.transformedRect(
            containerSize: bounds.size,
            videoSize: videoSize,
            scale: viewportScale,
            offset: CGSize(width: viewportOffset.width + (virtualMousePan?.width ?? 0),
                           height: viewportOffset.height + (virtualMousePan?.height ?? 0))
        )
    }

    private func baseRenderRect() -> CGRect? {
        RemoteVideoGeometry.aspectFitRect(containerSize: bounds.size,
                                          videoSize: videoSize)
    }

    private func constrainedViewportOffset(_ offset: CGSize,
                                           scale: CGFloat) -> CGSize {
        guard let baseRect = baseRenderRect() else { return offset }
        let maximumX = max(0, baseRect.width * (scale - 1) / 2)
        var minimumY = -max(0, baseRect.height * (scale - 1) / 2)
        var maximumY = -minimumY
        if edgePanned {
            // Reserve 20% of the unobscured height at any zoom; keep the entire
            // image visible when its height is below that minimum.
            let availableHeight = keyboardGeometry?.visibleHeight(in: self) ?? bounds.height
            let visibleHeight = min(baseRect.height * scale, availableHeight * minimumVisibleHeightFraction)
            let halfHeight = baseRect.height * scale / 2
            minimumY = visibleHeight - baseRect.midY - halfHeight
            maximumY = availableHeight - visibleHeight - baseRect.midY + halfHeight
        }
        return CGSize(
            width: min(max(offset.width, -maximumX), maximumX),
            height: min(max(offset.height, minimumY), maximumY)
        )
    }

    private var virtualTipOnSurface: CGPoint? {
        guard virtualMousePan != nil, let target = mouseInput?.virtualPointer, let rect = renderRect() else { return nil }
        return CGPoint(x: rect.minX + target.x * rect.width, y: rect.minY + target.y * rect.height)
    }

    private func publishViewport(keepingTip tip: CGPoint? = nil) {
        if let tip, let rect = RemoteVideoGeometry.transformedRect(containerSize: bounds.size, videoSize: videoSize,
                                                                  scale: viewportScale, offset: viewportOffset) {
            mouseInput?.virtualPointer = CGPoint(x: min(max((tip.x - rect.minX) / rect.width, 0), 1),
                                                 y: min(max((tip.y - rect.minY) / rect.height, 0), 1))
        }
        onViewportChanged?(viewportScale, viewportOffset)
    }
}
