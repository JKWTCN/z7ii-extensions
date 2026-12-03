# 版本更新 / Version history

<!-- 发布流程会把下方标记之间的宿主固件要求放到每份 Release 说明开头。更新要求时编辑段落正文，保留两条标记。 -->

<!-- release-compatibility:start -->
## 宿主固件要求 / Host firmware requirements

`v0.28.0` 及之后的模块需要配合 `1.70-r4` 宿主固件使用。如果「设定菜单 → 自定义固件版本」显示其他宿主版本，建议更新至 `1.70-r4`。[快速开始](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md)

Modules starting with `v0.28.0` require host firmware `1.70-r4`. If **Setup Menu → Custom firmware version** shows a different host revision, we recommend updating to `1.70-r4`. [Quick Start](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md#english)
<!-- release-compatibility:end -->

<!-- 将新版本放在宿主固件要求下方、已有版本上方，使用 `## vX.Y.Z` 或 `## vX.Y.Z-preview.N` 作为标题。 -->

## v0.28.0

- `1.70-r4` 宿主支持从 SD 或 CFexpress Type B 加载模块，双卡均已就绪且有模块时优先 SD。宿主支持最大 4 MiB 模块文件和 12 MiB 镜像与 BSS。
- `Z72APP.CFG` 和配套文件跟随实际加载模块的卡，继续兼容已有正式配置。「自定义固件版本」显示宿主版本和 `BIN: SD` 或 `BIN: CFB`。加载及设置卡切换已通过实机验证。
- 照片 AF-C 新增「宽区域 AF（鸟）」和「自动区域 AF（鸟）」，支持取景时显示识别框、AF-ON 对焦及 f2 AF 区域快捷键。自定义宽区域 C1／C2 可选择鸟类识别并独立调整对焦区域大小。鸟类专属设置保存在 `EXTENSIONS/BIRD.CFG`。[鸟类 AF](docs/bird-af.md)
- Host `1.70-r4` loads modules from SD or CFexpress Type B, with SD taking priority when both cards are ready and have a module. The host supports module files up to 4 MiB and image plus BSS up to 12 MiB.
- `Z72APP.CFG` and companion files follow the loaded module’s card, using the existing configuration format. **Custom firmware version** shows the host revision and `BIN: SD` or `BIN: CFB`. Module loading and settings card selection passed on-camera testing.
- Photo AF-C adds **Wide-area AF (birds)** and **Auto-area AF (birds)**, with live-view detection boxes, AF-ON focusing, and f2 AF-area shortcuts. The resizable C1/C2 presets also support bird detection. Bird-specific settings are stored in `EXTENSIONS/BIRD.CFG`. [Bird AF](docs/bird-af.md#english)

## v0.27.0

- 视频拍摄菜单新增「扩展快门速度范围(M 模式)」。支持 FX 1080p 24p／25p 和 FX 4K 24p／25p／30p，最长 1 秒。
- Added **Extended shutter speeds (mode M)** to the Movie shooting menu. Supported FX modes are 1080p at 24p or 25p and 4K at 24p, 25p, or 30p, with exposures up to one second.

## v0.26.1

- 照片后屏的自定义 DISP 网格在眼感切换完成、渲染器空闲后刷新，减少网格更新对取景和后屏／取景器切换的影响。
- 修复像素变化拍摄的负数位移指令编码，改善 32 张自动标定的 RAW 配准和逐帧补测。
- 修复机身「视频文件类型」设为 MP4 时，单录 RAW 视频未保存音频、导出 CinemaDNG 时缺少 WAV 的问题。
- Custom DISP refreshes the photo rear-LCD grid once the eye-sensor display switch is complete and the renderer is idle, reducing interference with live view and LCD/EVF switching.
- Corrected signed pixel-shift commands and improved RAW registration and per-frame fallback for 32-shot calibration.
- Fixed missing WAV exports from ZRV-only recordings when the camera's Movie file type is set to MP4.

## v0.26.0

- 新增陷阱对焦，使用原厂合焦结果自动释放快门。支持半按快门、AF-ON、任一按钮或持续检测，以及每次拍摄 1／2／3／4／5／10／20 张。
- 陷阱对焦的开关、启动方式和张数随 SD 模块设置保存，初始为 OFF。
- 照片后屏的自定义 DISP 支持各预设独立选择取景网格，右栏显示当前样式。修复开启水平仪后快门类型、白平衡和防抖图标缺失的问题。
- Added trap focus, which releases the shutter when the camera confirms focus. Choose shutter half-press, AF-ON, either button, or continuous detection, with 1, 2, 3, 4, 5, 10, or 20 shots per trigger.
- The trap focus switch, start mode, and shot count are saved with the SD module settings. Trap focus defaults to off.
- Photo rear-LCD Custom DISP presets can select independent framing-grid styles. The grid row shows the current selection. Restored shutter type, white balance, and vibration reduction icons when the virtual horizon is enabled.

## v0.1.0-preview.54

- 机内合成新增全尺寸 JPEG 和 16 位线性 DNG。16 张实机测试耗时约为 JPEG 4 分钟、DNG 8 分钟。
- 合成进度页新增「请不要退出此界面」提示。
- 恢复自定义水平仪页上焦距左侧的防抖图标。
- 预拍摄新增 RAW＋JPEG 类型，首次默认 JPEG。类型、时长及启动方式保存到 SD 模块设置。半按或 AF-ON 启动后，全按沿用同一次原厂 H+。
- 打开预拍摄时自动切换到静音拍摄和 H+，关闭后在连拍及写卡结束时恢复原设置。
- Added full-resolution JPEG and 16-bit linear DNG output to in-camera merge. A 16-shot camera test took about 4 minutes for JPEG and 8 minutes for DNG.
- Added a reminder to stay on the merge progress screen.
- Restored the vibration reduction icon beside the focal length on Custom DISP horizon pages.
- Added RAW+JPEG as a pre-capture type, with JPEG as the initial default. Type, duration and start control are saved in the SD module settings. Fully pressing the shutter continues the H+ burst started by half-press or AF-ON.
- Enabling pre-capture switches to silent photography and H+. Turning it off restores the previous settings after the burst and writes finish.

## v0.1.0-preview.53

- 加入 4／8／16／32 张机内自动位移标定，按档位保存并自动应用，逐轮导出实测偏差和 D7 指令。
- Added in-camera calibration for all four shot counts, with individual profiles applied automatically and per-round CSV logs for measured errors and D7 commands.
