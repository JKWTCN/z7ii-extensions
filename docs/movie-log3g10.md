# Log3G10 内录

[简体中文](#简体中文) · [English](#english)

## 简体中文

`movie_log3g10` 是一个独立视频录制插件，沿用 **1920 × 1080（FX / DX，支持 25p / 30p）、12 位 YUV 4:2:2 无损 `.NLC`** 双核采集与写卡管线，并在图像管线加载曲线表时支持在 **N-Log（旁路）**、**RED Log3G10（Rev-C / v3）**、**Sony S-Log3** 与 **Fujifilm F-Log2** 之间切换。

### 实现方式

- **独立插件与互斥**：作为独立模块注册（`Z72_MOVIE_LOG3G10`），与 RAW 视频录制、Open Gate 和 N-Log 内录互斥，互不干扰原有实现与配置。
- **1D 传递函数替换**：沿用 12-bit 无损采集与双核流水线，仅在色彩曲线加载阶段切换 1D 传递函数：**N-Log**（旁路）、**Log3G10**（`0.18` → `1/3`）、**S-Log3**（`0.18` → `420/1023`）或 **F-Log2**（`0.18` → `0.391`）。
- **色域后置转换**：机内保持 **N-Gamut（ITU-R BT.2020 原色、D65 白点）** 色域基线不变——其中 **N-Log** 与 **F-Log2** 原生即使用 BT.2020，无需色域矩阵；**Log3G10** 与 **S-Log3** 在后期或 `ztools` 中按标准 3×3 矩阵在线性光下转换至 **REDWideGamutRGB** 或 **S-Gamut3.Cine**。

### 使用方法

1. 进入视频模式，断开 HDMI，确保 RAW 视频录制与 Open Gate 均已关闭。
2. 打开 **视频拍摄菜单 → 视频文件类型（Movie file type）**（采用 Nikon ZR 风格菜单层级）：
   - **12位 Log (NLC)**：右侧显示当前色调模式图标（`OFF`、`N-Log`、`3G10`、`SLOG`、`FLOG`）。按 **右方向键** 进入 **色调模式（Tone mode）** 子菜单，按顺序可选 **OFF**（关闭 Log）、**N-Log**、**Log3G10**、**S-Log3**、**F-Log2**；按 **OK** 启用 12 位 Log (NLC) 录制。当「画面尺寸/帧频」高于 `1920×1080 30p`（如 4K、1080p 50p/60p/100p/120p、慢动作或 Open Gate）时，该选项会置灰不可选，且会自动关闭所有 Log 录制功能。
   - **H.264 8位 (MOV)** / **H.264 8位 (MP4)**：按 **OK** 切回原厂 8 位视频录制并关闭 12 位 Log 内录。
   - **文件分段 (GiB)**：可选不分段、4、8、16、32 GiB（FAT32 卡请选 4 GiB）。
3. 退出菜单，等待白色 **LOG** 图标出现后按实体 **REC** 开始或停止录制。录制完成后，等图标恢复白色且写卡灯熄灭再关机或取卡。
4. 录像文件保存在可用卡（主卡优先）的 `LOG3G10/` 目录下，命名为 `Z72LG000.NLC`、`Z72LG001.NLC` 等；模块配置保存于 `LOG3G10.CFG`。

### 后期与 ztools 色域转换参数

后期或 `ztools` 处理时，先将 Log3G10 解码到线性光，应用以下 **N-Gamut (BT.2020) → REDWideGamutRGB** 矩阵（来源：RED 白皮书 `915-0187 Rev-C`），再编码回 Log3G10。

**Log3G10 编解码（Rev-C / v3）**

- `a = 0.224282`, `b = 155.975327`, `c = 0.01`, `g = 15.1927`
- 编码：`y = (x + c) < 0 ? (x + c) * g : a * log10((x + c) * b + 1)`
- 解码：`x = y < 0 ? (y / g) - c : (pow(10, y / a) - 1) / b - c`

**N-Gamut (BT.2020) → REDWideGamutRGB（线性光，D65）**

```text
[  0.853263,  0.079695,  0.067042 ]
[  0.029375,  0.809195,  0.161430 ]
[  0.051575,  0.208097,  0.740329 ]
```

**逆矩阵 REDWideGamutRGB → N-Gamut (BT.2020)**

```text
[  1.180431, -0.094040, -0.086391 ]
[ -0.028017,  1.311442, -0.283425 ]
[ -0.074360, -0.362078,  1.436437 ]
```

可使用配套脚本校验矩阵、导出 JSON 参数供 `ztools` 使用，或生成默认 65³ `.cube` 3D LUT 直接加载到 DaVinci Resolve：

```bash
python tools/movie_log3g10/gamut_matrix.py --verify
python tools/movie_log3g10/gamut_matrix.py --json
python tools/movie_log3g10/gamut_matrix.py --cube z72_ngamut_to_rwg_log3g10_65.cube --size 65
python tools/movie_log3g10/gamut_matrix.py --target sgamut3cine --cube z72_ngamut_to_sgamut3cine_slog3_65.cube --size 65
```

## English

`movie_log3g10` is a standalone movie recording plugin built on the **1920 × 1080 (FX / DX, 25p / 30p), 12-bit YUV 4:2:2 lossless `.NLC`** dual-core capture and writer pipeline. It supports switching the 1D transfer curve between **N-Log (bypass)**, **RED Log3G10 (Rev-C / v3)**, **Sony S-Log3**, and **Fujifilm F-Log2** while preserving the camera's **N-Gamut (ITU-R BT.2020 primaries, D65)** gamut baseline.

### Implementation

- Registered as an independent mode (`Z72_MOVIE_LOG3G10`), mutually exclusive with RAW video and Open Gate recording.
- Replaces only the 1D transfer function (**N-Log**, **Log3G10**, **S-Log3**, or **F-Log2**). **N-Log** and **F-Log2** natively share the BT.2020 gamut and need no gamut matrix.
- Performs gamut conversion from **N-Gamut (BT.2020)** to **REDWideGamutRGB** or **S-Gamut3.Cine** in post-production or `ztools` using the published linear-light 3×3 matrices.

### Usage

1. Enter movie mode, disconnect HDMI, and turn off RAW video and Open Gate recording.
2. Open **Movie Shooting Menu → Movie file type** (Nikon ZR-style hierarchy):
   - **12-bit Log (NLC)**: displays the active Tone mode badge on the right (`OFF`, `N-Log`, `3G10`, `SLOG`, `FLOG`). Press **Right** to open **Tone mode** (`OFF`, `N-Log`, `Log3G10`, `S-Log3`, `F-Log2`). Press **OK** to enable 12-bit Log (NLC). When **Frame size/frame rate** is higher than `1920×1080 30p` (4K, 1080p 50/60/100/120p, slow-motion, or Open Gate), this option is greyed out and unselectable, and all Log recording functions are automatically disabled.
   - **H.264 8-bit (MOV)** / **H.264 8-bit (MP4)**: press **OK** to switch back to stock 8-bit recording and disable 12-bit Log.
   - **File splitting (GiB)**: choose `No splitting`, `4`, `8`, `16`, or `32 GiB` (use `4 GiB` on FAT32).
3. Exit the menu, wait for the white **LOG** icon, and press **REC** to start or stop. Clips are written to `LOG3G10/Z72LG000.NLC` and settings are stored in `LOG3G10.CFG`.
4. Use `tools/movie_log3g10/gamut_matrix.py` to export JSON constants for `ztools` or generate 65³ `.cube` 3D LUTs (`--target rwg` or `--target sgamut3cine`) for DaVinci Resolve workflows.
