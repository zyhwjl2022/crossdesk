# iOS 端适配 Android 被控端：改动清单

> 给 iOS 开发 Agent 的任务单。目标：iOS 把 Android 设备当作普通 CrossDesk 被控端连接，并按 Android 语义调整会话工具栏。
>
> 约束：只改本 fork 的 `feat/all-enhancements`，不提上游 PR；不新增第三方依赖；不改 MiniRTC 协议。

## 0. 背景

Android 被控端（root 守护进程）通过 MiniRTC 上报 `host_information.platform = "android"`。`HostPlatformName()` 已经返回 `"android"`（`libs/wire/src/remote_action.cpp:167`），iOS 桥接原样透传（`apps/ios/CrossDeskMobile/Bridge/CrossDeskRTCBridge.mm:2050`），**协议与桥接层不需要改**。

Swift 侧当前只认 `windows/macos/linux/ios`，且底部工具栏固定为“复制 / 键盘 / 粘贴”。本任务补齐平台识别，并在被控端为 Android 时把工具栏换成“返回 / 主页 / 菜单 / 键盘”。

## 1. 平台识别

### 1.1 `apps/ios/CrossDeskMobile/RecentConnection.swift:5`

```swift
enum RemoteHostPlatform: String, Codable {
    case unknown, windows, macos, linux, ios, android

    var displayName: String {
        switch self {
        ...
        case .ios: return "iOS"
        case .android: return "Android"
        case .unknown: return NSLocalizedString("未知", comment: "")
        }
    }
}
```

`init(from:)` 已经 `?? .unknown` 兜底，旧版本 App 读到 `"android"` 不会崩，只是显示“未知”；不需要迁移。

### 1.2 `apps/ios/CrossDeskMobile/ContentView.swift:810`（`RecentConnectionCard.platformColors`）

```swift
case .android:
    return [Color(red: 0.20, green: 0.55, blue: 0.25),
            Color(red: 0.28, green: 0.65, blue: 0.33)]
```

`displayName` 与辅助功能标签（:840、:846）自动跟随。

### 1.3 `apps/ios/CrossDeskMobile/Input/RemoteShortcuts.swift`

```swift
static let platforms = ["windows", "macos", "linux", "android"]   // :19
...
case "android": return "Android"                                   // platformName，:58 附近
```

`items(platform:)`（:86）里：

- 顶部的“常用”（复制/粘贴/剪切/全选…）只对桌面平台有意义，**Android 不生成**；
- `system` 预设保持 Windows/macOS/Linux 三段，**Android 不生成**；
- 保留“按键”组（Esc/Tab/Enter/Backspace/Delete/方向键/F1–F12）和“我的”自定义；
- `valid`（:65）只对 Windows 拦 Ctrl+Shift+Delete，不用改。

### 1.4 `apps/ios/CrossDeskMobile/Input/RemoteShortcutPanel.swift:12-13`

两个常量改成按平台计算，Android 不显示“常用/系统”两个空 tab：

```swift
private var groups: [String] {
    platform == "android" ? ["keys", "mine"] : ["common", "keys", "system", "mine"]
}
private var labels: [String] {
    platform == "android" ? ["按键", "我的"] : ["常用", "按键", "系统", "我的"]
}
```

并把 `:51` 的 Linux 桌面方案分支条件保持为 `platform == "linux"`，Android 不进。

### 1.5 测试 `apps/ios/tests/recent_connection_test.py:47`

```python
let platforms: [RemoteHostPlatform] = [.windows, .linux, .macos, .ios, .android, .unknown]
```

追加断言：

```swift
expect(RemoteHostPlatform(rawValue: "android")?.displayName == "Android",
       "Android has a readable platform name")
```

## 2. 工具栏：Android 用“返回 / 主页 / 菜单 / 键盘”

当前底部工具栏是 `apps/ios/CrossDeskMobile/Input/SessionFunctionBar.swift`，三个键“复制 / 键盘 / 粘贴”。Android 被控端上改成四个键“返回 / 主页 / 菜单 / 键盘”，其余平台保持原样。

### 2.1 `SessionFunctionBar`

增加布局参数（建议用枚举，避免多个互斥 Bool）：

```swift
struct SessionFunctionBar: View {
    enum Layout { case desktop, android }

    let mouse: RemoteMouseInput
    let layout: Layout
    let copy: () -> Void
    let paste: () -> Void
    let back: () -> Void
    let home: () -> Void
    let menu: () -> Void
    let showKeyboard: () -> Void
```

底部一行按 `layout` 分支：

```swift
HStack(spacing: 0) {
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
```

指针键位置随按键数变化。现在是 3 格、指针对齐 1/3 与 2/3 的缝；Android 是 4 格，改成 1/4 与 3/4：

```swift
private var leftSeam: CGFloat { layout == .android ? 0.25 : 1.0 / 3.0 }
private var rightSeam: CGFloat { layout == .android ? 0.75 : 2.0 / 3.0 }

iconKey("FunctionKeyLeft", label: ...)
    .position(x: width * leftSeam + Self.iconInsetTowardsCentre,
              y: dockTop - Self.iconLiftAboveRow - Self.iconSize / 2)
iconKey("FunctionKeyRight", label: ...)
    .position(x: width * rightSeam - Self.iconInsetTowardsCentre,
              y: dockTop - Self.iconLiftAboveRow - Self.iconSize / 2)
```

同时更新文件头部注释：“bottom edge carries the clipboard keys”改为说明桌面是剪贴板键、Android 是导航键。

### 2.2 `RemoteSessionView.swift:284`

```swift
SessionFunctionBar(
    mouse: mouseInput,
    layout: session.remotePlatform == .android ? .android : .desktop,
    copy: { session.sendCopyCommand() },
    paste: { session.sendPasteCommand() },
    back: { session.sendAndroidGlobalAction(.back) },
    home: { session.sendAndroidGlobalAction(.home) },
    menu: { session.sendAndroidGlobalAction(.menu) },
    showKeyboard: { keyboardInputVisible = true }
)
```

### 2.3 `RemoteSessionModel.swift` 新增动作

```swift
enum AndroidGlobalAction: UInt {
    case back = 0xA6   // VK_BROWSER_BACK
    case home = 0xAC   // VK_BROWSER_HOME
    case menu = 0x5D   // VK_APPS
}

func sendAndroidGlobalAction(_ action: AndroidGlobalAction) {
    guard hasNetworkConsent, isConnected, remotePlatform == .android,
          !privacyScreen.unlockNotice else { return }
    // 单键按下+抬起，走现有 keyboard 流。
    sendKeyChord(action.rawValue, modifiers: [])
}
```

`sendKeyChord` 在 `RemoteSessionModel.swift:1676`，桥接层限制 `keyCode <= 255`，三个值都在范围内。

### 2.4 键值契约（给 Android host 实现方）

| 工具栏 | 发送的 `key_value` | Android host 映射 |
| --- | --- | --- |
| 返回 | `0xA6`（VK_BROWSER_BACK） | `KEYCODE_BACK`（4） |
| 主页 | `0xAC`（VK_BROWSER_HOME） | `KEYCODE_HOME`（3） |
| 菜单 | `0x5D`（VK_APPS） | `KEYCODE_APP_SWITCH`（187），即“最近任务” |

选 `VK_BROWSER_*` 而不是 Android keycode，是为了不和桌面的 Home/Backspace 语义冲突；这三个值普通键盘不会产生。如果“菜单”需要的是旧式菜单键，host 侧改映射到 `KEYCODE_MENU`（82）即可，iOS 不用改。

## 3. 会话内其它 Android 适配（建议一并处理）

| 位置 | 现状 | 建议 |
| --- | --- | --- |
| `RemoteSessionView.swift:1724` Ctrl+Alt+Del | 仅 `.windows` 显示 | 保持，Android 不显示 |
| `RemoteSessionModel.swift:1689` Cmd/Ctrl 互换 | 仅 `.macos` 用 91 | 保持，Android 用 17 |
| `RemoteSessionView.swift` 剪贴板按钮 | 所有平台显示 | Android host 首版若不支持文本注入，可对 `.android` 隐藏，或保留但 host 忽略；二选一，需在 PR 说明 |
| `RemoteSessionModel.swift:469` `supportsNativeTouch` | 由 host 上报 | 不要按平台屏蔽；Android host 会广告 `supports_native_touch = true`，原生触控开关应出现 |
| 隐私屏 | 由 host 上报 `supports_privacy_screen` | Android host 首版报 `false`，按钮自动隐藏，无需改 |

## 4. 本地化

新增三个展示键：`主页`、`菜单`（`返回` 已存在）。在 `localization/catalog.json` 的 `platforms.ios` 中补条目，然后运行：

```bash
python3 localization/generate.py
python3 localization/generate.py --check
```

`Android` 是产品名，不需要本地化。

## 5. 验证

```bash
# 平台持久化与未知值兜底
python3 apps/ios/tests/recent_connection_test.py

# 其它受影响测试
python3 apps/ios/tests/video_settings_test.py
python3 apps/ios/tests/privacy_controls_test.py

# 本地化资源一致性
python3 localization/generate.py --check

# 未签名构建（可选，走 fork-ios.yml 或本机 xcodebuild）
```

手工验收清单：

1. 连接 Android 被控端，首页最近连接卡片显示 “Android” 和绿色卡片；
2. 会话底部显示“返回 / 主页 / 菜单 / 键盘”，左/右指针键分别位于 1/4、3/4；
3. 点返回/主页/菜单，Android 分别回到上一屏、桌面、最近任务；
4. 连接 Windows/macOS/Linux 时仍是“复制 / 键盘 / 粘贴”，行为不变；
5. 断开重连后平台与工具栏仍然正确；旧版本 App 读到 Android 记录显示“未知”但不崩。

## 6. 非目标

- 不实现 ADB/scrcpy 客户端；
- 不实现 frp Visitor；
- 不改 MiniRTC 或 `RemoteAction` 协议；
- 不新增 Android 专属的会话页面。
