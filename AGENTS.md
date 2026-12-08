# CrossDesk 工作约定

本仓库是 [kunkundi/crossdesk](https://github.com/kunkundi/crossdesk) 的 fork（`zyhwjl2022/crossdesk`），用于维护自有改动。

## 分支与上游

- 自有改动只提交到本 fork 的分支（当前为 `feat/all-enhancements`，也是本仓库的默认分支），**不向上游提 PR**，也不推送到上游仓库。
- 上游 `kunkundi/crossdesk` 作为只读来源，方向永远是「只进不出」。**不要写死上游的分支名**：上游换过发布分支（`mcp` 在 12-03 停更，改为 `dev`）。同步脚本从最新 Release 的 tag 反查它所在的分支（优先上游默认分支），反查不到就报错停下，不要猜。
- 已配置的远端：
  - `origin` → `zyhwjl2022/crossdesk`（可写）
  - `upstream` → `kunkundi/crossdesk`（只读，不要 push）

## 合并上游

- 合并后先跑 `python3 localization/generate.py --check` 确认本地化资源同步，再用 `slint-viewer` 校验改动过的 `.slint` 文件语法。
- 冲突解决时优先保留上游实现：若上游已实现同一功能，删除我们的版本而不是并行维护两套。
- 编译门禁：Windows 用 `fork-release.yml`，iOS 用 `fork-ios.yml`，Android 用 `fork-android.yml`。

## 只构建 Windows、iOS 与 Android

- 本 fork 的分发渠道是 **Windows、iOS 与 Android（arm64）**：构建、发版、发包只做这三个平台，不要为其它平台消耗 Actions 额度。
- 上游自带的全平台 workflow（`build.yml`、`build-*`、`release-*`、`check-versions.yml`、`update-version-json.yml` 等）都已在仓库设置里 **disabled**。不要为了让某个改动通过而重新启用它们；需要全平台编译检查时临时 `gh workflow enable build.yml`，用完再 `disable`。
- 本 fork 自己维护的 workflow 有五个：
  - `fork-release.yml`：构建 Windows 安装包（可手动触发，也被 `fork-sync` 调用）。
  - `fork-ios.yml`：构建未签名 iOS 包（可手动触发，也被 `fork-sync` 调用）。
  - `fork-android.yml`：构建 arm64 Android APK（可手动触发，也被 `fork-sync` 调用）。
  - `fork-sync.yml`：每日检查上游最新 Release，从该 tag 所在分支合并、构建三个平台、至少一个平台通过后才 fast-forward 主分支。
  - `fork-create-release.yml`：为某个版本创建 Release 外壳，供各平台并行上传资产。

## 单一分支与三个平台

- **三个平台的改动都提交到 `feat/all-enhancements`**（仓库默认分支），一个分支同时承载三个平台；上游只合并一次。
- 定时任务（`fork-sync.yml`）只在**默认分支**上注册生效，所以统一分支必须就是默认分支，不要改成其它分支名。
- 各平台独立判断「是否需要构建」时，**按本平台的资产名判断**，不要只看 Release 是否存在：一个平台已发布不代表其它平台已发布。
- 同一版本的 Release 由 `fork-create-release.yml` 先创建（或确认已存在），各平台各自 `upload --clobber` 自己的资产，互不阻塞：一个平台构建失败不影响其它平台发布。

## iOS 构建与产物

- iOS 走 GitHub 托管的 `xcode-27` 镜像（arm64，Apple Silicon），**不需要 Apple 签名密钥**：全程 `CODE_SIGNING_ALLOWED=NO`，产出**未签名**包，由使用者自行用侧载工具重签名后安装。
- 附件名固定为 `crossdesk-ios-arm64-unsigned-<版本>.ipa`（`Payload/CrossDeskMobile.app` 结构，供侧载）与 `crossdesk-ios-arm64-unsigned-<版本>.zip`（app + dSYM + 源码元数据 + 第三方声明）；与 Windows 的 `crossdesk-win-x64-v<版本>.exe` 不冲突，可挂在同一个 Release 下。
- **bundle 的 `MARKETING_VERSION` 只取上游版本的数字部分**（如 `1.7.8`），而 tag 与附件名保留完整版本（如 `1.7.8-1-20261201`）——因为 `1.7.8-20261201` 与 `1.7.8-1-20261201` 的数字前缀相同，只用数字会撞 tag。
- 源码元数据里的仓库地址通过 `CROSSDESK_SOURCE_REPOSITORY` 指向本 fork。

### 有意保留的手势差异

- **双指上下滑动的方向与上游相反**（`RemoteTouchInputView.handleWheel`，只有 Y 轴取反）。上游对 X、Y 两轴都取反，导致屏幕上的双指手势与配对触控板路径（`handlePhysicalWheel`，Y 轴不取反）在同一个手指动作下滚动方向相反。本 fork 让 Y 轴与触控板路径一致。合并上游时若此处冲突，**保留我们的 Y 轴**，不要顺手改回上游写法。

## Android 构建与产物

- 只构建 **arm64**：产物为 `crossdesk-android-arm64-v<版本>.apk`，与上游命名一致。
- **用固定密钥签名**，密钥存在仓库 secrets（`ANDROID_KEYSTORE_BASE64`、`ANDROID_KEYSTORE_PASSWORD`、`ANDROID_KEY_ALIAS`、`ANDROID_KEY_PASSWORD`，PKCS#12）。原因：未签名的 Release APK 装不上，而 Gradle debug 密钥每次 CI 都重新生成，会让每次升级都必须先卸载。
- 本地备份在 `~/.crossdesk-android-key/`（`release.p12` + `credentials.txt`）。**换密钥会让已安装版本无法覆盖升级**，密钥丢了这个包就再也发不出可升级的版本。
- 未配置密钥时，job 退化为发布 debug APK（可安装但升级需卸载），并在 job summary 里说明。

## 发版与版本号

- 版本号沿用上游（上游 Release 的 tag 去掉 `v`），本 fork 的 Release tag 加前缀：`crossdesk-v<版本>`，避免与上游 194 个 tag 撞名。三个平台共用这一个 tag。
- 三个平台都发布到同一个 `crossdesk-v<版本>`：Windows 为 `crossdesk-win-x64-v<版本>.exe`（**不再构建便携包**），iOS 为 `crossdesk-ios-arm64-unsigned-<版本>.ipa` 与 `.zip`，Android 为 `crossdesk-android-arm64-v<版本>.apk`。tag 与文件名的拼装逻辑在 `libs/wire`（`WindowsReleaseTag` / `WindowsReleaseAssetName` / `GitHubReleaseAssetUrl`），由 `wire_test` 锁定契约，改动时必须同步更新测试。
- Release tag 必须指向**实际构建的那个 commit**：重跑时若只 `upload --clobber` 而不移动 tag，tag 会停留在首次构建的 commit 上，与产物内的源码元数据不一致。

## 更新检查

- 客户端更新检查仍走 `https://version.crossdesk.cn/version.json` 判断「上游有没有新版本」，**不要**改为从本 fork 读取版本清单——否则无法感知上游新版本。
- 但**下载安装包只允许从本 fork 的 Release**：`https://github.com/zyhwjl2022/crossdesk/releases/download/crossdesk-v<版本>/...`。绝不能下载上游安装包，那会覆盖掉本 fork 的改动。
- 我们还没为该版本构建时（探测到 404），界面显示「上游未合并！」并禁用下载，而不是给出一个会回退改动的包。