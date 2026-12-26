# Z7II Tools 发布 / Desktop releases

[Attach desktop releases](../.github/workflows/desktop-release.yml) 只向已发布且允许添加附件的正式版本添加桌面 ZIP。相机固件仍由原流程发布，无需等待桌面端。已有同名附件的 SHA-256 一致时会跳过，不一致时会停止。

## Windows

同一 `main` 提交的 **CI** 和 **Publish release** 都成功，且版本标签指向该提交后，工作流会把 CI 已测试的 Windows x64 ZIP 原样添加到发布页。校验内容包括 GitHub 记录的摘要、`COMMIT` 和包内的 `SHA256SUMS`。PR 构建不能用于发布。

如需重试，请在 **Actions → Attach desktop releases → Run workflow** 选择 `main`，填写正式版标签（如 `v1.2.3`），选择 `windows`。CI 测试包保留 14 天，过期后需先重新运行该提交的原始 CI。

## macOS（Apple 芯片）

1. 维护者在 **Settings → Secrets and variables → Actions → Variables** 配置可信签名仓库 `MACOS_RELEASE_REPOSITORY`（`owner/repo`）和签名证书的 Apple Team ID `MACOS_TEAM_ID`。上游无需 Apple 私钥。
2. 签名方在自己的仓库完成签名和公证，在 `macos-v1.2.3` 下发布 `Z7II-Tools-v1.2.3-macos-arm64.zip`。该标签须与上游 `v1.2.3` 指向同一提交。
3. 维护者在上游手动运行上述工作流，选择 `main`、`v1.2.3` 和 `macos`。工作流校验 arm64 应用、签名和公证票据后上传 ZIP。

## English

The [workflow](../.github/workflows/desktop-release.yml) adds ZIPs to existing, mutable stable releases. Firmware publishing runs independently. A retry skips matching files and stops on a conflicting digest. It never replaces a published asset.

**Windows x64** is automatic when **CI** and **Publish release** both succeed on the same `main` push and the release tag points to that commit. The workflow verifies the original Actions ZIP against GitHub’s digest, `COMMIT` and the internal `SHA256SUMS`. The release asset is `Z7II-Tools-v1.2.3-windows-x64.zip` for the example tag `v1.2.3`. PR builds are ineligible.

To retry, open **Actions → Attach desktop releases → Run workflow**, select `main`, enter the stable tag and choose `windows`. If the artifact has expired after 14 days, rerun the original push CI for that commit first.

**macOS (Apple silicon)** requires a maintainer to opt in.

1. Under **Settings → Secrets and variables → Actions → Variables**, set `MACOS_RELEASE_REPOSITORY` to the trusted public signing repository (`owner/repo`) and `MACOS_TEAM_ID` to the expected Apple Developer Team ID. Apple credentials stay with the signer.
2. The signer publishes `Z7II-Tools-v1.2.3-macos-arm64.zip` under `macos-v1.2.3` at the exact upstream tag commit.
3. Run **Attach desktop releases** on upstream `main` with `v1.2.3` and `macos`. Before uploading the ZIP, the workflow checks its digest, bundle ID, version, arm64 architecture, Developer ID, stapled notarization ticket and Gatekeeper assessment.
