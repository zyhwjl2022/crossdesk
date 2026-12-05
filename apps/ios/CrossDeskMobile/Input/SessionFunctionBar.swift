import SwiftUI

/// Function keys docked to bottom edge of the session screen: pointer keys on
/// the upper row, clipboard and keyboard on the lower one.
///
/// The pointer icons come from the UU Remote APK, so they keep their own navy
/// and blue palette and are drawn with original colours — templating them would
/// flatten the highlighted half that tells left from right. That only works on a
/// light chip, so the chips stay light in both appearances and the label ink is
/// fixed rather than `.primary`.
struct SessionFunctionBar: View {
    let mouse: RemoteMouseInput
    let copy: () -> Void
    let paste: () -> Void
    let showKeyboard: () -> Void

    /// Matches the navy the pointer icons are drawn with.
    private static let ink = Color(red: 4 / 255, green: 11 / 255, blue: 24 / 255)
    private static let chip = Color.white.opacity(0.92)
    private static let rowHeight: CGFloat = 52

    var body: some View {
        VStack(spacing: 8) {
            HStack(spacing: 8) {
                iconKey("FunctionKeyLeft", label: NSLocalizedString("左键", comment: "")) {
                    click(left: true)
                }
                wheelKey
                iconKey("FunctionKeyRight", label: NSLocalizedString("右键", comment: "")) {
                    click(left: false)
                }
            }
            HStack(spacing: 8) {
                textKey(NSLocalizedString("复制", comment: ""), action: copy)
                textKey(NSLocalizedString("粘贴", comment: ""), action: paste)
                textKey(NSLocalizedString("键盘", comment: ""), action: showKeyboard)
            }
        }
        .padding(.horizontal, 12)
        .padding(.top, 8)
        .padding(.bottom, 8)
        .frame(maxWidth: .infinity)
        .background {
            Rectangle()
                .fill(.ultraThinMaterial)
                .overlay(alignment: .top) {
                    Rectangle()
                        .fill(Color.primary.opacity(0.12))
                        .frame(height: 0.5)
                }
                // The bar has to reach the physical bottom edge. Its content
                // stays inside the safe area, so the home indicator never covers
                // a key, while the material closes the gap the user saw.
                .ignoresSafeArea(edges: .bottom)
        }
        .environment(\.layoutDirection, .leftToRight)
        .onAppear {
            // A pointer key sends whatever position the mouse input holds. Put it
            // in the middle of the remote when nothing has aimed it yet.
            if mouse.virtualPointer == nil { mouse.virtualPointer = CGPoint(x: 0.5, y: 0.5) }
        }
    }

    private func iconKey(_ asset: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(asset)
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: 26)
                .frame(maxWidth: .infinity)
                .frame(height: Self.rowHeight)
                .background(Self.chip, in: RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
    }

    private func textKey(_ title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(Self.ink)
                .lineLimit(1)
                .minimumScaleFactor(0.7)
                .frame(maxWidth: .infinity)
                .frame(height: Self.rowHeight)
                .background(Self.chip, in: RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
    }

    /// One cell, tapped high for up and low for down. Splitting it into two
    /// stacked buttons would leave each half under the minimum touch target.
    private var wheelKey: some View {
        ZStack {
            Image("FunctionKeyWheel")
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: 30)
                .allowsHitTesting(false)
            VStack(spacing: 0) {
                Color.clear
                    .contentShape(Rectangle())
                    .onTapGesture { mouse.scroll(1) }
                Color.clear
                    .contentShape(Rectangle())
                    .onTapGesture { mouse.scroll(-1) }
            }
        }
        .frame(maxWidth: .infinity)
        .frame(height: Self.rowHeight)
        .background(Self.chip, in: RoundedRectangle(cornerRadius: 10, style: .continuous))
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
