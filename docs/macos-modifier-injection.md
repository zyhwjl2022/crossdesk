# macOS 修饰键注入：缺少设备相关位导致豆包输入法语音快捷键失效

**现象**：Windows 远控 macOS，按 Option+Command 无法唤起豆包输入法的语音输入；用键盘测试工具能看到两个键被按下；在 Mac 本机键盘上按同样组合正常。网易 UU 远程同样场景可以触发。

## 结论

macOS host 注入的 `flagsChanged` 事件只带了**设备无关位**（Shift/Control/Option/Command 四个 mask），没有带**设备相关位**（IOKit `NX_DEVICE*KEYMASK`，用于区分左右）。豆包的 ASR 快捷键引擎会按 keyCode 解析物理侧（`ASRShortcutModifierFlags.sideFlag(forKeyCode:)` / `modifierStateMatches`），事件里没有侧位就判定组合无效并丢弃（其日志对应 `[Chord] mixed-flags cancel` / `ignore exact chord from foreign modifier`）。

真实键盘的事件一定带这些位；`CGEventPost` 注入的事件不会自动补，必须自己设。

## 证据

用事件 tap 抓同一台 Mac 上两边的实际注入（都是 `CGEventPost(kCGHIDEventTap)`、都是 flagsChanged、keyCode 都是 55/58）：

| | Command 按下 | Option 按下 |
|---|---|---|
| CrossDesk | `kc=55 flags=0x20100000` | `kc=58 flags=0x20180000` |
| UU Remote | `kc=55 flags=0x20100008` | `kc=58 flags=0x20180028` |

`0x08` = `NX_DEVICELCMDKEYMASK`（左 Command），`0x20` = `NX_DEVICELALTKEYMASK`（左 Option）。差别只有这两个低位（`userData`、event source 经实测都不影响）。

把豆包设为当前输入法后，用合成事件做对照（观察默认输入设备 `kAudioDevicePropertyDeviceIsRunningSomewhere` 是否被打开）：

| 事件 flags | 语音输入是否被唤起 |
|---|---|
| 只有设备无关位（修复前） | 否 |
| 设备无关位 + 设备相关位 | 是（任意 source、有无 `userData`、有无 `kCGEventFlagNonCoalesced` 均可） |

## 修复

`MacKeyboardModifierState` 增加 `device_flags()`，按左右状态返回 `NX_DEVICE*KEYMASK`；`PlatformKeyboardCapturer::SendKeyboardCommand` 把它并入事件 flags。通用 VK（0x10/0x11/0x12）按左侧处理，与原有的左右状态映射一致。

单测：`apps/desktop/tests/macos_keyboard_modifier_state_test.cpp`。

## 注意

- 不要为了兼容某个输入法去掉 `kCGEventSourceUserData` 标记：它用于让 CrossDesk 自己的事件 tap 和隐私模式放行注入事件，实测与豆包无关。
- 合并上游时若上游改写了 `SendKeyboardCommand`，保留 `device_flags()` 的并入；上游目前（`dev` 分支）仍未带设备相关位。
