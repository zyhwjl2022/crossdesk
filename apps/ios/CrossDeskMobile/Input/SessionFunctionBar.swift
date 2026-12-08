import SwiftUI

/// Session controls floating over the video.
///
/// The bottom edge carries the keys the remote platform expects: clipboard keys for
/// a desktop, navigation keys (back / home / menu) for Android. Above them, each
/// pointer key sits centred on the seam between two of those keys, so its
/// horizontal position follows the same divisions. The wheel lives on the right
/// edge, well above the keys, with a track it slides in while scrolling.
///
/// The pointer icons keep their own navy and blue: templating them would flatten
/// the highlighted half that tells left from right, which is why they are drawn
/// at original colour rather than as a tinted symbol.
struct SessionFunctionBar: View {
    /// Which set of keys the bottom row shows.
    enum Layout {
        case desktop
        case android
    }

    private static let desktopSeams: (CGFloat, CGFloat) = (1.0 / 3.0, 2.0 / 3.0)
    private static let androidSeams: (CGFloat, CGFloat) = (0.25, 0.75)

    let mouse: RemoteMouseInput
    let layout: Layout
    let copy: () -> Void
    let paste: () -> Void
    let back: () -> Void
    let home: () -> Void
    let menu: () -> Void
    let showKeyboard: () -> Void

    /// Height the Android layout occupies at the bottom edge. The session reserves
    /// exactly this much so the keys sit below the picture instead of over it.
    static let androidReservedHeight: CGFloat = 44

    private static let desktopRowHeight: CGFloat = 64
    /// Android shows icons only, so its row is just the icon slot plus padding.
    private static let androidRowHeight: CGFloat = androidReservedHeight
    /// Touch target around each Android key's artwork.
    private static let androidKeyTouchSize: CGFloat = 44
    private static let iconSize: CGFloat = 52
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
    private static let wheelTrackHeight: CGFloat = 117
    private static let wheelLiftAboveRow: CGFloat = 160
    /// The track is exactly as wide as the wheel it holds (72x102 at 30 pt high
    /// is about 21 pt), so it reads as a slot rather than a panel.
    private static let wheelColumnWidth: CGFloat = 28.6
    private var rowHeight: CGFloat {
        layout == .android ? Self.androidRowHeight : Self.desktopRowHeight
    }
    /// Tall enough to hold the wheel track at its lift, the icons and the row.
    /// Android has no pointer keys and no wheel, so it only reserves the row.
    private var containerHeight: CGFloat {
        layout == .android ? rowHeight : rowHeight + Self.wheelLiftAboveRow + Self.wheelTrackHeight
    }

    /// Half of each artwork's original size. Positions anchor to these, so an
    /// enlargement grows the icon around a fixed centre instead of moving it.
    private static let pointerCenterInset: CGFloat = 20
    private static let wheelCenterInset: CGFloat = 11
    private static let wheelTrackCenterInset: CGFloat = 45

    private var leftSeam: CGFloat {
        layout == .android ? Self.androidSeams.0 : Self.desktopSeams.0
    }
    private var rightSeam: CGFloat {
        layout == .android ? Self.androidSeams.1 : Self.desktopSeams.1
    }

    var body: some View {
        GeometryReader { proxy in
            let width = proxy.size.width
            let height = proxy.size.height
            let dockTop = height - rowHeight
            ZStack(alignment: .topLeading) {
                HStack(spacing: 0) {
                    // The UU APK has no copy or paste icon, so those two use SF
                    // Symbols; the keyboard one comes from that APK. No dividers
                    // between the keys.
                    switch layout {
                    case .desktop:
                        bottomKey(NSLocalizedString("复制", comment: ""),
                                  systemImage: "doc.on.doc", action: copy)
                        bottomKey(NSLocalizedString("键盘", comment: ""),
                                  asset: "FunctionKeyKeyboard", action: showKeyboard)
                        bottomKey(NSLocalizedString("粘贴", comment: ""),
                                  systemImage: "doc.on.clipboard", action: paste)
                    case .android:
                        bottomKey(NSLocalizedString("返回", comment: ""),
                                  systemImage: "chevron.backward", action: back)
                        bottomKey(NSLocalizedString("主页", comment: ""),
                                  systemImage: "house", action: home)
                        bottomKey(NSLocalizedString("菜单", comment: ""),
                                  systemImage: "line.3.horizontal", action: menu)
                        bottomKey(NSLocalizedString("键盘", comment: ""),
                                  asset: "FunctionKeyKeyboard", action: showKeyboard)
                    }
                }
                .frame(width: width, height: rowHeight)
                .position(x: width / 2, y: dockTop + rowHeight / 2)

                // Pointer keys and the wheel drive a desktop cursor. An Android
                // host takes touches directly, so they are left out entirely.
                if layout == .desktop {
                    // The pointer keys straddle the seams of the row below, so
                    // their positions follow however many keys that row has.
                    iconKey("FunctionKeyLeft", label: NSLocalizedString("左键", comment: "")) {
                        click(left: true)
                    }
                    .position(x: width * leftSeam + Self.iconInsetTowardsCentre,
                              y: dockTop - Self.iconLiftAboveRow - Self.pointerCenterInset)

                    iconKey("FunctionKeyRight", label: NSLocalizedString("右键", comment: "")) {
                        click(left: false)
                    }
                    .position(x: width * rightSeam - Self.iconInsetTowardsCentre,
                              y: dockTop - Self.iconLiftAboveRow - Self.pointerCenterInset)

                    wheelKey
                        .position(x: width - Self.wheelCenterInset - 12,
                                  y: dockTop - Self.wheelLiftAboveRow - Self.wheelTrackCenterInset)
                }
            }
        }
        .frame(height: containerHeight)
        // Both layouts reach the physical edge; the Android keys float over the
        // bottom of the picture rather than owning a band below it.
        .ignoresSafeArea(edges: .bottom)
        // The bar is hosted inside a full-screen frame. Without this it would
        // intercept every touch over the picture — which is exactly what happened
        // once the row stopped carrying captions. Hit testing is limited to the
        // bar's own rectangle so taps elsewhere reach the remote.
        .contentShape(Rectangle())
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

    /// Both kinds are scaled into the same box. A symbol at a given font size
    /// draws far smaller than a bitmap at that height, so matching font size to
    /// height left the two rows looking unlike each other. Normalise by what the
    /// eye sees: the keyboard bitmap is 72x72 with its glyph in a 51x43 middle, so
    /// it needs a larger frame for its glyph to match a symbol's bounding box.
    @ViewBuilder
    private func bottomIcon(systemImage: String?, asset: String?) -> some View {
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

    @ViewBuilder
    private func bottomKey(_ title: String,
                           systemImage: String? = nil,
                           asset: String? = nil,
                           action: @escaping () -> Void) -> some View {
        if layout == .android {
            // The keys float over the picture, so only the artwork takes taps and
            // the gaps fall through to the remote. The cell must be sized with a
            // layoutPriority-free spacer instead of a full-size frame: a frame
            // stretched to the cell intercepted every touch in that band, and the
            // remote stopped receiving taps altogether.
            Button(action: action) {
                bottomIcon(systemImage: systemImage, asset: asset)
                    // A minimum touch target around the artwork. The glyph itself
                    // is only about 20 pt, which is far too small to aim at; 44 pt
                    // is the usual minimum and stays well inside the cell, so the
                    // gaps still reach the remote.
                    .frame(width: Self.androidKeyTouchSize,
                           height: Self.androidKeyTouchSize)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(title)
            .frame(maxWidth: .infinity)
        } else {
            desktopKey(title, systemImage: systemImage, asset: asset, action: action)
        }
    }

    private func desktopKey(_ title: String,
                            systemImage: String?,
                            asset: String?,
                            action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 3) {
                bottomIcon(systemImage: systemImage, asset: asset)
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
    private static let wheelHeight: CGFloat = 39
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
