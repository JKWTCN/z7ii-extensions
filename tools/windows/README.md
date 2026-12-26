# Z7II Tools for Windows

[简体中文](#简体中文) · [English](#english)

## 简体中文

默认构建[统一桌面应用](../desktop/README.md)。在 Windows 上安装稳定版 Rust 和带 winpthreads 的 MinGW-w64 GCC，将 gcc、ar 和 windres 所在的 bin 目录加入 PATH 后，从仓库根目录运行以下命令。

```powershell
rustup target add x86_64-pc-windows-gnu
.\tools\windows\build.ps1
.\artifacts\windows\Z7IITools.exe
```

按 Ctrl+1 至 Ctrl+6 切换工具。第六个标签页「像素偏移」可将同一组 NEF 原片合成为 DNG。分发时请附带构建目录中的 LICENSE。应用支持简体中文和英文，可直接拖放文件。也可以用同一个程序运行子命令，例如 `& .\artifacts\windows\Z7IITools.exe lut --help | Out-Host`。

### 独立命令行工具（可选）

在 Windows PowerShell 5.1 或 PowerShell 7 中可直接调用五个控制台程序。它们使用与图形界面相同的 Rust 处理逻辑，无需点击窗口。适合批处理，也可由本机的自动化助手调用。

**已有压缩包**　解压后在包含 `bin` 的目录打开 PowerShell。运行以下命令检查五个程序，并用临时文件测试 LUT 转换和重复写入保护。无需接入相机或存储卡。

```powershell
$bin = (Resolve-Path -LiteralPath .\bin).Path
.\test.ps1
```

**从源码构建**　在已安装稳定版 Rust 和 Visual Studio C++ 生成工具的 Windows 上，从仓库根目录运行以下命令。初次构建时 Cargo 需要下载依赖。

```powershell
.\tools\windows\build.ps1 -CliOnly
$bin = (Resolve-Path -LiteralPath .\artifacts\windows\bin).Path
.\tools\windows\test.ps1
```

构建脚本单独使用 `artifacts/windows-build` 作为编译目录。Parsek 已有命令行入口，另外四个程序通过 Cargo 的 `cli` 功能选择控制台入口。原有 Windows GUI 的默认构建方式及 `releases` 目录保持不变。

### 调用约定

- 每个程序支持 `--help`。使用 `&` 调用程序，路径作为独立参数传入。多个文件请使用 PowerShell 数组展开，避免拼接命令字符串。
- 每次调用后立即检查 `$LASTEXITCODE`。0 表示成功，非零表示失败。进度或诊断信息可能写入标准错误，不能以是否出现标准错误判断成功。
- 在当前 PowerShell 会话中设置 `$env:Z7II_TOOLS_LANG = 'zh-Hans'` 可启用简体中文提示。命令参数和 JSON 字段名保持不变。
- 使用已有的输出文件夹。输出文件重名时不会覆盖，视频报告会自动编号。批量修复中，部分文件失败时，已成功生成的副本仍会保留。
- 下面的文件名均为示例。请先设置 `$bin`，再将输入路径换成实际路径。

```powershell
$out = (New-Item -ItemType Directory -Force -Path .\out).FullName
& "$bin\cube-to-lut.exe" --help
```

### 照片 LUT

```powershell
& "$bin\cube-to-lut.exe" '.\Film Look.cube' "$out\Film.LUT"
if ($LASTEXITCODE -ne 0) { throw 'LUT conversion failed' }
```

同时输出 `Film.LUT` 和 `Film.Y3D`。文件主名只能使用 1–19 个英文字母、数字、空格、短横线或下划线。

### 像素变化合成和 NEFX 修复

```powershell
$frames = @(Get-ChildItem -LiteralPath .\frames -File -Filter '*.NEF' |
    Sort-Object Name | Select-Object -ExpandProperty FullName)
& "$bin\parsek-nefx.exe" --calculate-only @frames
if ($LASTEXITCODE -ne 0) { throw 'Alignment failed' }
& "$bin\parsek-nefx.exe" --correct-ca -o "$out\Merge.NEFX" @frames
if ($LASTEXITCODE -ne 0) { throw 'Merge failed' }

& "$bin\ibis-nefx-repair.exe" '.\Old merge.NEFX'
if ($LASTEXITCODE -ne 0) { throw 'Repair failed' }
```

第一张为参考原片。仅计算配准可使用 2–32 张，合成需 4、8、16 或 32 张同场景、同曝光和同方向的全尺寸 14 位 FX 原片。修复工具可接收多个文件或文件夹，仅扫描文件夹的第一层，保留原文件并跳过已兼容文件。

### RAW 视频

```powershell
$json = & "$bin\zrv-cinemadng.exe" --info '.\Clip.ZRV'
if ($LASTEXITCODE -ne 0) { throw 'Video inspection failed' }
$clip = $json | ConvertFrom-Json
$clip | Select-Object width, height, fps, frames, parts, audio
& "$bin\zrv-cinemadng.exe" -o $out '.\Clip.ZRV'
if ($LASTEXITCODE -ne 0) { throw 'CinemaDNG export failed' }
```

`--info` 只读并向标准输出写入 JSON。选择首段 `.ZRV` 可合并连续分段。可用 `--movie .\Clip.MOV` 与同名同期视频同步，或用 `--details`、`--report` 单独导出 CSV。

### 生成宿主固件

```powershell
& "$bin\build-master.exe" '.\stock\Z7_2_0170.bin' "$out\Z7_2_0170.bin"
if ($LASTEXITCODE -ne 0) { throw 'Host build failed' }
Get-Content -LiteralPath "$out\Z7_2_0170.bin.json" -Raw | ConvertFrom-Json
```

仅使用尼康 Z 7II 原厂 C 1.70 文件，生成 1.70-r5 宿主和 JSON 校验报告。该命令只写入文件，不会操作相机。**刷入修改版固件有变砖风险。文件校验不能保证实机兼容性。**

## English

Install stable Rust and MinGW-w64 GCC with winpthreads. Put its `bin` directory on PATH for `gcc`, `ar` and `windres`. Run `rustup target add x86_64-pc-windows-gnu` once, then `.\tools\windows\build.ps1` to produce [the unified desktop app](../desktop/README.md#english) at `artifacts\windows\Z7IITools.exe`. Keep the accompanying `LICENSE` with the executable. Press Ctrl+1 through Ctrl+6 to switch tabs and Ctrl+O to choose files. The same executable accepts subcommands such as `lut`, `video` and [`pixelshift merge`](../desktop/README.md#pixel-shift). In PowerShell, pipe output to `Out-Host` to wait for the GUI-subsystem executable.

For the **optional standalone console tools**, run `.\tools\windows\build.ps1 -CliOnly` and `.\tools\windows\test.ps1`. The smoke test uses temporary files in a separate folder and needs no camera. The five console executables are in `artifacts\windows\bin`.

Use the PowerShell examples above or pass `--help` to any executable. Pass input paths as individual arguments, check `$LASTEXITCODE` immediately after each call, and keep stderr separate from JSON stdout. Success returns zero. Video inspection with `--info` is read-only. The host builder requires original Nikon Z 7II C 1.70 firmware and writes files locally. **Flashing modified firmware can brick the camera.**
