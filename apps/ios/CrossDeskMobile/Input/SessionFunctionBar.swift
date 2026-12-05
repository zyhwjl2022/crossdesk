import SwiftUI

/// Function keys pinned to the bottom of the session screen: pointer buttons on
/// the upper row, clipboard and keyboard on the lower one.
///
/// The labels are text only. `arrow.up` is the sole SF Symbol, and it is one the
/// app already renders elsewhere; the rest of the session UI leans on symbols,
/// but this bar targets iOS 16 and no local symbol-availability table was
/// available to check names the app does not already use.
///
/// Kept separate from `VirtualMouseBar`, which is a draggable mouse-shaped pad
/// the user can hide. This bar stays put so the pointer, clipboard and keyboard
/// keys are always one tap away.
struct SessionFunctionBar: View {
    let mouse: RemoteMouseInput
    let copy: () -> Void
    let paste: () -> Void
    let showKeyboard: () -> Void

    var body: some View {
        VStack(spacing: 6) {
            HStack(spacing: 6) {
                PointerKey(title: NSLocalizedString("左键", comment: ""), kind: .left, mouse: mouse)
                WheelKey(mouse: mouse)
                PointerKey(title: NSLocalizedString("中键", comment: ""), kind: .middle, mouse: mouse)
                PointerKey(title: NSLocalizedString("右键", comment: ""), kind: .right, mouse: mouse)
            }
            HStack(spacing: 6) {
                TapKey(title: NSLocalizedString("复制", comment: ""), action: copy)
                TapKey(title: NSLocalizedString("粘贴", comment: ""), action: paste)
                TapKey(title: NSLocalizedString("键盘", comment: ""), action: showKeyboard)
            }
        }
        .padding(6)
        .frame(maxWidth: 420)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .strokeBorder(.white.opacity(0.18), lineWidth: 0.5)
                .allowsHitTesting(false)
        )
        .environment(\.layoutDirection, .leftToRight)
        .onAppear {
            // A pointer button sends whatever position the mouse input holds. Put
            // it on the middle of the remote when the virtual pointer has not been
            // placed yet, so the first click is not aimed at an arbitrary corner.
            if mouse.virtualPointer == nil { mouse.virtualPointer = CGPoint(x: 0.5, y: 0.5) }
        }
    }
}

private enum PointerButtonKind { case left, middle, right }

private struct PointerKey: View {
    let title: String
    let kind: PointerButtonKind
    let mouse: RemoteMouseInput
    @State private var pressed = false
    @State private var lastTranslation = CGSize.zero

    var body: some View {
        KeyFace(title: title, pressed: pressed, height: 44)
            .contentShape(Rectangle())
            .gesture(
                // minimumDistance 0 delivers the press on touch down. Dragging
                // still moves the remote pointer, so these keys behave like the
                // click areas of a physical mouse rather than plain buttons.
                DragGesture(minimumDistance: 0, coordinateSpace: .global)
                    .onChanged { value in
                        if !pressed {
                            pressed = true
                            lastTranslation = .zero
                            set(down: true)
                        }
                        let delta = CGSize(width: value.translation.width - lastTranslation.width,
                                           height: value.translation.height - lastTranslation.height)
                        lastTranslation = value.translation
                        if delta != .zero { mouse.moveVirtualPointer(by: delta) }
                    }
                    .onEnded { _ in
                        pressed = false
                        lastTranslation = .zero
                        set(down: false)
                    }
            )
            // DragGesture has no cancel callback. If the bar is torn down while
            // the key is held (session ended, game mode, keyboard shown), the
            // remote would otherwise keep the button down forever.
            .onDisappear {
                if pressed {
                    pressed = false
                    lastTranslation = .zero
                    set(down: false)
                }
            }
            .accessibilityLabel(title)
            .accessibilityAddTraits(.isButton)
    }

    private func set(down: Bool) {
        switch kind {
        case .left: mouse.setVirtualButton(left: true, down: down)
        case .right: mouse.setVirtualButton(left: false, down: down)
        case .middle: mouse.setVirtualMiddle(down: down)
        }
    }
}

/// One 44 pt drag target with an up/down pair drawn on it. A single cell keeps
/// the row aligned with the other keys, and dragging keeps the target full size
/// instead of splitting it into two sub-44 pt halves.
private struct WheelKey: View {
    let mouse: RemoteMouseInput
    @State private var lastTranslation: CGFloat = 0
    @State private var remainder: CGFloat = 0

    var body: some View {
        ZStack {
            KeyFace(title: "", pressed: false, height: 44)
            VStack(spacing: 0) {
                Image(systemName: "arrow.up")
                Image(systemName: "arrow.up").rotationEffect(.degrees(180))
            }
            .font(.system(size: 9, weight: .bold))
            .foregroundStyle(.secondary)
            .allowsHitTesting(false)
        }
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .onChanged { value in
                    let delta = value.translation.height - lastTranslation
                    lastTranslation = value.translation.height
                    remainder += delta
                    let ticks = Int(remainder / 10)
                    guard ticks != 0 else { return }
                    // Finger down scrolls the content down, matching the wheel on
                    // the draggable mouse pad.
                    for _ in 0..<min(abs(ticks), 32) { mouse.scroll(ticks > 0 ? -1 : 1) }
                    remainder -= CGFloat(ticks) * 10
                }
                .onEnded { _ in
                    lastTranslation = 0
                    remainder = 0
                }
        )
        .accessibilityLabel(NSLocalizedString("滚轮", comment: ""))
        .accessibilityHint(NSLocalizedString("上下拖动可滚动画面", comment: ""))
    }
}

private struct TapKey: View {
    let title: String
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            KeyFace(title: title, pressed: false, height: 44)
        }
        .buttonStyle(KeyPressStyle())
        .accessibilityLabel(title)
    }
}

private struct KeyFace: View {
    let title: String
    let pressed: Bool
    let height: CGFloat

    var body: some View {
        Text(title)
            .font(.system(size: 12, weight: .semibold))
            .lineLimit(1)
            .minimumScaleFactor(0.7)
            .foregroundStyle(.primary)
            .frame(maxWidth: .infinity)
            .frame(height: height)
            .background(Color.primary.opacity(pressed ? 0.26 : 0.10),
                        in: RoundedRectangle(cornerRadius: 9, style: .continuous))
    }
}

private struct KeyPressStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .overlay(
                RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .fill(Color.primary.opacity(configuration.isPressed ? 0.16 : 0))
                    .allowsHitTesting(false)
            )
    }
}
