# Z7II Tools

[简体中文](#简体中文) · [English](#english)

## 简体中文

同一套 Rust 界面定义生成两个原生应用。六个工具共用一个窗口，每个标签页独立保留文件、选项和运行记录。程序离线运行，在 **Language / 语言** 菜单里可随时切换语言。

| 系统 | 在仓库根目录构建 | 打开 |
| --- | --- | --- |
| [Windows](../windows/README.md) | `.\tools\windows\build.ps1` | `artifacts\windows\Z7IITools.exe` |
| [macOS](../macos/README.md) | `tools/macos/build.sh` | `artifacts/macos/Z7II Tools.app` |

两端都需安装稳定版 Rust。Windows 需 MinGW-w64 GCC（含 winpthreads）和 Rust 的 `x86_64-pc-windows-gnu` 目标。Mac 需配备 Apple 芯片，运行 macOS 13 或更高版本，并安装 Xcode 命令行工具。初次编译可能需要下载依赖。

按 Ctrl+1 至 Ctrl+6（Mac 上按 ⌘1 至 ⌘6）切换工具。无需连接相机即可试用「照片 LUT」。拖入 [Identity.cube](../macos/Identity.cube)，选择空文件夹，点击「生成 LUT 文件组」。应生成 Identity.LUT 和 Identity.Y3D。

**像素偏移**　将同一组连拍的 2–32 张 Z 7II 全尺寸 14 位 FX NEF 或包含这些原片的文件夹拖入第六个标签页。每批原片按文件名排序，请核对拍摄顺序。默认使用自适应算法，16 张起自动切换到 2×。选择输出文件夹，点击「合成 DNG」。需要 NEFX 时请用「Parsek 合成」。

**刷入修改版固件有变砖风险。** 请先阅读[快速开始](../../docs/quick-start.md#简体中文)。应用只准备文件。请核对机型、版本、存储卡和将要写入的文件。Windows 上仅允许直接写入系统识别为可移动的 exFAT 或 FAT32 卡。也可以「保存到文件夹」后按指南手动复制。

## English

One offline application provides six tabs. The same executable accepts subcommands for scripts. Each tab keeps its own selection and results, including while another tab is active.

| Platform | Build from the repository root | Launch |
| --- | --- | --- |
| [Windows](../windows/README.md#english) | `.\tools\windows\build.ps1` | `artifacts\windows\Z7IITools.exe` |
| [macOS](../macos/README.md) | `tools/macos/build.sh` | `open "artifacts/macos/Z7II Tools.app"` |

Use stable Rust and the native toolchain. Windows needs MinGW-w64 GCC with winpthreads and the Rust target installed by `rustup target add x86_64-pc-windows-gnu`. The Mac app requires Apple silicon, macOS 13 or later and Xcode Command Line Tools to build. The Mac build is ad-hoc signed for testing. Both builds embed the four required card files, optional calibration file, version and checksums from [the checked-in module release](../../releases/latest/). Rebuild after updating these files.

| Tab | Subcommand | Purpose |
| --- | --- | --- |
| Camera Update | `host` | Prepare the host and verification report. The GUI also exports modules and reviews card copies. |
| Photo LUT | `lut` | Convert an SDR Cube into a matching LUT and Y3D pair. |
| Parsek NEFX | `merge` | Select the reference frame, measure alignment or merge pixel-shift NEFs. |
| CinemaDNG | `video` | Inspect segmented ZRV, sync a companion movie, export frames or CSV files and cancel an export. |
| NEFX Repair | `repair` | Create compatible copies of affected NEFX files. |
| Pixel Shift | `pixelshift` | Merge a burst of Z 7II NEFs into a linear DNG. |

Launch without arguments to open the window. Use Ctrl+1 through Ctrl+6 on Windows or ⌘1 through ⌘6 on Mac to switch tabs. Drop files or press Ctrl+O / ⌘O. Use **Language / 语言** to select English, Simplified Chinese or the system preference.

```powershell
& .\artifacts\windows\Z7IITools.exe lut --help | Out-Host
```

```sh
"artifacts/macos/Z7II Tools.app/Contents/MacOS/Z7IITools" video --help
```

The original command names are aliases for the subcommands. To build the original five Rust console executables separately, use the build script with `-CliOnly` (Windows) or `--cli-only` (Mac). Some existing format diagnostics are in Chinese.

**Flashing modified firmware can brick a camera.** Read the [installation guide](../../docs/quick-start.md#english) before using Camera Update. The app prepares files locally. The camera performs the update. Review the destination and filenames before confirming a card copy. On Windows, only drives reported as removable with exFAT or FAT32 are eligible. If your reader reports a fixed disk, use **Save to Folder…** for modules and follow the guide for manual copying.

## Pixel Shift

Drop a folder or select 2–32 full-size 14-bit FX NEFs from one Z 7II burst. Use uncompressed or lossless compressed NEFs taken with the same lens and exposure. Each batch is sorted by file name. Add batches in capture order if file numbers wrap. Changing the reference keeps the capture order intact.

Choose **Adaptive** for the default merge, **Fast** for speed, **Handheld** for more movement, **Legacy** for the original camera algorithm or **Reference** for the floating-point implementation. Automatic scale uses 1× below 16 frames and 2× otherwise. Legacy requires 4, 8, 16 or 32 NEFs. Choose a folder and click **Merge DNG**. The app preserves an existing DNG and removes temporary output on cancellation.

For NEFX output, use **Parsek NEFX**. For additional [Pixel Shift commands](../z7ii_pixelshift/README.md), run `Z7IITools pixelshift --help`. The app uses the built-in Nikon reader. Optional LibRaw features such as `wrap` require the standalone CMake build.

## Tests

Run these commands after building. They use synthetic images and video and temporary folders. Allow about 600 MiB of temporary disk space. No camera, card or Nikon update package is required.

```sh
cargo test --release --locked --manifest-path tools/desktop/Cargo.toml --target-dir artifacts/desktop-build/rust
python3 -B tools/desktop/test.py
```

On Windows, append `--target x86_64-pc-windows-gnu --config tools/desktop/.cargo/config.toml` to the Cargo command and use `python`. The [desktop workflow](../../.github/workflows/desktop.yml) also tests a hidden Win32 window and the SwiftUI snapshot decoder on their native runners. [Download the test build](../../docs/ci.md#test-builds) for your platform and extract it. On macOS, unpack the inner app ZIP as well.

### Windows manual checks

1. Launch the EXE, use Ctrl+1 through Ctrl+6, change languages and resize the window at different scaling settings.
2. In Photo LUT, drag [Identity.cube](../macos/Identity.cube) onto the dashed box. Check that the outline turns solid and the file name and folder appear. Clear the selection and check that the dashed box returns. Use **Choose…** to select the file again, choose an empty output folder and create the pair. Check that both files exist and a second run preserves them.
3. Add several NEFs to Parsek, change the reference and switch tabs. Confirm the selection and file name persist.
4. With a sample ZRV, inspect the summary, try CSV export and cancel a frame export. Check that the incomplete sequence is discarded.
5. Under Camera Update, save modules to an empty folder. Try **Copy to Card…** with an ordinary folder and check it is rejected. Testing the UI does not require flashing a camera.
6. Drop a burst folder in Pixel Shift. Try a different reference, cancel a merge, then complete one. Confirm that rerunning with the same name preserves the DNG.

## Implementation

Edit [ui.rs](src/ui.rs) for screens and [app.rs](src/app.rs) for validation and interaction. Each platform renders the same rows, file picker requests and actions. [Windows](src/windows.rs) uses Win32 common controls. [macOS](../macos/Z7IITools.swift) uses a statically linked SwiftUI renderer with a small [C bridge](macos/Bridge.h). Only view data and user events cross the bridge.

[Jobs](src/jobs.rs) call the Rust libraries on worker threads. The [Pixel Shift worker](src/pixelshift.rs) invokes the same executable in CLI mode to isolate the C driver’s exit and signal handlers. The UI polls only while work is active. [Card preparation](src/card.rs) rechecks the destination after review, stages and verifies files, backs up affected files and publishes the main module last. Volume detection stays in the native adapters.

The packaged `LICENSE` includes the [third-party data notices](../../NOTICE) and, on Windows, the MinGW runtime notices. Keep it with the executable.

Parsek uses [rawler](https://github.com/dnglab/dnglab) 0.8.0 ([LGPL 2.1](rawler-LICENSE.txt)) for RAW decoding. The desktop crate pins dependency versions in Cargo.lock. To rebuild with a modified rawler, use Cargo's `[patch.crates-io]` with a local rawler checkout, update the lockfile and rerun the platform build.
