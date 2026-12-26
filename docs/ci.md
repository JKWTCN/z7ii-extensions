# 持续集成 / Continuous integration

[简体中文](#简体中文) · [English](#english)

## 简体中文

[CI](../.github/workflows/ci.yml) 只在桌面应用、相关工具、打包依赖或相应 CI 配置发生变化时自动运行。只改说明文档、无关脚本或相机端代码会跳过。应用使用的像素偏移核心和 `releases/latest` 内置文件属于桌面依赖。

- 草稿 PR 不占用运行器。标记为 **Ready for review** 后会检查整个 PR，无需再次提交。直接提交非草稿 PR、重新打开或更新非草稿 PR 时也会检查。转回草稿会取消该 PR 正在运行的检查。
- 推送到 `main` 时也按相同路径筛选。手动运行 **Actions → CI → Run workflow** 可执行完整检查。固件发布流程独立运行。
- **CI complete** 汇总本次检查的结果。由于路径不匹配的 PR 不会生成此检查，请勿将它设为所有 PR 的必需检查。

在拉取请求的 **Checks** 中打开对应的工作流，在 **Summary → Artifacts** 下载测试版，保留 14 天。Windows 请选择 `Z7II-Tools-windows-x64`，Mac 请选择 `Z7II-Tools-macos-arm64`。解压后可用自带的 `Identity.cube` [测试六个标签页](../tools/desktop/README.md#windows-manual-checks)。只运行可信来源的程序。测试无需连接相机或刷写固件。通过自动检查并不代表通过实机验证。

## English

[CI](../.github/workflows/ci.yml) runs automatically for desktop app changes, the tools it uses, bundled inputs and their CI configuration. The same path list applies to pull requests and pushes to `main`. Documentation, unrelated scripts and camera-only changes skip this workflow. The shared Pixel Shift core, bundled files under `releases/latest` and license files count as desktop inputs.

Drafts use no runners. Mark a draft **Ready for review** to run checks on its full diff without another push. Opening a ready PR, reopening it and pushing updates to it also run checks when the PR matches. Returning to draft cancels the earlier run. Use **Actions → CI → Run workflow** to request all checks manually.

| When CI runs | Jobs |
| --- | --- |
| Every eligible run | Check Python, release notes, versions and checksums, run CI tests and compile both ARM host loaders |
| Workflow changes | Lint the workflows with actionlint |
| App, processing libraries, native build workflow or bundled inputs | Run Rust tests on Linux and build and test the packaged app on Windows x64 and macOS arm64 |
| Matching changes also affect camera modules, the host or release packaging | Build the two card modules and rehearse packaging, unless the main release workflow already does so |

The [selection script](../tools/ci/scope.sh) selects jobs after the path filter. A missing comparison base runs all checks. **CI complete** reports the result for a matching run. Keep it optional in branch protection because [GitHub leaves a path-filtered required workflow pending](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax-for-github-actions#onpushpull_requestpull_request_targetpathspaths-ignore) on unrelated PRs.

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
