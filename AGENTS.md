# CrossDesk 工作约定

本仓库是 [kunkundi/crossdesk](https://github.com/kunkundi/crossdesk) 的 fork（`zyhwjl2022/crossdesk`），用于维护自有改动。

## 分支与上游

- 自有改动只提交到本 fork 的分支（当前为 `feat/windows-enhancements`），**不向上游提 PR**，也不推送到上游仓库。
- 上游 `kunkundi/crossdesk` 作为只读来源：用 `git fetch upstream mcp` 拉取，再 `git merge upstream/mcp` 并入我们的分支。方向永远是「只进不出」。
- 已配置的远端：
  - `origin` → `zyhwjl2022/crossdesk`（可写）
  - `upstream` → `kunkundi/crossdesk`（只读，不要 push）

## 合并上游

- 合并后先跑 `python3 localization/generate.py --check` 确认本地化资源同步，再用 `slint-viewer` 校验改动过的 `.slint` 文件语法。
- 冲突解决时优先保留上游实现：若上游已实现同一功能，删除我们的版本而不是并行维护两套。
- 合并结果以 GitHub Actions（`.github/workflows/build.yml`）全平台构建为编译门禁。

## 更新检查

- 客户端更新检查统一走 `https://version.crossdesk.cn/version.json`，**不要**改为从本 fork 读取版本清单——否则无法感知上游新版本。
