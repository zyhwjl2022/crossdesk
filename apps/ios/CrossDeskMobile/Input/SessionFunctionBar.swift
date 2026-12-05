import SwiftUI

/// Function keys docked to the bottom edge of the session screen: pointer keys
/// on the upper row, clipboard and keyboard on the lower one.
///
/// The pointer icons come from the UU Remote APK and keep their own navy and
/// blue palette — templating them would flatten the highlighted half that tells
/// left from right. They are drawn straight on the dock, with no chip behind
/// them, so the dock itself has to stay light enough for them to read; the
/// translucent white tint over the material does that in either appearance.
struct SessionFunctionBar: View {
    let mouse: RemoteMouseInput
    let copy: () -> Void
    let paste: () -> Void
    let showKeyboard: () -> Void

    /// Matches the navy the pointer icons are drawn with.
    private static let ink = Color(red: 4 / 255, green: 11 / 255, blue: 24 / 255)
    private static let seam = Color.white.opacity(0.22)
    private static let rowHeight: CGFloat = 32
    /// The pointer keys sit this far above the bottom row, which stays on the
    /// bottom edge. 5 row heights, as asked.
    private static let pointerLift: CGFloat = 160

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                iconKey("FunctionKeyLeft", label: NSLocalizedString("左键", comment: "")) {
                    click(left: true)
                }
                seamView
                wheelKey
                seamView
                iconKey("FunctionKeyRight", label: NSLocalizedString("右键", comment: "")) {
                    click(left: false)
                }
            }
            .frame(height: Self.rowHeight)
            // Layout padding only; it is transparent and cannot take a touch.
            .padding(.bottom, Self.pointerLift)
            Rectangle().fill(Self.seam).frame(height: 0.5)
            HStack(spacing: 0) {
                textKey(NSLocalizedString("复制", comment: ""), action: copy)
                seamView
                textKey(NSLocalizedString("粘贴", comment: ""), action: paste)
                seamView
                textKey(NSLocalizedString("键盘", comment: ""), action: showKeyboard)
            }
            .frame(height: Self.rowHeight)
        }
        .frame(maxWidth: .infinity)
        // The keys themselves have to reach the bottom edge, so the whole bar
        // ignores the safe area and keeps only a few points of clearance. A
        // larger inset here is what left the strip of video the user saw.
        .padding(.bottom, 6)
        // Fully transparent: the pointer icons carry their own light fill and
        // outline, so they read over the video, and the labels are white with a
        // shadow. A tinted dock was what the user saw as grey keys.
        .ignoresSafeArea(edges: .bottom)
        .environment(\.layoutDirection, .leftToRight)
        .onAppear {
            // A pointer key sends whatever position the mouse input holds. Put it
            // in the middle of the remote when nothing has aimed it yet.
            if mouse.virtualPointer == nil { mouse.virtualPointer = CGPoint(x: 0.5, y: 0.5) }
        }
    }

    private var seamView: some View {
        Rectangle().fill(Self.seam).frame(width: 0.5).frame(maxHeight: .infinity)
    }

    private func iconKey(_ asset: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            // No chip: the icon sits on the dock, transparent behind it.
            Image(asset)
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: 20)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
    }

    private func textKey(_ title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(.white)
                .shadow(color: .black.opacity(0.75), radius: 2, y: 0.5)
                .lineLimit(1)
                .minimumScaleFactor(0.7)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
    }

    /// Dragging scrolls continuously; a tap does not, because a single tap has
    /// no direction to infer.
    private var wheelKey: some View {
        WheelSurface(mouse: mouse)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .accessibilityElement()
            .accessibilityLabel(NSLocalizedString("滚轮", comment: ""))
            .accessibilityAdjustableAction { direction in
                switch direction {
                case .increment: mouse.scroll(1)
                case .decrement: mouse.scroll(-1)
                default: break
                }
            }
    }

    private func click(left: Bool) {
        mouse.setVirtualButton(left: left, down: true)
        mouse.setVirtualButton(left: left, down: false)
    }
}

/// Wheel tread icon plus the drag that turns finger distance into scroll ticks.
private struct WheelSurface: View {
    let mouse: RemoteMouseInput
    @State private var lastTranslation: CGFloat = 0
    @State private var remainder: CGFloat = 0

    var body: some View {
        ZStack {
            Image("FunctionKeyWheel")
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: 22)
                .allowsHitTesting(false)
            Color.clear.contentShape(Rectangle())
        }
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
    }
}
