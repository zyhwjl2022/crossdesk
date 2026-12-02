# Windows 端四项增强：可行性分析与实施规划

> 分析基线：`zyhwjl2022/crossdesk`（fork，上游 `kunkundi/crossdesk`），分支 `mcp`，提交 `d8461db3`。
> 范围：Windows **控制端**（发起远程连接的桌面客户端），不涉及被控端、macOS/Linux/移动端。
> 方法：只读代码调研 + 关键行号核对；未修改任何源码。本文档为规划件，不进入构建。
> 结论中的工作量以「一名熟悉本仓库的 C++/Slint 工程师 + 一台 Windows 真机」估算。
>
> **证据等级**：文中 `file:line` 引用均经核对；凡涉及运行时行为而仓库内无法证明的（Slint 按键 `event.text` 取值、窗口级透明、UIPI 跨完整性转发），已在正文标注「需实测」，并集中到 §7 的 M0 验证项。

---

## 0. 结论速览

| # | 需求 | 可行性 | 推荐落点 | 预估 | 风险 |
|---|------|--------|----------|------|------|
| 1 | Ctrl+Alt+F 全屏 | **可行**，但不能用常规做法 | 在 Windows 键盘捕获钩子内拦截（不是 Slint 快捷键） | 1–1.5 人日 | 中低 |
| 2 | 控制栏 5 秒无操作自动收回 | **可行**，纯 Slint 改动 | `stream_window.slint` 控制栏状态机 | 0.5–1 人日 | 低 |
| 3 | 近期连接 → 桌面快捷方式 → 直连 | **可行**，需新增跨进程通道 | `.lnk`（exe + `--connect <ID>`）+ 激活消息 + rendezvous 文件 | 3–5 人日 | 中 |
| 4 | 常驻简化网络状态浮层 | **可行**（已定为窗口内覆盖层） | `stream_window.slint` 内嵌视频区右上角覆盖层 + 完整面板内「常驻」开关 | 1.5–2.5 人日 | 中低 |

四项合计 **约 7–11 人日开发 + 2–3 人日 Windows 真机回归**。四项彼此独立，可并行；建议顺序 **2 → 1 → 4 → 3**（由小到大、由独立到跨模块）。

**一句话风险提示**：需求 1 的真实难点不是全屏，而是「按键根本到不了 UI 层」；需求 3 的真实难点不是创建 `.lnk`，而是「应用已在运行时如何把目标设备 ID 传进去」。

---

## 1. 现有实现的关键事实

| # | 事实 | 证据 | 对需求的影响 |
|---|------|------|--------------|
| F-1 | 串流窗口是独立 Slint 顶层窗口，每个会话一份；控制栏、统计面板都是窗口内的 Slint 元素，浮在视频之上 | `apps/desktop/src/gui/ui/stream_window.slint:373`；`gui_application.cpp:2479`（`BindStreamCallbacks`）、`4213`（`InitializeStreamWindow`） | 需求 2、4 都可以只改这一个 `.slint` 文件 |
| F-2 | 视频由 GL 在 Slint 同一帧缓冲中「先画视频、后画界面」，所以界面元素的半透明能与远程画面混合 | `apps/desktop/src/gui/rendering/slint_video_presenter.cpp:118-150`（`set_rendering_notifier` + `RenderingSetup`） | 需求 4 的「接近透明的白底」在窗口内可直接实现，无需窗口级透明 |
| F-3 | 全屏切换是纯 Slint API：`window.set_fullscreen(bool)` + `fullscreen-enabled` 属性，Windows 无平台层代码 | `gui_application.cpp:2739-2750`；`stream_window.slint:463-471` | 需求 1 只需找到「谁来触发」，切换逻辑可原样复用 |
| F-4 | 取得控制权后，Windows 低级键盘钩子会吞掉所有按键并直接转发远端，Slint 收不到 `key-pressed` | `apps/desktop/src/platform/windows/input/keyboard/keyboard_capturer.cpp:305-351`；`gui_application.cpp:5850-5873`（`SendKeyInput` 在原生捕获活跃时直接 return） | **需求 1 的关键约束**：Slint 内拦截只在「未取得控制权」时有效 |
| F-5 | 隐私屏热键 `Ctrl+Alt+Shift+F12` 用 `RegisterHotKey` 实现，但位于**被控端**隐私模块，且与独立消息线程绑定 | `platform/windows/privacy/privacy_backend_win.cpp:125` | 只能借鉴写法，不能直接复用 |
| F-6 | 控制栏：展开态 `control-expanded` 全仓仅两处写入（初值 + logo 点击），**没有任何自动收回通道**；现有 3 秒 idle 只作用于「已收起」的胶囊 | `stream_window.slint:514`、`517-529`、`889-896` | 需求 2 是在既有状态机上补一个 5 秒计时器 |
| F-7 | 网络统计值已全部具备：入/出码率、丢包率、视频延时、连接模式、分辨率、解码帧率；但**只有瞬时速率，没有累计字节**，且部分字段只在面板打开时采样 | `gui_application.cpp:4434-4512`；`net_traffic_stats_cache.h:164-171`；`received_video_stats.h` | 需求 4 不需要新采集，但要解除「面板打开才采样」的门控 |
| F-8 | 近期连接记录含 `remote_id`/`host_name`/AES 加密密码/`lan` 目标；按信令服务器分桶存放 | `thumbnail/thumbnail.h:37-45`；`thumbnail.cpp:151-166`；`settings_manager.cpp:667-670` | 快捷方式只应携带设备 ID；密码仍由本地加密记录提供 |
| F-9 | 存在程序化连接入口 `ConnectFromUi(id)`（校验 9 位 ID、复用记住的密码、必要时弹密码框） | `gui_application.cpp:5575-5613`；`connection_runtime.cpp:659`、`830` | 需求 3 的连接动作可直接复用，不必新写协议 |
| F-10 | 进程启动参数只有精确串匹配（`--autostart`/`--child`/服务命令等），**没有任何设备参数**；`Render::Run` 不接收 argv | `app/main.cpp:246`、`498-509`；`gui/render.h` | 需求 3 需要把「目标 ID」一路传进 GUI |
| F-11 | 第二实例目前只会「激活已有窗口」，激活消息**刻意不带载荷**（UIPI 说明） | `platform/windows/gui/instance_activation.cpp:89-105`、`118-124`、`149` | 需求 3 热启动必须新增载荷通道（见 4.5） |
| F-12 | POSIX 版激活通道**已支持 4096 字节载荷**，Windows 缺的只是实现 | `platform/common/posix_instance_activation.cpp:23`、`178-200` | 方案与既有架构一致，不是新范式 |
| F-13 | 全仓无 `IShellLink`/`.lnk` 运行时代码；安装包由 NSIS 建桌面快捷方式；Shell32/Ole32 已链接 | `scripts/windows/nsis_script.nsi:151`；`apps/desktop/xmake/platform.lua:44`；`targets.lua:680` | 需求 3 需新写约 80 行 COM 代码，链接配置基本不用动 |
| F-14 | 配置统一走 `ConfigCenter`（`config.ini` 的 `[Settings]`，每个开关一对 `Set*/Is*`） | `config_center.h:57-122`；`config_center.cpp:321-335` | 需求 4 的「常驻」开关持久化成本极低 |
| F-15 | 文案是**生成式**：改 `localization/catalog.json` → `python3 localization/generate.py`，禁止手改 `localization_data.h` | `localization/generate.py`；`localization_data.h:10` 注释 | 四项需求的新文案都要走这条链路（12 语言） |

---

## 2. 需求 1：Ctrl+Alt+F 全屏

### 2.1 现状与真正的难点

全屏本身是最简单的一环：`on_toggle_fullscreen`（`gui_application.cpp:2739`）取反属性并调用 `window.set_fullscreen()`，Windows 上没有额外平台代码。

难点在于**按键被谁拿到**：

1. 取得远程控制权后，`PlatformKeyboardCapturer` 安装 `WH_KEYBOARD_LL` 钩子，`HandleKeyboardInput` 对每个按键执行 `ForwardKey(...)` 后 `return true`（`keyboard_capturer.cpp:305-351`），即**吞掉按键、不再交给任何窗口**。
2. 因此 `stream_window.slint:1202-1222` 的 `key-pressed` 在控制中根本不会触发；`SendKeyInput` 也明确在原生捕获活跃时直接返回（`gui_application.cpp:5865-5867`）。
3. `RegisterHotKey` 同样无效：低级钩子先于系统热键匹配吞键，且未聚焦触发时无法判断该操作哪个窗口——恰恰不是需求场景。

### 2.2 三种落点对比

| 方案 | 有效性 | 改动面 | 结论 |
|------|--------|--------|------|
| A. Slint `key-pressed` 拦截 | 仅「未取得控制权 / 钩子安装失败降级 / 隐私屏阻断」时有效 | 极小（3–5 行） | 只能作降级路径 |
| B. `RegisterHotKey` + 独立消息线程 | 被钩子抢先吞键；且全局生效 | 中（新线程 + 窗口 + 消息泵） | 不推荐 |
| C. **在捕获钩子内识别并吞掉** | 控制中唯一可靠路径 | 中（5 处，见 2.4） | **推荐** |

### 2.3 推荐方案（C）

**已确认**：仅在「串流窗口在前台且已取得控制权」时生效；Ctrl+Alt+F 被本机吞掉，不再发往远端。

事件流：

```text
WH_KEYBOARD_LL (keyboard_capturer.cpp)
  → 判定 Ctrl+Alt 按下 且 vkCode == 0x46 ('F')
  → 吞掉 down 与后续 up（不进入 ForwardKey / 捕获队列）
  → 置 std::atomic<bool> toggle_fullscreen_request_
  → SessionDeviceManager::DrainCapturedKeyboardInput（session_device_manager.cpp:905）
     把请求转交 ApplicationState::InteractionState
  → GuiApplication::Tick（gui_application.cpp:3058 附近）exchange 请求
  → FindRemoteSession(controlled_remote_id_) → 抽出后的 ToggleStreamFullscreen(session)
```

判定要点：

- 修饰键用 `GetAsyncKeyState(VK_CONTROL/VK_MENU)` 判定，比钩子内部状态可靠；同时兼容「捕获开始前已按住的 Ctrl/Alt」。
- **down/up 必须成对吞**：只吞 down 会让远端收到孤立抬起；只吞 up 会残留本地按键状态。用 `swallowed_toggle_key_` 标记本次按键归属。
- 只在 `foreground_window == capture_window_` 时生效（钩子已有该判断，`keyboard_capturer.cpp:335`），窗口失焦自动失效，符合直觉。
- 只作用于 `controlled_remote_id_` 对应的会话窗口，多会话不会误伤。

### 2.4 改动清单

1. `apps/desktop/src/platform/windows/input/keyboard/keyboard_capturer.cpp` — `HandleKeyboardInput` 增加 Ctrl+Alt+F 分支：吞键 + 置位；新增私有成员 `std::atomic<bool> toggle_fullscreen_request_{false}`、`bool swallowed_toggle_key_{false}`。
2. `apps/desktop/src/device_controller/device_controller.h` — `KeyboardCapturer` 增加 `virtual bool TakeToggleFullscreenRequest() { return false; }`（默认实现，macOS/Linux 零改动）。
3. `apps/desktop/src/gui/features/devices/session_device_manager.cpp` — 在 `DrainCapturedKeyboardInput`（约 `:905`）中读取并转发请求。
4. `apps/desktop/src/gui/application/application_state.h` — `InteractionState`（`:23`）增加 `std::atomic<bool> toggle_stream_fullscreen_request_`。
5. `apps/desktop/src/gui/application/gui_application.cpp` — 把 `on_toggle_fullscreen`（`:2739-2750`）的 lambda 体抽成 `ToggleStreamFullscreen(StreamView&)`，回调与 Tick 共用。
6. （降级路径，可选）`stream_window.slint:1202` 的 `key-pressed` 增加同键判断并调用 `root.toggle-fullscreen()`，覆盖「钩子未生效」的场景。**注意**：Slint 在 Ctrl 按住时 `event.text` 是否为 `"f"`（也可能是 `0x06`）尚未验证，必须先做真机 spike。

### 2.5 边界与风险

- **远端收不到 Ctrl+Alt+F**：这是有意的行为变更，需在用户指南注明。
- 连按可能快速切换全屏：Windows 上 `fullscreen_transitioning` 恒为 `false`（仅 macOS 写入，`gui_application.cpp:4255-4263`），建议加 300ms 去抖或复用桌面墙的过渡状态机思路。
- 桌面墙放大视图（`gallery_view.slint`）是另一套全屏与输入路径，本期不覆盖，需在文档写明。
- 钩子只在本机持有控制权时存在，因此「未连接时按快捷键无反应」是预期行为。
- 若与其它软件的全屏快捷键冲突（例如某些 IDE 的 Ctrl+Alt+F），因钩子只在控制中生效，影响面可接受。

### 2.6 验收

- 控制中按 Ctrl+Alt+F：进入全屏；再按退出；远端桌面**不出现**该按键效果。
- 未取得控制权（仅查看）时按：按降级路径进入/退出全屏（若实现降级）。
- 快速连按 5 次：状态最终一致，不出现半全屏。
- 多会话：只切换当前受控窗口。

---

## 3. 需求 2：控制栏 5 秒无操作自动收回

### 3.1 现状

- 展开态由 `control-expanded` 表示（`stream_window.slint:514`，`private`），**全仓只有两处写入**：初值与 logo 点击切换（`:889-896`）。C++ 侧完全不参与。
- 已有 3 秒「胶囊隐藏」：`control-can-idle` 要求 `!control-visual-expanded`（`:517-519`），因此展开时该计时器恒不运行。
- 收起链路已完备：`changed control-expanded`（`:596-620`）会关菜单、播放 180ms 收起动画、结束时 `finish-control-collapse()`（`:646-657`）。

结论：**只需在展开时补一个 5 秒计时器，触发时写 `control-expanded = false`**，其余全部复用。

### 3.2 设计

```text
control-pointer-over-bar  = 展开 && 任意按钮/工具栏 has-hover
control-interaction-hold  = control-menu-open || modal-visible || fullscreen-transitioning
                          || control-drag-pending || control-dragging
                          || remote-pointer-active || !window-active || control-pointer-over-bar
control-auto-collapse-timer : 5s, running = control-expanded && armed && !hold
triggered → control-expanded = false
```

- `armed` 在展开分支置 true（`:599`），保证「展开 → 5 秒」重新计时，而不是复用旧计时。
- 任意交互（按钮点击、hover 进入、菜单打开、拖拽、滚动）→ 重置计时（`armed` 置 false 再置 true，与现有 `:526` 同一机制）。
- 菜单打开、拖拽中、全屏切换中、远端指针按下时**暂停**而不是重置，避免「用户正在操作却被收回」。

### 3.3 改动清单（全部在 `apps/desktop/src/gui/ui/stream_window.slint`）

1. 新增 `control-pointer-over-bar`（照抄 `:691-710` 的聚合写法）。
2. 新增 `control-interaction-hold` 与 `control-auto-collapse-armed`。
3. 新增 5 秒 `Timer`（放在现有 3 秒计时器旁，`:524-528`）。
4. `changed control-expanded` 展开分支（`:599`）置 `armed = true`。
5. `reset-control-auto-collapse()` 函数 + 绑定：工具栏底色 `TouchArea`（`:1306-1313`）加 `pointer-event` 监听 move；各按钮 `clicked` 首行调用；`changed control-menu-open` 重置。
6. 如需仅 Windows 生效：在 C++ 建窗处（`gui_application.cpp:4213` 附近，参照 `set_control_hand_cursor_supported`）注入一个 `in property <bool>` 开关；`.slint` 本身无平台分支。

### 3.4 边界（必须覆盖）

| 场景 | 期望 |
|------|------|
| 鼠标停在按钮上不动 | **不收回**（与 3 秒胶囊 `:519` 的 `has-hover` 逻辑一致），否则按钮在指针下消失、点击漏发到远端 |
| 菜单打开（显示/快捷键/画质/断开/统计） | 暂停 |
| 拖拽胶囊中 | 暂停（否则 `:646-657` 的位置补偿会错乱） |
| 全屏切换中 | 暂停 |
| 远端指针按下/拖拽 | 暂停 |
| 窗口失焦 | 保持暂停条件；注意 Windows 上 `window-active` 恒为 `true`（仅 X11/Harmony 赋值），该条件在 Windows 是空操作 |
| 统计面板常驻显示时 | 需产品决策：暂停（推荐）或允许收回 |

### 3.5 验收

- 点击 logo 展开 → 手离开 → 5 秒后收回，动画完整。
- 展开后每 2 秒点一次按钮 → 不收回；停止操作 5 秒后收回。
- 打开画质菜单 → 一直不收回；关闭菜单后 5 秒收回。
- 拖拽胶囊 → 松手后 5 秒收回，位置正确。
- 现有 `slint_ui_smoke_test.cpp` 的展开用例（`:861-870`，总耗时远小于 5 秒）不受影响。

---

## 4. 需求 3：桌面连接快捷方式

### 4.1 目标形态

`.lnk` 指向当前 `CrossDesk.exe`，参数 `--connect <9 位设备 ID>`，工作目录为 exe 所在目录，图标取 exe 内嵌图标（`resources/windows/crossdesk.rc:2`）。双击后：

- 应用未运行 → 启动并直接连接该设备；
- 应用已运行 → 把目标 ID 交给已有实例并连接（不重复启动）。

密码**不写入 `.lnk`**：仍由本地加密的近期连接记录提供（`thumbnail.cpp:151-166`），没有记录时按现有逻辑弹密码框（`connection_auth_state.h:27-35`）。

### 4.2 交互设计

现有「近期连接」卡片右上角已有一个 `…` 菜单（`main_window.slint:2155-2175`，三项：别名/分组/删除）。**已确认在此追加第四项「创建快捷方式」**，点击后弹出确认框（复用别名弹窗样式 `:2763-2793`），显示目标设备名与 ID，确认后创建。

**已确认**：仅支持 9 位设备 ID（不支持 `lan-` IP 直连记录）。理由：不改动「点击卡片即连接」的既有行为，破坏性最小。

### 4.3 快捷方式创建

新增 `apps/desktop/src/platform/windows/gui/shortcut.{h,cpp}`：

```text
CreateDeviceShortcut(target_id, display_name, error) ->
  SHGetKnownFolderPath(FOLDERID_Desktop)          // 支持 OneDrive 重定向
  CoCreateInstance(CLSID_ShellLink) → IShellLinkW
  SetPath(exe) / SetArguments(L"--connect <id>") / SetWorkingDirectory(exe_dir)
  SetIconLocation(exe, 0) / SetDescription("CrossDesk - <name>")
  IPersistFile::Save(<desktop>/CrossDesk - <name>.lnk)
```

细节：

- 文件名过滤 `\ / : * ? " < > |`，超长截断；重名时追加 `(2)`，或提示覆盖。
- 全部使用宽字符路径；`CoInitializeEx` 由调用线程处理（GUI 线程已有 COM 使用先例，`folder_dialog.cpp:68`、`autostart.cpp:71`）。
- 文件描述：`apps/desktop/resources/windows/crossdesk.rc:2` 定义了 `IDI_ICON1`，`.lnk` 留空 IconLocation 即使用 exe 图标。
- 失败回滚：删除半成品文件；错误文案走本地化。
- 便携版：`exe` 路径取当前进程路径（`path_backend.cpp:29-42` 的 `GetExecutableDirectory()`），移动目录后快捷方式失效（见风险）。

### 4.4 冷启动连接（应用未运行）

1. `app/main.cpp` 解析 `--connect <id>`（放在服务命令、daemon 参数之后，普通启动之前），校验 9 位数字后构造 `LaunchTarget`。
2. `Render::Run(bool login_launch)` → 新增参数 `Run(bool, LaunchTarget)`（`gui/render.h`、`gui_application.h:37`）。
3. `GuiApplication` 保存 `pending_connect_id_`，在 **UI 就绪且 `ReloadRecentConnections()`（`gui_runtime.cpp:435`）完成之后**调用 `ConnectFromUi(id)`，确保能复用记住的密码而不是误弹密码框。
4. Windows daemon 重启会完整转发原始参数（`platform/windows/runtime_daemon.cpp:175-180`、`271-277`），不会丢 `--connect`。

### 4.5 热启动连接（应用已运行）

现状：第二实例拿不到锁 → `ExitForExistingInstance`（`main.cpp:266-283`）→ `RequestInstanceActivation` 只发一个**无载荷**消息（`instance_activation.cpp:149`），接收端只置标志（`:118-124`）。

推荐方案（消息只作信号，载荷走文件）：

```text
新实例：
  写 %LOCALAPPDATA%\CrossDesk\cache\connect-request.json
    { "id": "<9位ID>", "created_ms": <epoch>, "pid": <pid> }
    （写临时文件 + 原子 rename）
  → RequestInstanceActivation()（沿用现有 UIPI 放行）
已有实例：
  Tick 轮询 TakeRequest() 为 true
  → 读取并删除 connect-request.json
  → 校验：时间窗 ≤ 30s、ID 合法、文件属当前用户、只消费一次
  → ConnectFromUi(id)
```

备选：`WM_COPYDATA` + `ChangeWindowMessageFilterEx`。可行，但跨完整性级别行为需要实测，且与「消息无载荷」的现有安全注释相冲突（`instance_activation.cpp:99-104`），不如文件方案可控。

与 POSIX 的关系：POSIX 已支持 4096 字节 token（`posix_instance_activation.cpp:23`、`178-200`），若后续要统一，可把 Windows 也升级为「token + rendezvous」双写；本期不强制。

### 4.6 安全

| 项 | 处理 |
|----|------|
| 密码泄露 | `.lnk` 只写 ID；密码仍由 AES 加密记录提供 |
| 任意 ID 注入 | 只接受 9 位数字；可选：仅允许「近期连接记录中存在」的 ID（白名单） |
| 跨用户 | 桌面目录按当前用户解析；提权实例会建到提权用户桌面（需实测并记录） |
| UIPI | 沿用现有放行；载荷不放消息里，避免依赖未文档化的跨完整性行为 |
| 陈旧请求 | 时间窗 + 消费即删，避免下次启动误连 |

### 4.7 失败与边界

| 场景 | 期望 |
|------|------|
| 目标设备离线 | 复用现有「在线探测失败」提示 |
| 无记住密码 | 弹密码框（现有流程） |
| 切换过自建服务器 | 记录按服务器分桶（`settings_manager.cpp:667-670`），可能无凭据 → 提示或弹密码 |
| 便携版移动目录 | `.lnk` 指向旧路径，双击无反应；建议：首次启动时检测「exe 路径与最近一次不同」并提示重建（可选增强） |
| 创建时无桌面权限 | 明确错误提示，不静默失败 |
| 同一设备重复创建 | 覆盖确认或 `(2)` 后缀 |
| 删除设备后 | `.lnk` 保留但连接失败并提示（与手动输入无效 ID 一致） |

### 4.8 改动清单（按依赖顺序）

1. `localization/catalog.json` + 重新生成（「创建快捷方式」「已创建到桌面」「创建失败」等）。
2. `platform/path_backend.h/.cpp` — 新增 `GetDesktopPath()`（Windows 实现 `FOLDERID_Desktop`，其它平台返回空）。
3. 新模块 `platform/windows/gui/shortcut.{h,cpp}` — `CreateDeviceShortcut(...)`。
4. `gui/ui/main_window.slint` — `…` 菜单加一项 + 确认弹窗；新增 `callback recent-create-shortcut(string)`。
5. `gui/application/gui_application.cpp` — 绑定回调（调用 shortcut 模块 + toast/提示）。
6. `app/main.cpp` + `gui/render.*` + `gui_application.*` — `--connect` 解析与 `pending_connect_id_`。
7. `platform/instance_activation.{h,cpp}` — 载荷通道（rendezvous 文件 + `TakeRequest(std::string*)` 返回目标）。
8. `docs/gui-architecture.md` — 补「启动参数与二次激活」一节。

### 4.9 验收

- 未运行应用时双击快捷方式 → 启动 → 自动连接目标设备。
- 应用已运行（主窗口最小化/托盘）时双击 → 唤醒窗口 → 自动连接，不产生第二个进程。
- 无记住密码 → 弹密码框；连接成功。
- 删除 `.lnk` 不影响应用；重复创建有明确行为。
- 两个快捷方式连续双击（不同设备）→ 两个会话各自建立。

---

## 5. 需求 4：常驻简化网络状态

### 5.1 数据映射（全部已存在）

| 需求字段 | 现有来源 | 单位/格式 | 刷新 |
|----------|----------|-----------|------|
| 总计网络流量 | `net.total_inbound_stats.bitrate` / `total_outbound_stats.bitrate` → `FormatBitrate` | bps/kbps/Mbps，入/出 | ~1 Hz（MiniRTC 统计周期 1000ms） |
| 丢包率 | `video_inbound_stats.loss_rate`（`FormatLossRate`）——**已定：取视频流丢包**；「总计」行是三路分数相加，可能 >100%，不使用 | 0–100%，<1% 显示 0% | 1 Hz |
| 视频延时 | `props->video_latency_->Get(now)->average_ms` | 整数 ms，无样本显示「—」 | 采样连续，显示 1 秒刷新 |
| 连接模式 | `props->traversal_mode_`（P2P/Relay） | 直连/中继/— | 事件驱动 |
| 分辨率 | `props->video_width_/video_height_` → `FormatResolution` | `W × H` | 每解码帧 |
| 解码帧率 | `props->received_video_stats_.Get().fps` | 整数 FPS | ~1 秒重算 |

**两个必须先修的既有门控**：

- `set_stats_decode_fps` 目前只在 `net_traffic_stats_button_pressed_` 为真时赋值（`gui_application.cpp:4486-4490`），常驻浮层需要独立计算，否则首个值要等 1 秒。
- 视频延时的采样与刷新同样绑定面板可见（`:4492-4511`），常驻开启时必须一并放开。

### 5.2 两种落点

| | A. 窗口内覆盖层（已采纳） | B. 独立置顶窗口（暂不实现） |
|---|---|---|
| 位置 | 串流窗口视频区右上角 | 显示器工作区右上角 |
| 透明度 | 与远程画面 alpha 混合（F-2 已证明） | 需 Slint 窗口真透明 + DWM 合成，**本仓库无先例，需验证** |
| 点击穿透 | 不放 `TouchArea` 即不参与命中测试 | 需 `WS_EX_TRANSPARENT`（GUI 进程内无先例） |
| 生命周期 | 随会话窗口，自然 | 需处理会话结束/移动/多显示器 |
| 工作量 | 小 | 中（窗口骨架可复用通知窗，`gui_application.cpp:5001-5006`、`5183-5190`） |

**已确认采用 A（视频区右上角）**。串流窗口通常最大化/全屏，视觉上即「屏幕右上角」；B 方案保留为后续可选增强。

### 5.3 设计（A）

- 在 `stream_window.slint` 的 `video` 容器内新增一个 `Rectangle`：`x: parent.width - self.width - 8px; y: parent.height - self.height - 8px`，灰底 60% 不透明度（`#3b404899`）、白色小字，共 7 行纵向排列，行高 14px，固定宽 132px。
- 行内容：总计 / 上行 / 下行 / 丢包率 / 视频延时 / 连接模式 + 分辨率 / 解码帧率；左列标签、右列数值。
- **不要**使用 `NetworkStatsRow` 结构体（会波及 `slint_stream_render_test.cpp`、`slint_ui_smoke_test.cpp`）；用独立 `MiniStatsRow` 与 `stats-mini-*` 属性。
- 完整面板内新增「常驻」开关：复用 `common.slint:449` 的 `MiniToggleSwitch`（29×16）或 `:569` 的 `ToggleSwitch`；相应调整 `stats-content-height`（`stream_window.slint:551-555`）。
- C++ 侧：`RemoteSession` 增加 `stats_pinned_`（参照 `remote_session.h:154` 的同类按钮状态），`BindStreamCallbacks` 增加 `on_toggle_stats_pin`（参照 `:2736-2738`），`SyncStreamWindow` 内以 **500ms 节流**写 mini 属性（数据本身 1 Hz，避免 16ms 全量重绘）。

### 5.4 开关与持久化

- 全局开关（不是每会话各记一份）：`ConfigCenter` 增加 `SetStatsPinned(bool)` / `IsStatsPinned()`，键写入 `config.ini [Settings]`（模式参照 `SetPauseVideoWhenMinimized`，`config_center.cpp:756-766`）。
- 行为：开关打开后，即使完整面板关闭，浮层也持续显示；会话结束随窗口消失；新会话继承该设置。

### 5.5 边界

| 场景 | 期望 |
|------|------|
| 全屏 | 浮层仍显示（跟随窗口内坐标） |
| 多会话 | 每个窗口各自显示自己的数据（天然正确） |
| 150% DPI | 使用逻辑像素，需真机核对字号可读性 |
| 浮层遮挡远程内容 | 只占右上角约 120×48 逻辑像素，不参与命中测试 |
| 数据缺失 | 显示「—」，不显示 0 误导 |
| 面板关闭时 | 延时/解码帧率仍需采样（见 5.1） |
| 性能 | 500ms 写属性，成本可忽略 |

### 5.6 改动清单

1. `localization/catalog.json` + 生成（「常驻」「取消常驻」等；现有「丢包率/视频延时/连接模式/分辨率/解码帧率」文案可直接复用）。
2. `stream_window.slint` — mini 浮层 + `stats-pinned` 属性 + `toggle-stats-pin` 回调 + 面板内开关 + 高度调整。
3. `gui/application/gui_application.cpp` — 回调绑定、`SyncStreamWindow` 中 mini 文本组装与节流、解除延时/解码帧率的门控。
4. `gui/runtime/remote_session.h` — `stats_pinned_` 状态。
5. `config_center.{h,cpp}` — 持久化键。
6. （可选，若选 B）新 `network_overlay.slint` + 窗口生命周期 + `WS_EX_TRANSPARENT`。

### 5.7 验收

- 打开完整面板 → 打开「常驻」→ 关闭面板 → 浮层仍显示 6 项数据，1 秒内刷新。
- 断开连接/关闭窗口 → 浮层消失。
- 重启应用 → 开关状态保留，下次连接自动显示。
- 全屏、DPI 150%、双显示器拖动窗口 → 位置与字号正确。
- 浮层区域点击 → 事件照常发往远端（不拦截）。

---

## 6. 横向工程事项

| 项 | 做法 |
|----|------|
| 本地化 | 只改 `localization/catalog.json`，执行 `python3 localization/generate.py`；12 语言齐全，CI 会校验生成文件是否同步 |
| 配置 | 新开关统一走 `ConfigCenter`（`[Settings]`），保持 `Set*/Is*` 命名 |
| 单测 | 新增 `windows_shortcut_test.cpp`（临时目录建 `.lnk` 再用 `IShellLink` 读回）、扩展 `windows_keyboard_capturer_test.cpp`（Ctrl+Alt+F 吞键与请求置位）、Slint 渲染/冒烟测试覆盖浮层与开关 |
| 文档 | `docs/USER_GUIDE.md` 补快捷键、自动收回、快捷方式、常驻浮层；`docs/gui-architecture.md` 补启动参数与二次激活；`README_*.md` 是否需要更新由产品决定 |
| 构建 | Windows 需 VS2022 + Windows SDK + Xmake；CI 的 `build.yml` 只做编译，功能验证必须真机 |
| 版本/发布 | 四项均为用户可见功能，建议合并为一个次版本；安装包无需改动（`.lnk` 由应用运行时创建） |

---

## 7. 实施顺序与里程碑

| 里程碑 | 内容 | 产出 | 预估 |
|--------|------|------|------|
| M0 | Windows 真机 spike：① 钩子内吞键 + 状态回传 ② 窗口内半透明浮层的可读性 ③ `IShellLink` 创建与读回 ④ 激活消息 + rendezvous 文件 | 技术验证记录（确认四路方案可落地，标出实测偏差） | 0.5–1 天 |
| M1 | 需求 2（控制栏自动收回） | 纯 `.slint` 改动 + 手工用例 | 0.5–1 天 |
| M2 | 需求 1（Ctrl+Alt+F） | 钩子 + 状态 + Tick + 单测 | 1–1.5 天 |
| M3 | 需求 4（常驻浮层） | UI + 绑定 + 持久化 + 门控重构 | 1.5–2.5 天 |
| M4 | 需求 3-A（创建快捷方式 + 冷启动 `--connect`） | 可用的最小闭环 | 2 天 |
| M5 | 需求 3-B（运行中转发） | rendezvous + activation 载荷 | 1.5–2 天 |
| M6 | 回归、文档、本地化、发布 | 验收清单全绿 | 1–2 天 |

依赖：M1/M2/M3 互不依赖，可并行；M4 依赖 M0 的 `.lnk` 验证；M5 依赖 M4。

---

## 8. 风险登记

| 风险 | 概率 | 影响 | 缓解 |
|------|------|------|------|
| 钩子内拦截影响正常输入（吞键不配对） | 中 | 远端键位卡住 | down/up 成对标记 + 复用 `ForceReleasePressedKeys` |
| Slint 在 Ctrl 按下时 `event.text` 不是 `"f"` | 高 | 降级路径失效 | 以钩子方案为主，降级路径仅作补充；M0 实测 |
| 透明浮层在特定 GPU/驱动上混合异常 | 低 | 视觉异常 | 用纯 Slint 窗口内浮层，不依赖窗口级透明 |
| 激活载荷被 UIPI 拦截 | 中 | 热启动失败 | 消息只作信号 + 文件载荷；M0 实测提权/非提权组合 |
| 记录按服务器分桶导致无凭据 | 中 | 弹密码框 | 属既有行为，文案说明即可 |
| 便携版移动导致 `.lnk` 失效 | 中 | 用户困惑 | 文档说明 + 可选「重建提示」 |
| 5 秒收回误伤正在操作的用户 | 中 | 体验问题 | hover/菜单/拖拽/全屏全部暂停计时 |
| 浮层遮挡远程内容或截获点击 | 低 | 误操作 | 不放 `TouchArea`；位置可后续做成可拖动 |

---

## 9. 决策记录与默认取值

### 9.1 已确认（本次）

| # | 决策 | 影响 |
|---|------|------|
| D-1 | 需求 1 仅在「串流窗口在前台且已取得控制权」时生效 | 可用低级键盘钩子实现，无需全局热键/独立消息线程 |
| D-2 | Ctrl+Alt+F 由本机吞掉，不再发往远端 | 需在用户指南注明行为变更 |
| D-3 | 需求 4 浮层位于**视频区右上角**（方案 A，窗口内覆盖层） | 无需新窗口，也无需验证窗口级透明与点击穿透 |
| D-4 | 「总计网络流量」显示**当前总速率（上行/下行）** | 不需要 MiniRTC 新增累计字节字段 |
| D-5 | 需求 3 入口放在近期连接卡片的「…」菜单 | 不改「点击卡片即连接」的既有行为 |
| D-6 | 需求 3 仅支持 9 位设备 ID，不支持 IP 直连记录 | 不处理 `lan-` 会话的临时 ID |

### 9.2 未回答项的默认取值（可随时推翻）

| # | 项 | 默认 |
|---|----|------|
| A-1 | 需求 3 是否携带自建服务器地址 | 不带；找不到凭据时弹密码框 |
| A-2 | 需求 3 是否同步 macOS/Linux | 本期只做 Windows |
| A-3 | 需求 2 的 5 秒是否可配置 | 硬编码 5 秒；`.slint` 无平台分支，三平台行为一致 |
| A-4 | 需求 4「常驻」作用域 | 全局设置（`config.ini`），所有会话继承 |
| A-5 | 需求 4 丢包率口径 | 视频流丢包（`video_inbound_stats.loss_rate`） |
| A-6 | 需求 4 浮层是否可拖动 | 不可拖动，固定右上角，不参与命中测试 |

### 9.3 仍需确认

- 需求 3 创建快捷方式失败时的提示形式（toast / 对话框 / 仅日志）——默认 toast。
- 需求 1 是否需要 macOS/Linux 同步实现（各平台钩子实现不同）——默认只做 Windows。

---

## 实施状态（2026-12-02）

| 里程碑 | 提交 | 状态 |
|--------|------|------|
| ② 控制栏 5 秒自动收回 | `9902f8d7` | 已实现 |
| ① Ctrl+Alt+F 全屏 | 上游 `69fae2cf` 取代本地 `8bda1711`/`9a702fb4` | 合并上游后采用其实现（UI 线程消息过滤 + AltGr 时间戳判定，同时覆盖 macOS），删除本地钩子方案 |
| ④ 常驻简化网络状态 | `f851e931`、`0cbcf827`、`af9e4377`、`6d821968` | 已实现（浮层为右下角纵向 7 行、灰底白字 60%、宽度按内容自适应） |
| ③ 桌面连接快捷方式 | `d281aa36`、`fc23ec5a`、`e9a1f407`、`7ec88780`、`f6b852b7` | 已实现 |
| 文档与本地化 | 同上 | 已更新（`USER_GUIDE.md`、`gui-architecture.md`、12 语言） |

编译门禁（GitHub Actions `build.yml`，提交 `f6b852b7`）：

- **Windows x64 ✅ 通过**，产出 `crossdesk-win-x64-v1.7.8-20261202`（安装包）与 `crossdesk-win-x64-portable-v1.7.8-20261202`（便携版）。
- **Linux amd64 / arm64 ✅ 通过**。
- macOS：arm64 任务随工作流取消，x64 在 xmake 探测阶段因 runner 缺少 asio 失败（`ld: library 'asio' not found`），与本改动无关。
- 新增的 Windows 专属单元均编译通过：`gui/shortcut.cpp`、`gui/pending_connect.cpp`、`input/keyboard/keyboard_capturer.cpp`、`app/main.cpp`。

尚未完成（需在 Windows 真机上人工验收）：见附录 B 的 20 条手测；自动化测试未覆盖版本在此环境无法执行。

## 附录 C：Windows 更新改为 GitHub 版本清单

### 方案

Windows 客户端不再访问 `version.crossdesk.cn`，改为读取仓库默认分支（`mcp`）根目录的 `version.json`：

1. 构建成功后，工作流 `publish-version-manifest` 用 `prepare-version` 的版本号重写 `version.json` 并提交到 `mcp`（提交信息带 `[skip ci]`，避免再次触发工作流）；
2. 客户端先请求 `https://api.github.com/repos/zyhwjl2022/crossdesk/contents/version.json`（`Accept: application/vnd.github.raw`），失败再退到 `https://raw.githubusercontent.com/zyhwjl2022/crossdesk/HEAD/version.json`；
3. 解析沿用 `ParseVersionInfo`（`version` / `patch` / `releaseName` / `releaseNotes` / `releaseDate`），`downloadUrl` 指向本次 Actions 运行页；
4. 比较与提示逻辑不变（`IsNewerVersionWithMetadata` + patch），macOS/Linux/HarmonyOS 仍走原 `version.crossdesk.cn` 通道。

### 维护方式

- 日常发布：无需手工改 `version.json`，合并到 `mcp` 的构建会自动更新它。
- 手工置顶版本：直接编辑 `mcp` 的 `version.json`（例如把 `patch` 调大以强制提示升级）。
- 注意：`version.json` 是**唯一**的 Windows 版本来源，改错会让所有 Windows 客户端提示升级或不提示。

### 待确认

- `api.github.com` 有匿名速率限制（每 IP 每小时 60 次）。客户端每 6 小时检查一次，正常使用不会触及；若同一出口 IP 上大量客户端同时检查，可能返回 403，此时客户端按"检查失败"退避重试（5/30/60 分钟）。

## 附录 B：Windows 真机验收清单（手测）

构建：`xmake f -c -p windows -a x64 -m release --CROSSDESK_VERSION=<版本> --USE_CUDA=false -y && xmake b -vy crossdesk`

**② 控制栏自动收回**

1. 进入远程会话，点击悬浮按钮展开控制栏，鼠标移到画面上 → 5 秒后收回为胶囊。
2. 展开后鼠标停在按钮上 8 秒 → 不收回；移开后 5 秒收回。
3. 打开「画面设置」菜单 10 秒 → 不收回；关闭菜单后 5 秒收回。
4. 拖动控制栏到另一侧，松手 → 5 秒后收回，位置保持。
5. 切换全屏的动画期间 → 不收回。

**① Ctrl+Alt+F**

6. 控制中按 `Ctrl+Alt+F` → 全屏；再按退出；远端桌面无对应按键效果（远端记事本不应出现控制字符）。
7. 德语/法语等使用 AltGr 的布局下输入 AltGr 组合字符 → 不触发全屏。
8. 未取得控制权（仅查看）时按 → 不触发（设计如此）。
9. 快速连按 5 次 → 状态最终一致。

**④ 常驻浮层**

10. 打开网络状态面板 → 底部「常驻显示」打开 → 视频区右上角出现三行读数。
11. 关闭面板 → 浮层仍在，数值与完整面板一致且 1 秒内刷新。
12. 在浮层上点击鼠标 → 事件照常发往远端（在远端桌面点开图标验证）。
13. 断开重连、重启应用 → 开关保持开启并自动显示。
14. 150% DPI、全屏、双屏拖动窗口 → 位置与字号正常。

**③ 桌面快捷方式**

15. 近期连接卡片「…」→「创建快捷方式」→ 确认 → 桌面出现 `CrossDesk - <名称>.lnk`。
16. 退出应用后双击 `.lnk` → 启动并直接连接该设备；没有记住密码时弹密码框。
17. 应用已在运行（最小化/托盘）时双击 → 唤醒窗口并连接，任务管理器确认没有第二个进程。
18. 连续双击两台不同设备的 `.lnk` → 两个会话分别建立。
19. 删除设备后双击其 `.lnk` → 连接失败并提示，不崩溃。
20. IP 直连（`lan`）记录的菜单项为禁用状态。

## 附录 A：关键文件索引

| 文件 | 作用 |
|------|------|
| `apps/desktop/src/gui/ui/stream_window.slint` | 串流窗口、控制栏、统计面板（需求 1/2/4 主战场） |
| `apps/desktop/src/gui/application/gui_application.cpp` | UI 回调绑定、Tick、窗口同步、全屏与统计 |
| `apps/desktop/src/gui/application/application_state.h` | 交互状态（跨模块请求标志） |
| `apps/desktop/src/platform/windows/input/keyboard/keyboard_capturer.cpp` | Windows 低级键盘钩子（需求 1 关键） |
| `apps/desktop/src/gui/features/devices/session_device_manager.cpp` | 捕获队列排空、设备生命周期 |
| `apps/desktop/src/gui/runtime/net_traffic_stats_cache.h` | 网络统计缓存（需求 4 数据源） |
| `apps/desktop/src/gui/runtime/remote_session.h` | 单会话状态（按钮/统计/全屏） |
| `apps/desktop/src/app/main.cpp` | 启动参数、单实例（需求 3 入口） |
| `apps/desktop/src/platform/windows/gui/instance_activation.cpp` | 二次激活（需求 3 热启动） |
| `apps/desktop/src/platform/windows/path_backend.cpp` | 桌面/缓存/可执行文件路径（需求 3） |
| `apps/desktop/src/gui/ui/main_window.slint` | 近期连接卡片与菜单（需求 3 UI） |
| `apps/desktop/src/config_center/config_center.h` | 配置持久化（需求 4 开关） |
| `localization/catalog.json` | 全部文案来源（四项都要动） |
| `apps/desktop/tests/` | 单测与 Slint 渲染测试 |
