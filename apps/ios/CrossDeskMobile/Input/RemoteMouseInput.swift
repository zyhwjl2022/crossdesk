import Foundation
import Combine

extension CGPoint {
    func clamped(to bounds: CGRect) -> CGPoint {
        CGPoint(x: min(max(x, bounds.minX), bounds.maxX),
                y: min(max(y, bounds.minY), bounds.maxY))
    }
}

/// Shared by the video surface and the virtual buttons. Coordinates always
/// use normalized desktop coordinates.
final class RemoteMouseInput: ObservableObject {
    static let desktopBounds = CGRect(x: 0, y: 0, width: 1, height: 1)
    private var virtualPointerBounds = desktopBounds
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
    enum Button: Int { case left = 1, right = 2, middle = 4 }
    private var virtualButtons = 0
    private(set) var hardwareButtons: Int = 0
    private var buttons: Int {
        hardwareButtons | virtualButtons | (gestureLeft ? 1 : 0)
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

    var hasVirtualButton: Bool { virtualButtons != 0 }

    /// Normalized region currently on screen. When the picture is zoomed in the
    /// pointer must stay inside it: a pointer parked on a part that is scrolled
    /// away made the view jump towards it, and clicks there land on something the
    /// user cannot see.
    var visibleRect = CGRect(x: 0, y: 0, width: 1, height: 1)

    func position(x: Float, y: Float) {
        let minX = Float(visibleRect.minX), maxX = Float(visibleRect.maxX)
        let minY = Float(visibleRect.minY), maxY = Float(visibleRect.maxY)
        self.x = min(max(x, minX), max(minX, maxX))
        self.y = min(max(y, minY), max(minY, maxY))
        lastLocalMoveUptime = ProcessInfo.processInfo.systemUptime
    }

    /// The host echoes the cursor position back. Adopting it is wrong whenever the
    /// controller is the one driving: the echo describes a position the pointer
    /// already passed through, so after a pause it dragged the pointer back to
    /// some earlier point on the path (1 → 6 ending up near 5).
    ///
    /// The local pointer is authoritative, so the echo is never applied. A host
    /// that moves its own cursor still shows it in the captured frame.
    @discardableResult
    func applyRemotePosition(x: Float, y: Float) -> Bool {
        false
    }

    func aimVirtualPointer() {
        guard let point = virtualPointer else { return }
        if showsHardwareCursor { showsHardwareCursor = false }
        position(x: Float(point.x), y: Float(point.y))
    }

    func setVirtualPointerBounds(_ bounds: CGRect, initial: CGPoint) {
        virtualPointerBounds = bounds
        let point = (virtualPointer ?? initial).clamped(to: bounds)
        if virtualPointer != point { virtualPointer = point }
    }
    func moveVirtualPointer(by delta: CGSize, sendMove: Bool = true) {
        guard let point = virtualPointer, viewportSize.width > 0, viewportSize.height > 0 else { return }
        // Clamp to the visible region too: the arrow and the mouse pad follow this
        // value, so leaving it outside the screen drew them off-picture.
        let minX = visibleRect.minX, maxX = max(visibleRect.minX, visibleRect.maxX)
        let minY = visibleRect.minY, maxY = max(visibleRect.minY, visibleRect.maxY)
        virtualPointer = CGPoint(x: min(max(point.x + delta.width / viewportSize.width, minX), maxX),
                                 y: min(max(point.y + delta.height / viewportSize.height, minY), maxY))
        aimVirtualPointer()
        if sendMove { emit(0) }
    }

    func setGestureLeft(_ down: Bool) {
        guard !(down && hasVirtualButton), gestureLeft != down else { return }
        let previous = buttons
        gestureLeft = down
        sendChanges(from: previous)
    }

    /// The fork's views pass a left/right flag; map it onto the button bits.
    func setVirtualButton(left: Bool, down: Bool) {
        setVirtualButton(left ? .left : .right, down: down)
    }

    func setVirtualButton(_ button: Button, down: Bool) {
        let bit = button.rawValue
        guard (virtualButtons & bit != 0) != down else { return }
        if down {
            setGestureLeft(false)
            revision &+= 1
        }
        aimVirtualPointer()
        let previous = buttons
        if down { virtualButtons |= bit } else { virtualButtons &= ~bit }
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
        setVirtualButton(.left, down: false)
        setVirtualButton(.right, down: false)
        setVirtualButton(.middle, down: false)
        revision &+= 1
        cancelSurfaceInput?()
        didCancel?()
    }

    private func emit(_ flag: Int, wheel: Int = 0) { send?(x, y, flag, wheel) }
}
