import Foundation
import Combine

/// Shared by the video surface and the virtual buttons. Coordinates always
/// use normalized desktop coordinates.
final class RemoteMouseInput: ObservableObject {
    @Published var virtualPointer: CGPoint?
    @Published var showsHardwareCursor = false
    var send: ((Float, Float, Int, Int) -> Void)?
    var cancelSurfaceInput: (() -> Void)?
    var didCancel: (() -> Void)?
    var viewportSize = CGSize(width: 0, height: 0)
    private(set) var x: Float = 0.5
    private(set) var y: Float = 0.5
    private(set) var revision: UInt64 = 0
    private var gestureLeft = false
    /// Grace window after a local move during which a remote echo is stale.
    private static let remoteEchoGrace: TimeInterval = 1.0
    private var lastLocalMoveUptime: TimeInterval = 0
    /// Published so the UI can show that a drag is in progress. Derived from the
    /// button state rather than a gesture recogniser: the long press can be
    /// declined for several reasons, but the button being down is the truth.
    @Published private(set) var leftHeld = false
    private var virtualLeft = false
    private var virtualRight = false
    private(set) var hardwareButtons: Int = 0
    private var buttons: Int {
        hardwareButtons | (gestureLeft || virtualLeft ? 1 : 0) | (virtualRight ? 2 : 0)
    }

    private func sendChanges(from previous: Int) {
        let changed = previous ^ buttons
        for index in 0..<3 {
            let bit = 1 << index
            if changed & bit != 0 { emit(index * 2 + (buttons & bit != 0 ? 1 : 2)) }
        }
        // One place decides the left button state, so the published flag covers
        // the gesture drag (setGestureLeft), the virtual keys and hardware alike.
        let held = buttons & 1 != 0
        if leftHeld != held { leftHeld = held }
    }

    func setHardwareButtons(_ mask: Int) {
        let previous = buttons
        hardwareButtons = mask & 7
        sendChanges(from: previous)
    }

    var hasVirtualButton: Bool { virtualLeft || virtualRight }

    func position(x: Float, y: Float) {
        self.x = min(max(x, 0), 1)
        self.y = min(max(y, 0), 1)
        lastLocalMoveUptime = ProcessInfo.processInfo.systemUptime
    }

    /// Apply the position the remote reports. On a weak link that echo arrives a
    /// few hundred milliseconds late, and overwriting the pointer with it made the
    /// cursor jump back to where it had been. Ignore echoes that follow a local
    /// move too closely, and ignore them entirely while the virtual pointer is the
    /// authority.
    @discardableResult
    func applyRemotePosition(x: Float, y: Float) -> Bool {
        guard virtualPointer == nil else { return false }
        let now = ProcessInfo.processInfo.systemUptime
        guard now - lastLocalMoveUptime >= Self.remoteEchoGrace else { return false }
        position(x: x, y: y)
        return true
    }

    func aimVirtualPointer() {
        guard let point = virtualPointer else { return }
        if showsHardwareCursor { showsHardwareCursor = false }
        position(x: Float(point.x), y: Float(point.y))
    }

    func moveVirtualPointer(by delta: CGSize, sendMove: Bool = true) {
        guard let point = virtualPointer, viewportSize.width > 0, viewportSize.height > 0 else { return }
        virtualPointer = CGPoint(x: min(max(point.x + delta.width / viewportSize.width, 0), 1),
                                 y: min(max(point.y + delta.height / viewportSize.height, 0), 1))
        aimVirtualPointer()
        if sendMove { emit(0) }
    }

    func setGestureLeft(_ down: Bool) {
        guard !(down && hasVirtualButton), gestureLeft != down else { return }
        let previous = buttons
        gestureLeft = down
        sendChanges(from: previous)
    }

    func setVirtualButton(left: Bool, down: Bool) {
        guard (left ? virtualLeft : virtualRight) != down else { return }
        if down {
            setGestureLeft(false)
            revision &+= 1
        }
        aimVirtualPointer()
        let previous = buttons
        if left { virtualLeft = down } else { virtualRight = down }
        sendChanges(from: previous)
    }


    func clickRight() {
        guard buttons & 2 == 0 else { return }
        emit(3)
        emit(4)
    }

    func scroll(_ direction: Int) {
        guard direction != 0 else { return }
        aimVirtualPointer()
        emit(0)
        emit(7, wheel: direction > 0 ? 1 : -1)
    }

    func releaseAll() {
        leftHeld = false
        setHardwareButtons(0)
        setGestureLeft(false)
        setVirtualButton(left: true, down: false)
        setVirtualButton(left: false, down: false)
        revision &+= 1
        cancelSurfaceInput?()
        didCancel?()
    }

    private func emit(_ flag: Int, wheel: Int = 0) { send?(x, y, flag, wheel) }
}
