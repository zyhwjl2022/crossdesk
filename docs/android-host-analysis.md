# Android 作为 CrossDesk 被控端：可行性与方案分析

> 状态：分析稿，未提交。基线：本仓库 `feat/all-enhancements`（上游 `mcp` 分支合并状态）。

## 1. 结论

**可行，但不是"改个编译开关"。** CrossDesk 的传输、编码、信令和协议层已经具备被控端所需的大部分能力，缺的是 Android 平台层：**屏幕采集、输入注入、host 会话编排、开机常驻**。

以当前代码估算，一个人做：

| 阶段 | 内容 | 人日 |
| --- | --- | --- |
| Phase 0 | host 协议打通（注册流、host_info、送测试帧） | 3–5 |
| Phase 1 | 采集 + 输入注入（前台 App，手动启动） | 7–10 |
| Phase 2 | root 守护进程 + 开机自启 + 看护 | 5–8 |
| Phase 3 | 音频、剪贴板、文件、旋转/分辨率、可信设备 | 15–25 |

MVP（能出画面、能操作、开机自启）约 **3–4 周**；功能接近桌面被控端约 **2–3 个月**。

如果目标只是"比 FRPC+ADB 更流畅地远控这台手机"，**先不要写代码**：把 frpc 换成 Tailscale/WireGuard 后继续用 scrcpy，通常已经足够，见 §3.3。

## 2. 现状盘点

### 2.1 已经具备的

| 能力 | 位置 | 说明 |
| --- | --- | --- |
| RTC 传输 | `deps/submodules/minirtc` | ICE/STUN/TURN、SRTP、FEC、拥塞控制、关键帧请求；Android 已完整编译 |
| Android 硬编 | `deps/submodules/minirtc/src/media/video/encode/mediacodec/android_video_encoder.*` | MediaCodec H.264/AV1，失败回退 OpenH264/SVT-AV1 |
| Android 硬解 | `.../media/mediacodec/android_media_codec.cpp` | 控制端在用 |
| 控制协议 | `libs/wire` | `RemoteAction` JSON、鼠标/键盘/触控/剪贴板/文件/隐私/分辨率 |
| 流命名 | `libs/wire/include/stream_names.h` | mouse/keyboard/control_data/file/clipboard 等 |
| 设备身份与登录 | `apps/android/native/rtc_bridge.cpp:409-412` | App 已经用 MiniRTC 登录一个 identity peer，本机已有设备 ID 和密码 |
| 可信设备 | `libs/controller/src/mobile_device_trust.cpp` | Ed25519 挑战响应，控制端侧已实现 |
| host 角色 | `deps/submodules/minirtc/src/pc/peer_connection.cpp:1378` | `user_join_transmission` 在库内部完成 offer，平台层不用写信令 |

关键判断：**Android App 现在已经是信令服务器上的一个"设备"**（`rtc_bridge.cpp` 创建 identity peer 并 `MiniRtcInit`），只是没有注册视频流、没有处理 join、也没有采集和注入。这比从零做一个被控端省掉一大块。

### 2.2 缺什么

1. **屏幕采集**：仓库里没有任何 MediaProjection / VirtualDisplay / SurfaceControl 代码（`apps/android` 全文检索无命中）。
2. **输入注入**：没有 `InputManager.injectInputEvent`、uinput、无障碍实现。
3. **host 会话逻辑**：桌面端这些逻辑在 `apps/desktop/src/gui/runtime` 与 `gui/features`，共约 1.5 万行，且依赖 SDL/Slint（`peer_data_callbacks.cpp` 直接 `#include <SDL3/SDL_timer.h>`），**不能原样编译进 Android**。需要重写一个精简 host 核心。
4. **编码器输入路径**：`android_media_codec.cpp:430` 显示只有解码器支持 Surface 输出；编码器只收 **NV12 ByteBuffer**（`:568`）。所以做不到 scrcpy 那种"虚拟显示直接接编码器 Surface"的零拷贝，必须 `RGBA → NV12` 读回 CPU。
5. **常驻/自启**：`AndroidManifest.xml` 目前只有一个 `specialUse` 前台服务，没有开机接收器、没有 mediaProjection 类型、没有 Magisk 集成。

### 2.3 编码格式限制

- `android_codec_support.cpp:64`：`if (!mime || (encoder && type == VideoCodecType::H265)) return result;` —— **Android 端不枚举 H.265 硬编**，`video_encoder_factory.cpp` 对 H.265 直接返回 `nullptr`。
- 因此 Android 被控端初期只能 **H.264 硬编**（或 AV1 硬编，但手机支持 AV1 编码的极少）。H.264 对桌面/手机控制端都能解，够用。
- 如果要 H.265，需要改 minirtc（删除该限制并补 profile/level），属于子模块改动，见 §6。

## 3. 为什么 FRPC + ADB 不流畅

### 3.1 协议层原因

1. **ADB 不是媒体协议**：每条消息 24 字节头（`command/arg0/arg1/data_length/data_check/magic`），命令集 `A_OPEN/A_WRTE/A_CLSE/...`，最初为 USB bulk 设计。屏幕数据走 `screencap`（每次 fork 进程、抓整帧、PNG 编码）或 `screenrecord`，没有帧间预测、没有码率控制、没有硬件编码协商。
2. **TCP-over-TCP**：frp 是 TCP 隧道，ADB 自己也跑在 TCP 上。外层重传掩盖内层丢包，尾延迟被放大，移动网络下尤其明显。
3. **没有自适应**：ADB 通道没有"降码率/降帧率/请求关键帧"的语义，网络一变差只能整体卡住。
4. **多一跳 adb server**：设备 `adbd` ↔ 主机 `adb server` ↔ 客户端，多一层排队与上下文切换。
5. **安全**：把 ADB 端口映射到公网本身就是高风险操作，ADB 通道不加密。

### 3.2 scrcpy 的例外

如果你现在用的是 **scrcpy over ADB**，它其实已经是 MediaCodec 硬编 + 35–70ms 延迟的成熟管线，并不慢；瓶颈主要在 frp 链路和 ADB 本身。换成 CrossDesk 原生被控的收益是：

- UDP/P2P + ICE，不走 TCP 隧道；
- SRTP 加密、密码与可信设备鉴权；
- 自适应码率、FEC、关键帧请求；
- 音频、剪贴板、文件传输、多控制端；
- 不再暴露 ADB。

**但要清楚：收益来自"传输与集成"，不是"隧道 vs 直连"这句话本身。**

### 3.3 零代码过渡方案

| 方案 | 做法 | 适用 |
| --- | --- | --- |
| Tailscale + scrcpy | 手机装 Tailscale，`adb connect <tailscale-ip>:5555`，本机 scrcpy | 只求流畅、能接受 Tailscale |
| scrcpy raw stream | `app_process ... raw_stream=true` 输出裸 H.264，自建接收端 | 想接自己管线 |
| RustDesk Android 被控 | 自建 hbbs/hbbr，手机端开启被控 | 现成产品，但每次启动要人工授权 |

RustDesk 的 Android 被控是"纯官方 API"路线：MediaProjection + 无障碍注入，没有 root 后门；官方文档明确"每次启动都要重新授权屏幕捕获和输入控制"，所以**它同样做不到开机无人值守**。这正是 root 方案的价值所在。

## 4. Android 平台的硬约束

### 4.1 MediaProjection 路线（App 内）

- Android 14 起：**一个 token 只能建一次 VirtualDisplay**，且 5 分钟过期；重复使用抛 `SecurityException`。
- 必须先以 `mediaProjection` 类型进入前台服务，再 `getMediaProjection()`，否则抛异常。
- Android 15：**`BOOT_COMPLETED` 不允许启动 `mediaProjection` 类型前台服务**，直接 `ForegroundServiceStartNotAllowedException`。
- Android 15 QPR1：投屏期间状态栏有 chip，**锁屏自动停止投屏**。

结论：**纯 App + MediaProjection 无法做到"开机无人值守"**，最多做到"开机拉起服务，等人点一次同意"。能接受"每次重启点一下"的话，这条路线改动最小。

### 4.2 root/shell 路线（推荐）

绕开 MediaProjection，用 shell(2000)/root(0) 跑 `app_process`，调用隐藏 API：

- `DisplayManager.createVirtualDisplay(name, w, h, mirrorDisplayId, surface)`，需要 `CAPTURE_VIDEO_OUTPUT`（signature 权限，shell 和 root 都持有）。
- AOSP 明确支持 root：`validatePackageName()` 对 `ROOT_UID` 直接返回 true；`PermissionCache` 对 uid 0 直接放行。
- scrcpy 就是这么做的：`app_process` + `scrcpy-server.jar`，而且它启动时会**自己 `setuid(2000)`**；A15 上主路径仍是 `DisplayManager`（`SurfaceControl.createDisplay` 在 A15 已删除，只影响兜底）。
- 采集：虚拟显示 → MediaCodec `createInputSurface()` 硬编，零拷贝。
- 输入：`InputManager.injectInputEvent()`（`INJECT_EVENTS`，shell/root 可用）；兼容性要求高时用 `/dev/uhid` 造虚拟键鼠。
- 启动：Magisk `service.d` 脚本，等 `sys.boot_completed=1` 后拉起守护进程；这正是你现在 frpc 的常驻方式，可以复用 `watch.sh` 看护模式。

### 4.3 编码路径的现实选择

| 路径 | 做法 | 优点 | 代价 |
| --- | --- | --- | --- |
| A. CPU NV12 | 虚拟显示 → ImageReader(RGBA) → libyuv NV12 → `MiniRtcSendVideoFrame` | 不改 minirtc，今天就能跑 | 每帧一次读回 + 转换；720p30 可行，1080p60 吃力 |
| B. GPU 零拷贝 | 虚拟显示 → MediaCodec input Surface → 编码帧直送 | 低延迟、低功耗 | minirtc 目前没有"发送已编码帧"API；要改子模块或换传输 |

建议：**MVP 用 A，把 720p/30 作为默认**；确认体验后再评估 B。

## 5. 候选架构

### 方案 A：现有 App 内加 host 服务

- 采集：MediaProjection + ImageReader。
- 注入：root 辅助进程（`su` 启动的 app_process）或无障碍。
- 常驻：`specialUse` 前台服务 + 开机接收器；投屏需人工同意。
- 优点：复用现有 APK、JNI、UI、Keystore 身份；改动集中。
- 缺点：**不满足"开机无人值守"**；锁屏可能停投屏；Android 15 限制多。

### 方案 B：root 守护进程（推荐）

```
Magisk service.d
  └─ app_process (dex) + libcrossdesk_host.so
       ├─ DisplayManager.createVirtualDisplay  → 采集（无同意弹窗）
       ├─ MediaCodec / ImageReader → NV12       → MiniRTC 编码发送
       ├─ InputManager.injectInputEvent         ← RemoteAction（鼠标/键盘/触控）
       └─ MiniRTC identity peer（ID + 密码）    → 信令 / ICE / SRTP
App（可选）
  └─ 通过本地 socket 查看状态、改密码、开关
```

- 采集与注入都在 root 进程，**不需要 MediaProjection，不需要前台服务**，开机即可用。
- 现有 App 可以继续做控制端；host 模式做成独立守护进程，互不干扰。
- 需要新增：一个 Java `app_process` 入口（dex/jar）、host 核心 C++、Magisk 脚本。
- 风险：SELinux 域（Magisk 启动的进程未必在 `shell` 域，binder 调 SurfaceFlinger/InputManager 可能被拒）；需要真机验证，必要时加 sepolicy。

### 方案 C：继续 FRPC + ADB/scrcpy

- 零开发，立刻可用；建议先做基线测量（延迟、帧率、流量），再决定是否投入自研。

### 方案对比

| 维度 | A. App+MediaProjection | B. root 守护进程 | C. FRPC+ADB |
| --- | --- | --- | --- |
| 开机无人值守 | 否（需点同意） | **是** | 是（但依赖 adb 授权） |
| 锁屏/息屏 | 受限 | 可控（`cmd display power-off`） | 可控 |
| 采集性能 | 中（CPU 转换） | 高（可零拷贝） | scrcpy 同源 |
| 输入能力 | 无障碍受限 / root 辅助 | **完整** | scrcpy 完整 |
| 开发量 | 小 | 中 | 零 |
| 安全 | 好 | 好（root 面扩大） | 差（公网 ADB） |

## 6. 推荐路线

1. **先量基线**（半天）：现有 frpc+scrcpy 的端到端延迟、帧率、流量；决定是否值得自研。
2. **Phase 0 协议打通**（3–5 天）：在 Android 侧加 host 模式骨架——注册 `Display0` 视频流、注册 mouse/keyboard/control_data、连接后发 `host_information`、发送静态 NV12 测试帧；用桌面 CrossDesk 控制端验证能看到画面、键鼠消息能到达。
3. **Phase 1 采集与注入**（7–10 天）：先用 MediaProjection 快速验证真实画面；同时做 root 采集原型（`app_process` + 虚拟显示），对比 CPU 占用与延迟。输入先做 `injectInputEvent` 的鼠标/键盘/触控映射。
4. **Phase 2 常驻**（5–8 天）：Magisk `service.d` + 看护脚本；开机自启；断线重连；锁屏/息屏策略；日志与崩溃重启。
5. **Phase 3 功能**（15–25 天）：旋转/分辨率变化、关键帧、码率/帧率协商、剪贴板、文件、音频（root 走 `REMOTE_SUBMIX`）、可信设备。
6. **Phase 4 性能**（可选）：给 minirtc 增加 Surface 输入编码或"发送已编码帧"API；开 H.265；自适应调优。

## 7. 风险与验证清单

| 风险 | 说明 | 验证方式 |
| --- | --- | --- |
| minirtc 是子模块 | 改它要维护自己的 fork，和"不推上游"的策略冲突；尽量不改 | 先确认 MVP 不需要改 |
| SELinux | Magisk 启动进程的域可能被拒 | 真机 `logcat`/`dmesg` 看 avc |
| Flyme 后台策略 | 厂商可能冻结/杀进程 | 连续 24h 常驻测试 |
| 首次解锁（FBE） | 重启后未解锁时用户数据不可用，采集不到内容 | 设计上接受"解锁后可用" |
| 安全 | host 模式 = 公网可达的设备 | 密码 + 可信设备 + SRTP；不要暴露 ADB |
| 编码器输入 | ByteBuffer 路径的 CPU 开销 | 实测 720p30/1080p30 的占用与温度 |
| CI | 本 fork 只构建 Windows/iOS | Android host 只本地构建，不加 Actions |
| 声音 | 系统内录需要 MediaProjection 或 root 的 `REMOTE_SUBMIX` | 二期验证 |

## 8. 关键代码位置

- `apps/android/native/rtc_bridge.cpp`：Android JNI/RTC 入口；`:409-412` identity peer。
- `apps/desktop/src/gui/runtime/lan_runtime.cpp:10-22`：host 端注册的流。
- `apps/desktop/src/gui/runtime/gui_runtime.cpp:441`：**必须在 `MiniRtcInit` 之前注册流**。
- `apps/desktop/src/gui/runtime/peer_data_callbacks.cpp`：host 侧处理 `RemoteAction` 的入口（787 行）。
- `apps/desktop/src/screen_capturer/screen_capturer.h`：采集接口（帧数据 + `MiniRtcNativeVideoFrame`）。
- `deps/submodules/minirtc/src/api/minirtc.h`：host 需要的 `MiniRtcAddVideoStream` / `MiniRtcSendVideoFrameToPeer` / `MiniRtcUpdateVideoSettings`。
- `libs/wire/src/remote_action.cpp:183`：`MakeHostInformation`。
