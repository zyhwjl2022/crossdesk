import SwiftUI

/// Session controls floating over the video.
///
/// The bottom edge carries the clipboard keys. Above them, each pointer key sits
/// centred on the seam between two of those keys, so its horizontal position is
/// derived from the row's width rather than hard-coded. The wheel lives on the
/// right edge, well above the keys, with a track it slides in while scrolling.
///
/// The pointer icons keep their own navy and blue: templating them would flatten
/// the highlighted half that tells left from right, which is why they are drawn
/// at original colour rather than as a tinted symbol.
struct SessionFunctionBar: View {
    let mouse: RemoteMouseInput
    let copy: () -> Void
    let paste: () -> Void
    let showKeyboard: () -> Void

    private static let rowHeight: CGFloat = 64
    private static let iconSize: CGFloat = 40
    /// Fixed box both bottom icons are scaled into, so a symbol and a bitmap end
    /// up the same visual size.
    /// Visible height of a symbol, and the frame the padded APK bitmap needs to
    /// show its glyph at that same height (72/43 of it).
    private static let symbolIconHeight: CGFloat = 20
    private static let assetIconHeight: CGFloat = 30
    /// Fixed slot so the captions below all sit on one baseline.
    private static let iconSlotHeight: CGFloat = 30
    private static let iconLiftAboveRow: CGFloat = 40
    /// Both pointer keys are drawn this much closer to the middle than the seam.
    private static let iconInsetTowardsCentre: CGFloat = 10
    private static let wheelTrackHeight: CGFloat = 90
    private static let wheelLiftAboveRow: CGFloat = 160
    /// The track is exactly as wide as the wheel it holds (72x102 at 30 pt high
    /// is about 21 pt), so it reads as a slot rather than a panel.
    private static let wheelColumnWidth: CGFloat = 22
    /// Tall enough to hold the wheel track at its lift, the icons and the row.
    private static let containerHeight: CGFloat =
        rowHeight + wheelLiftAboveRow + wheelTrackHeight

    var body: some View {
        GeometryReader { proxy in
            let width = proxy.size.width
            let height = proxy.size.height
            let dockTop = height - Self.rowHeight
            ZStack(alignment: .topLeading) {
                HStack(spacing: 0) {
                    // The UU APK has no copy or paste icon, so those two use SF
                    // Symbols; the keyboard one comes from that APK. No dividers
                    // between the keys.
                    bottomKey(NSLocalizedString("复制", comment: ""),
                              systemImage: "doc.on.doc", action: copy)
                    bottomKey(NSLocalizedString("键盘", comment: ""),
                              asset: "FunctionKeyKeyboard", action: showKeyboard)
                    bottomKey(NSLocalizedString("粘贴", comment: ""),
                              systemImage: "doc.on.clipboard", action: paste)
                }
                .frame(width: width, height: Self.rowHeight)
                .position(x: width / 2, y: dockTop + Self.rowHeight / 2)

                // Three equal cells put the seams at one third and two thirds,
                // which is where the pointer keys belong.
                iconKey("FunctionKeyLeft", label: NSLocalizedString("左键", comment: "")) {
                    click(left: true)
                }
                .position(x: width / 3 + Self.iconInsetTowardsCentre,
                          y: dockTop - Self.iconLiftAboveRow - Self.iconSize / 2)

                iconKey("FunctionKeyRight", label: NSLocalizedString("右键", comment: "")) {
                    click(left: false)
                }
                .position(x: width * 2 / 3 - Self.iconInsetTowardsCentre,
                          y: dockTop - Self.iconLiftAboveRow - Self.iconSize / 2)

                wheelKey
                    .position(x: width - Self.wheelColumnWidth / 2 - 12,
                              y: dockTop - Self.wheelLiftAboveRow - Self.wheelTrackHeight / 2)
            }
        }
        .frame(height: Self.containerHeight)
        .ignoresSafeArea(edges: .bottom)
        .environment(\.layoutDirection, .leftToRight)
    }

    private func iconKey(_ asset: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(asset)
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: Self.iconSize)
                .frame(width: Self.iconSize, height: Self.iconSize)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
    }

    private func bottomKey(_ title: String,
                           systemImage: String? = nil,
                           asset: String? = nil,
                           action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 3) {
                // Both kinds are scaled into the same box. A symbol at a given
                // font size draws far smaller than a bitmap at that height, so
                // matching font size to height left the two rows looking unlike
                // each other.
                // Normalise by what the eye sees, not by the image frame. The
                // keyboard bitmap is 72x72 with its glyph in a 51x43 middle, so
                // a shared frame height would still render it smaller; drawing it
                // at a larger frame makes its glyph match a symbol's bounding box.
                Group {
                    if let systemImage {
                        Image(systemName: systemImage)
                            .resizable()
                            .scaledToFit()
                            .frame(height: Self.symbolIconHeight)
                    } else if let asset {
                        Image(asset)
                            .resizable()
                            .renderingMode(.original)
                            .scaledToFit()
                            .frame(height: Self.assetIconHeight)
                    }
                }
                .frame(maxWidth: .infinity)
                .frame(height: Self.iconSlotHeight)
                .foregroundStyle(.white)
                .shadow(color: .black.opacity(0.8), radius: 2, y: 0.5)
                Text(title)
                    .font(.system(size: 10, weight: .medium))
                    .foregroundStyle(.white)
                    .shadow(color: .black.opacity(0.8), radius: 2, y: 0.5)
                    .lineLimit(1)
                    .fixedSize()
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
    }

    private var wheelKey: some View {
        WheelTrack(mouse: mouse)
            .frame(width: Self.wheelColumnWidth, height: Self.wheelTrackHeight)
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

/// A track with the wheel icon sliding inside it. The scroll mapping is unchanged
/// — finger down scrolls the remote down, 10 pt per tick — the travel is only a
/// visual readout that springs back when the finger lifts.
private struct WheelTrack: View {
    let mouse: RemoteMouseInput
    private static let wheelHeight: CGFloat = 30
    private static let trackHeight: CGFloat = 90
    @State private var offset: CGFloat = 0
    @State private var lastTranslation: CGFloat = 0
    @State private var remainder: CGFloat = 0

    private var travel: CGFloat { (Self.trackHeight - Self.wheelHeight) / 2 }

    var body: some View {
        ZStack {
            // 22 pt wide, so any radius past half of that rounds the ends into
            // a capsule. A small radius keeps it a rectangle with softened corners.
            RoundedRectangle(cornerRadius: 5, style: .continuous)
                .fill(Color.white.opacity(0.22))
            Image("FunctionKeyWheel")
                .resizable()
                .renderingMode(.original)
                .scaledToFit()
                .frame(height: Self.wheelHeight)
                .offset(y: offset)
                .animation(.interactiveSpring(response: 0.22, dampingFraction: 0.82), value: offset)
        }
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .onChanged { value in
                    let delta = value.translation.height - lastTranslation
                    lastTranslation = value.translation.height
                    offset = min(max(offset + delta, -travel), travel)
                    remainder += delta
                    let ticks = Int(remainder / 10)
                    guard ticks != 0 else { return }
                    for _ in 0..<min(abs(ticks), 32) { mouse.scroll(ticks > 0 ? -1 : 1) }
                    remainder -= CGFloat(ticks) * 10
                }
                .onEnded { _ in
                    lastTranslation = 0
                    remainder = 0
                    withAnimation(.spring(response: 0.3, dampingFraction: 0.7)) { offset = 0 }
                }
        )
    }
}
