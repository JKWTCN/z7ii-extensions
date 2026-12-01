# 版本更新 / Version history

<!-- 将新版本放在顶部，使用 `## vX.Y.Z` 或 `## vX.Y.Z-preview.N` 作为标题。 -->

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
