# 持续集成 / Continuous integration

[简体中文](#简体中文) · [English](#english)

## 简体中文

[CI](../.github/workflows/ci.yml) 在拉取请求（包括草稿）和推送到 `main` 时运行。维护者可将 **CI complete** 设为合并前的必需检查。手动运行 **Actions → CI → Run workflow** 会执行全部检查。

- 每次检查 Python 语法、版本号、发布说明、两份 SHA-256 清单，并交叉编译主副宿主加载器。修改工作流时还会运行 actionlint。
- 修改卡载模块、宿主或发布文件时，CI 会构建主副模块，检查 Hook 冲突并试打包。实际发布仍由 `main` 上的独立发布流程负责。
- 修改桌面工具或内置模块时，CI 会运行 Rust 测试，在 Windows x64 和搭载 Apple 芯片的 Mac 上分别构建并测试应用。只改普通说明文档会跳过这些构建。

在拉取请求的 **Checks** 中打开对应的工作流，在 **Summary → Artifacts** 下载测试版，保留 14 天。Windows 请选择 `Z7II-Tools-windows-x64`，Mac 请选择 `Z7II-Tools-macos-arm64`。解压后可用自带的 `Identity.cube` [测试六个标签页](../tools/desktop/README.md#windows-manual-checks)。只运行可信来源的程序。测试无需连接相机或刷写固件。通过自动检查并不代表通过实机验证。

## English

[CI](../.github/workflows/ci.yml) runs on pull requests, including drafts, and pushes to `main`. **CI complete** is the single check maintainers can require for merging. It checks the result of each selected job. A newer commit cancels an older run on the same PR. Use **Actions → CI → Run workflow** for a full run.

| Change | What runs |
| --- | --- |
| Every change | Python syntax, release notes and version consistency, both checksum manifests, CI tests and ARM compilation of the two host loaders |
| Workflow definitions | actionlint |
| Extensions, host or release inputs | Both card modules on Windows, including the existing hook and size checks, followed by a dry run of release packaging |
| Desktop code, processing libraries (including the camera’s shared Pixel Shift core) or bundled release data | Rust formatting and engine tests on Linux, native builds and packaged-app tests on Windows x64 and Apple silicon Macs |

The [build selection script](../tools/ci/scope.sh) compares the proposed tree with its base. A missing base triggers all builds. A documentation-only change normally needs just the first row. The central workflow and shared CI scripts trigger both build paths.

### Test builds

1. On the PR, open **Checks**, follow the CI run and select **Summary → Artifacts**. A maintainer may need to approve a fork's first run.
2. Download `Z7II-Tools-windows-x64` or `Z7II-Tools-macos-arm64` within 14 days. Extract the archive. On macOS also unpack the app ZIP. Windows builds are unsigned and Mac builds are ad-hoc signed.
3. Check `COMMIT` for the tested Git revision and compare the file hash with the job summary. On PRs the revision is GitHub's test merge. Only run builds from code you trust.
4. Try the included `Identity.cube` in Photo LUT and follow the [Windows test checklist](../tools/desktop/README.md#windows-manual-checks). Report the commit, OS version, display scaling, steps and result. No camera is needed.

The app embeds `releases/latest`. The separate module build tests the source tree. The [packaging script](../tools/ci/package-release.sh) stages that run’s two fresh modules, recomputes their hashes and tests the archive. CI runs with read-only repository permissions. The [publisher](../.github/workflows/release.yml) still runs separately for changes to `Version.md` or `releases/` on `main`, where it performs its own build and packaging.

### Local checks

From the repository root, use Python 3.12, Git, Bash, `sha256sum` and Clang with ARM support.

```sh
python3 -B tools/ci/release.py
python3 -B -m unittest discover -v -s tools/ci
bash tools/ci/check-host.sh
BASE=origin/main bash tools/ci/scope.sh
```

See the [desktop tests](../tools/desktop/README.md#tests) and [module build instructions](../README.en.md#card-modules). LLVM 20.1.8 can build the v0.41.0 module pair. The original Nikon firmware fixture stays local. The [optional firmware test](../tools/macos/README.md#local-tests), physical card checks and on-camera verification are separate from CI.
