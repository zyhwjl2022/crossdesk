# CrossDesk 工作约定

本仓库是 [kunkundi/crossdesk](https://github.com/kunkundi/crossdesk) 的 fork（`zyhwjl2022/crossdesk`），用于维护自有改动。

## 分支与上游

- 自有改动只提交到本 fork 的分支（当前为 `feat/windows-enhancements`，也是本仓库的默认分支），**不向上游提 PR**，也不推送到上游仓库。
- 上游 `kunkundi/crossdesk` 作为只读来源：用 `git fetch upstream mcp` 拉取，再 `git merge upstream/mcp` 并入我们的分支。方向永远是「只进不出」。
- 已配置的远端：
  - `origin` → `zyhwjl2022/crossdesk`（可写）
  - `upstream` → `kunkundi/crossdesk`（只读，不要 push）

## 合并上游

- 合并后先跑 `python3 localization/generate.py --check` 确认本地化资源同步，再用 `slint-viewer` 校验改动过的 `.slint` 文件语法。
- 冲突解决时优先保留上游实现：若上游已实现同一功能，删除我们的版本而不是并行维护两套。
- 编译门禁是 `.github/workflows/fork-release.yml` 的 Windows 构建；iOS 侧对应 `fork-ios.yml` 的未签名构建。

## 只构建 Windows 与 iOS

- 本 fork 的分发渠道是 **Windows 与 iOS**：构建、发版、发包只做这两个平台，不要为其它平台消耗 Actions 额度。
- 上游自带的全平台 workflow（`build.yml`、`build-*`、`release-*`、`check-versions.yml`、`update-version-json.yml` 等）都已在仓库设置里 **disabled**。不要为了让某个改动通过而重新启用它们；需要全平台编译检查时临时 `gh workflow enable build.yml`，用完再 `disable`。
- 本 fork 自己维护的 workflow 有四个：
  - `fork-release.yml`：构建 Windows 安装包并发布 Release（可手动触发，也被 `fork-sync` 调用）。
  - `fork-sync.yml`：每日检查上游最新 Release，自动合并 `upstream/mcp`、构建、构建通过后才 fast-forward `feat/windows-enhancements`。
  - `fork-ios.yml`：构建未签名 iOS 包并发布 Release（可手动触发，也被 `fork-sync-ios` 调用）。
  - `fork-sync-ios.yml`：iOS 版的每日上游同步，维护 `feat/ios-enhancements`。

## 两个分支各自跟进上游

- `feat/windows-enhancements`（仓库默认分支）承载 Windows 改动；`feat/ios-enhancements` 承载 iOS 改动。**两分支独立合并上游**，各自的 sync workflow 只动自己的分支。
- 两边的工作分支名不同（`sync/upstream-v<版本>` 与 `sync/upstream-ios-v<版本>`），避免互相覆盖。
- 两分支互不 fast-forward 对方，也不要互相 merge，除非有明确需要。
- 同步任务各自按**本平台的 Release tag** 判断是否需要构建，不要跨平台判断：Windows 已发布不代表 iOS 已发布。

## iOS 构建与产物

- iOS 走 GitHub 托管的 `xcode-27` 镜像（arm64，Apple Silicon），**不需要 Apple 签名密钥**：全程 `CODE_SIGNING_ALLOWED=NO`，产出**未签名**包，由使用者自行用侧载工具重签名后安装。
- Release tag 前缀为 `crossdesk-ios-v<版本>`，与上游的 `ios-v*` 及本 fork 的 `crossdesk-v*` 都不撞名。
- 附件名固定为 `crossdesk-ios-arm64-unsigned-<版本>.ipa`（`Payload/CrossDeskMobile.app` 结构，供侧载）与 `crossdesk-ios-arm64-unsigned-<版本>.zip`（app + dSYM + 源码元数据 + 第三方声明）。
- **bundle 的 `MARKETING_VERSION` 只取上游版本的数字部分**（如 `1.7.8`），而 tag 与附件名保留完整版本（如 `1.7.8-1-20261201`）——因为 `1.7.8-20261201` 与 `1.7.8-1-20261201` 的数字前缀相同，只用数字会撞 tag。
- 源码元数据里的仓库地址通过 `CROSSDESK_SOURCE_REPOSITORY` 指向本 fork；`crossdesk-ios-v*` 已在 `prepare_source_metadata.py` 的 release tag 前缀列表中。

## 发版与版本号

- 版本号沿用上游（上游 Release 的 tag 去掉 `v`），本 fork 的 Release tag 加前缀：`crossdesk-v<版本>`（Windows）与 `crossdesk-ios-v<版本>`（iOS），避免与上游 194 个 tag 撞名。
- Windows 只发布安装包，附件名固定为 `crossdesk-win-x64-v<版本>.exe`；**不再构建便携包**（用不上，白耗 Actions 时间）。tag 与文件名的拼装逻辑在 `libs/wire`（`WindowsReleaseTag` / `WindowsReleaseAssetName` / `GitHubReleaseAssetUrl`），由 `wire_test` 锁定契约，改动时必须同步更新测试。

## 更新检查

- 客户端更新检查仍走 `https://version.crossdesk.cn/version.json` 判断「上游有没有新版本」，**不要**改为从本 fork 读取版本清单——否则无法感知上游新版本。
- 但**下载安装包只允许从本 fork 的 Release**：`https://github.com/zyhwjl2022/crossdesk/releases/download/crossdesk-v<版本>/...`。绝不能下载上游安装包，那会覆盖掉本 fork 的改动。
- 我们还没为该版本构建时（探测到 404），界面显示「上游未合并！」并禁用下载，而不是给出一个会回退改动的包。