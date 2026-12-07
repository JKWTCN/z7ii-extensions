# 半格位移标定 / Half-step calibration

### 为什么要标定？

根据我的统计分析,不同的 z7ii 的防抖模组设置相同的值,得到的位移不太一样.如果不标定的话会导致合成产生非常大的色差.

下面两张图对比了未标定时合成结果的边缘色差。

![未标定时合成结果的边缘色差对比](images/ibis-calibration/edge-fringing-comparison.png)

![未标定的合成结果在尼康工坊中的同一处边缘](images/ibis-calibration/nx-studio-edge-detail.png)

### 如何标定

使用 `v0.1.0-preview.53` 或更新的 SD 模块，在机内分别标定平时会用的拍摄张数。模块会按该档的正式拍摄顺序逐张测量 X/Y 偏差、微调 D7 指令并复拍验证。

#### 机内自动标定

1. 把相机固定在稳固的三脚架上。选一张平整的哑光印刷图，让文字、线条和图案均匀覆盖画面，横竖都有细节。使用稳定光源，避开反光、大片空白和密集重复纹理。
2. 用 M 档，固定快门、光圈、ISO 和焦距，手动对焦。选择 FX 和 L，关闭闪光和包围。使用单卡记录，或将机身设为 RAW／JPEG 分卡。使用分卡时，标定读取 NEF 所在的卡。由镜头控制防抖的组合请手动开启防抖。标定原片会留在 `DCIM`，32 张档最多拍 132 张 14 位未压缩 NEF，建议预留约 12 GB。
3. 在 **照片拍摄菜单 → 像素变化拍摄 → 拍摄张数** 选 4、8、16 或 32 张，再选 **位移标定 → 自动标定当前张数**。回到取景，全按并松开快门一次。首轮沿用 **开始拍摄延迟**（默认 10 秒）。等待屏幕显示结果，标定中保持相机和目标静止。
4. 看到 **网格标定已保存** 后，选 **开启（单组）** 或 **开启（连续）**，用同一张数、同一构图、0 秒拍摄间隔拍一组普通摇摇乐复核。后续同档拍摄会自动读取保存的标定表。其他档位需分别标定。标定表和 CSV 保存到加载模块的卡。已有的 16 张 `Z72PCAL0.DAT` 可继续使用。

每轮最后会多拍一张中心用于估计组内漂移。机内最多拍 4 轮，从第二轮起，只有一整轮的位移帧全部取得可信测量且每轴误差绝对值都在 **0.125 RAW 像素**以内才会保存。遇到 `no_fit` 时，先检查对焦、光线和画面纹理。末尾中心为 `drift_unusable` 时，先检查机身、三脚架和被摄体是否移动。

如需比较标定前后，可在尚无启用标定表的 16 或 32 张档先拍一组作为基线，再做自动标定，然后用相同构图和曝光复拍。手动半格 X/Y 参数仍可在 **位移标定** 中调整。

#### 32 张实机复测

在 32 张档，模块优先用较密的轻滤波配准。个别帧缺少可信测量时，可用强滤波补齐，该帧的漂移由同一滤波下的中心帧校正。首尾中心漂移超出常规范围时，只有第 17 张使用同一中心指令且实测位移支持首尾插值，才继续校正。

**失败案例（不推荐）**

这次 32 张标定拍完四轮，最后一轮仍有 3 张无法确定唯一的配准结果，标定表未保存。大面积平滑反光面和单向木纹缺少均匀分布的横竖细节，标定时应避开这样的构图。

![32 张标定失败案例，画面以反光面和纵向木纹为主](images/ibis-calibration/32-shot-low-texture.jpg)

**成功案例（推荐）**

使用下图的印刷品复测，三轮共拍 99 张。第 3 轮全部 31 个位移点达标，X、Y 最大绝对误差均为 0.0625 RAW 像素，标定表成功保存。推荐用这样带多种字号和横竖边框的印刷品，让清晰的双向细节覆盖画面大部分区域。

![32 张标定成功案例，印刷品上有多种字号和横竖边框](images/ibis-calibration/32-shot-printed-target.jpg)

使用床单成功案例,要有像素级别的可见细节纹理,平直不一定但是至少要保证成像大部分在焦平面.

![床单](images\ibis-calibration\32-shot-sheet-target.jpg)

#### 用 AI 核对结果

把这次标定在卡上的完整 `PC000001/TRACE.CSV`（编号随次数变化）交给能读取文件并执行计算的 AI，可复制下面这段。

> 请用代码按 `mode_shots` 和 `round` 分组分析 CSV。用 `shot=2…mode_shots` 的 `error_x_px`、`error_y_px` 计算每轮有效帧数、每轴最大绝对误差和 RMS，列出缺测或任一轴超过 0.125 RAW 像素的帧，附 `shot`、`grid`、`nef` 和 D7 指令。另报告末尾中心的 `raw_x_px`、`raw_y_px` 漂移。结合 `run_result`、首尾参考有效性和末轮完整性判断是否通过复验并保存。缺测保持为空。仅有 CSV 时，结论限于机内测量。

独立复测可附同一轮的 NEF，让 AI 在未插值的绿色 Bayer 平面上做多区域亚像素配准，按首尾中心和拍摄时间估计漂移，再与 CSV 的理想位置和实测值比较。复核普通拍摄组时，按同档 CSV 的拍摄顺序对照理想位置，只有取得该组的独立中心参考测量时才校正漂移。

#### Parsek NEFX 的使用局限

**仅计算**适合桌面初查。选同一轮的首张为参考，查看每帧的平移、旋转、相关系数和跳过记录。该功能一次支持 2 至 32 张 NEF。32 张档的标定轮共 33 张，可先测前 32 张，再用同一首张和末尾中心单独测一次。[Parsek NEFX](../releases/parsek-nefx-gui.exe)

![Parsek NEFX 的仅计算结果，显示四张原片的整像素位移](images/ibis-calibration/parsek-calculate-only.png)

Parsek 将每个 2×2 Bayer 单元平均后，用灰度金字塔拟合整幅画面的平移和旋转。画面漂移、被摄体移动及局部纹理都可能影响结果。平移显示到三位小数，相关系数衡量整幅画面的匹配程度。亚像素测量可信度应结合重复拍摄、各区域的测量一致性和跳过帧来判断。实拍 `DSC_9290–9305` 组的二维 RMS，Parsek 为 0.16 px，局部 RAW 配准为 0.10–0.11 px。误差接近机内门槛时，先核对完整 CSV，再用多区域 RAW 配准独立复测。[实拍数据对比](pixel-shift-measurements.md)

### Why calibrate?

In my measurements, different Z 7II bodies moved the sensor by different amounts for the same actuator command values. A mismatch in sensor movement can cause visible color fringing in the merged image.

The two images below compare color fringing along an edge in a merge made without calibration.

![Edge color fringing comparison for a merge made without calibration](images/ibis-calibration/edge-fringing-comparison.png)

![The same edge in the uncalibrated merge viewed in NX Studio](images/ibis-calibration/nx-studio-edge-detail.png)

### How to calibrate

Use SD module `v0.1.0-preview.53` or later to calibrate each shot count you use. The camera measures the X and Y error of each frame in the regular shooting order, adjusts its D7 command, and captures another round to verify the result.

#### In-camera automatic calibration

1. Use a sturdy tripod and a flat, matte printed target with horizontal and vertical detail across the frame. Use steady lighting and avoid reflections, large blank areas, and dense repeating patterns.
2. Use manual exposure and focus. Keep the shutter speed, aperture, ISO, and focal length fixed. Select FX/L and turn off flash and bracketing. Use single-card recording or RAW/JPEG split recording. Calibration reads the NEF card in split mode. Turn on vibration reduction manually if the lens controls it. The originals stay in `DCIM`. Allow about 12 GB for the maximum 132 uncompressed 14-bit NEFs in a 32-shot calibration.
3. Go to **Photo Shooting Menu → Pixel shift shooting**, choose 4, 8, 16, or 32 shots, then select **Shift calibration → Calibrate current shot count**. Return to live view, fully press and release the shutter once, and wait for the result without moving the camera or target. The first round uses **Start delay** (10 seconds by default).
4. Once **Grid calibration saved** appears, select **On (single set)** or **On (continuous)** and capture a regular series with the same shot count and composition and a zero-second shot interval. Later series of that count load the profile automatically. Calibrate other counts separately. Calibration profiles and CSV files are saved to the card that loads the module. Existing 16-shot `Z72PCAL0.DAT` files remain compatible.

Each round adds a closing center frame to estimate drift. The camera runs up to four rounds and can save from round two onward. Saving requires reliable measurements from every displacement frame in a single round, with an absolute error of **0.125 RAW pixels or less on each axis**. If the log shows `no_fit`, check focus, lighting, and texture. If the center frame shows `drift_unusable`, check for movement of the camera, tripod, or target.

For a before-and-after comparison, capture a baseline series in 16- or 32-shot mode while the count has no active profile. Calibrate the same count, then repeat the series with the same composition and exposure. The manual X and Y half-step settings are available under **Shift calibration**.

#### 32-shot camera retest

The 32-shot mode starts with denser, lightly filtered alignment. It can fill an individual missing measurement with the stronger filter, using center-frame drift measured with that same filter. The midpoint frame may corroborate larger drift when it uses the same center command and its measured position agrees with the interpolation between the first and last frames.

**Failed calibration (avoid this setup)**

This 32-shot calibration ran for four rounds. In the final round, three frames still had equally supported alignment results, so the camera did not save a profile. Avoid compositions dominated by smooth reflections and wood grain running in one direction. The camera needs horizontal and vertical detail distributed across the frame.

![Failed 32-shot calibration with a reflective surface and mostly vertical wood grain](images/ibis-calibration/32-shot-low-texture.jpg)

**Successful calibration (recommended target)**

The retest with the printed target below captured 99 frames in three rounds. All 31 displacement frames in the third round passed with a maximum absolute error of 0.0625 RAW pixels on each axis, and the camera saved the profile. A target like this has text at several sizes and horizontal and vertical borders, providing sharp detail in both directions across most of the frame.

![Successful 32-shot calibration using printed text and borders as the target](images/ibis-calibration/32-shot-printed-target.jpg)

A bedsheet also worked as a calibration target. Use fabric with visible texture at the pixel level. The sheet can be uneven as long as most of the frame stays in sharp focus.

![Successful 32-shot calibration using a bedsheet as the target](images/ibis-calibration/32-shot-sheet-target.jpg)

#### Check the result with AI

Attach the full `TRACE.CSV` from the numbered directory for the run, such as `PC000001`, and use this prompt.

> Use code to group the CSV by `mode_shots` and `round`. For shots 2 through `mode_shots`, report the valid-frame count, maximum absolute error and RMS per axis, and any missing frame or frame exceeding 0.125 RAW pixels on either axis. List the shot, grid, NEF and D7 values for those frames. Report the closing center frame's RAW drift separately. Use `run_result`, the reference and drift-anchor status, and final-round coverage to assess verification and saving. Keep missing values blank. Limit CSV-only conclusions to the camera's own measurements.

For independent verification, attach the matching NEFs for multi-region subpixel registration on undemosaiced green Bayer planes. Estimate drift from the center frames and capture times, then compare the measured shifts with the ideal and measured positions in the CSV. For regular series, match shots to the ideal positions in the CSV for that shot count. Apply drift correction only when there are independent center reference measurements for that series.

#### Parsek NEFX limitations

**Calculate only** is useful for an initial desktop check. Set the first shot of the round as the reference and inspect the translation, rotation, correlation, and skipped frames. It accepts 2 to 32 NEFs at a time. For a 33-frame round in 32-shot mode, measure the first 32 frames together, then measure the first and closing center frames as a pair. [Parsek NEFX](../releases/parsek-nefx-gui.exe)

![Parsek NEFX Calculate only results showing full-pixel movement in a four-shot series](images/ibis-calibration/parsek-calculate-only.png)

Parsek averages each 2×2 Bayer cell and fits a whole-image translation and rotation using a grayscale pyramid. Drift, subject movement, and local texture can affect the fit. Translation is displayed to three decimal places and correlation describes the whole-image match. Assess subpixel reliability using repeat captures, agreement across regions, and any skipped frames. In the `DSC_9290–9305` series, Parsek reported a 2D RMS error of 0.16 px, compared with 0.10–0.11 px from local RAW registration. For results near the camera's verification threshold, check the full CSV and independently register multiple RAW regions. [Camera measurements](pixel-shift-measurements.md)

## 版本更新 / Version history

### v0.1.0-preview.40

- 加入机内 X／Y 半格位移校准，设置随 SD 模块保存。Parsek NEFX 的「仅计算」可测量整像素和半像素位移。
- Added in-camera X and Y half-step calibration, saved with the SD module settings. Calculate only in Parsek NEFX measures full-pixel and half-pixel offsets.
- 机内默认 X=11、Y=9，供 16 张与 32 张模式使用。标定时先用 4 张一组确认整像素移动，再用 16 张一组中的第 5 张和第 13 张分别测量 X、Y 半像素位移。
- The camera defaults to X=11 and Y=9 for 16- and 32-shot series. Calibration uses four frames to check full-pixel movement, then frames 5 and 13 of a 16-shot series to measure the X and Y half-pixel offsets.
