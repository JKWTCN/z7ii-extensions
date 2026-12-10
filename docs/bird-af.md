# 鸟类 AF / Bird AF

## 中文

1. 在照片模式选择 **AF-S** 或 **AF-C**。通过 i 菜单或「照片拍摄菜单 → AF 区域模式」选择 **自动区域 AF（鸟）** 或 **宽区域 AF（鸟）**。
2. 自动区域会在取景画面内搜索鸟头。宽区域只在红色区域框内搜索。要独立调节宽高，在「照片拍摄菜单 → 自定义宽区域 AF」中配置 C1 或 C2，将「主体识别」设为「鸟类」，再调节「对焦区域大小」。
3. 取景时出现黄色识别框，按 **AF-ON** 对鸟类目标对焦。AF-S 单次对焦，AF-C 连续对焦。也可以在 f2「自定义控制」里将鸟类 AF 区域分配给现有的 AF 区域快捷键。

鸟类 AF 使用两级定点模型。先从整帧寻找可能有鸟的区域，再在候选区域内定位鸟头。识别框随取景更新，跟丢后重新搜索。鸟头过小、被遮挡或移出宽区域时，识别框可能消失。

独立鸟类区域保存在模块加载卡上的 `EXTENSIONS/BIRDDEV.CFG`。C1／C2 的尺寸和主体保存在 `EXTENSIONS/WIDEAF.CFG`，f2 分配保存在 `EXTENSIONS/AFAREA.CFG`。

## English

1. In photo mode, select **AF-S** or **AF-C**. Choose **Auto-area AF (birds)** or **Wide-area AF (birds)** from the i menu or **Photo shooting menu → AF-area mode**.
2. Auto-area AF searches the live view for a bird's head. Wide-area AF searches within the red area. To set the width and height independently, open **Photo Shooting Menu → Custom wide-area AF**, choose C1 or C2, set **Subject detection** to **Birds**, and adjust **Focus area size**.
3. The yellow detection box appears in live view. Press **AF-ON** to focus on the detected bird. AF-S focuses once and AF-C focuses continuously. You can also assign the bird AF areas to the existing AF-area shortcuts under f2 **Custom controls**.

Bird AF uses a two-stage fixed-point model. It searches the full frame for candidate birds, then localizes the head within a candidate region. It updates the box in live view and resumes the search when it loses the target. The box may disappear when the head is too small, obscured, or outside the wide area.

The dedicated bird AF area is saved in `EXTENSIONS/BIRDDEV.CFG` on the module card. C1/C2 dimensions and subject choices use `EXTENSIONS/WIDEAF.CFG`. f2 mappings use `EXTENSIONS/AFAREA.CFG`.

## v0.32.0 双 EXPEED 6 / Dual EXPEED 6

使用 `1.70-r5` 宿主时，将配对的 `Z72APP.BIN` 和 `Z72SLV.BIN` 放在同一张卡的根目录。副 E6 按当前 AF 模式执行鸟身及头眼检测、飞机检测或车辆检测。主 E6 负责取帧、跟踪、显示和提交原厂 AF。使用 `1.70-r4` 或仅加载主模块时，主 E6 也负责推理。 [飞机 AF](aircraft-af.md) · [车辆 AF](vehicle-af.md)

On host firmware `1.70-r5`, copy the matching `Z72APP.BIN` and `Z72SLV.BIN` to the root of the same card. The second EXPEED 6 runs bird-body and head detection, aircraft detection, or vehicle detection according to the selected AF mode. The main processor captures frames, tracks the subject, displays the box, and submits results to the camera's autofocus. On `1.70-r4` or when only the main module loads, the main processor also runs inference. [Aircraft AF](aircraft-af.md#english) · [Vehicle AF](vehicle-af.md#english)

从源码生成配对模块 / Build both modules from source

```powershell
python -B extensions/build_modules.py --output artifacts/Z72APP.BIN --slave-output artifacts/Z72SLV.BIN
```

## 实机画面 / On-camera examples

以下四张照片记录了早期版本对着屏幕上的鸟图取景时显示的识别框。黄色框表示识别位置，宽区域画面中的红色框表示搜索范围。

These four photos show live-view detection boxes from an earlier version while the camera was pointed at bird images on a screen. Yellow marks the detection, and red marks the wide-area search region.

| 自动区域 AF（鸟） / Auto-area AF (birds)                                                                          | 自动区域 AF（鸟） / Auto-area AF (birds)                                                                                 |
| ----------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ |
| ![冠羽鸟的头部出现黄色识别框 / Yellow detection box on a crested bird](images/bird-af/auto-area-crested-bird.png) | ![岩石上鸟的眼部附近出现黄色框 / Yellow box near the eye of a bird on a rock](images/bird-af/auto-area-bird-on-rock.png) |

| 宽区域 AF（鸟） / Wide-area AF (birds)                                                                                                                       | 宽区域 AF（鸟） / Wide-area AF (birds)                                                                                                                     |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| ![绿底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a green background](images/bird-af/wide-area-green-background.png) | ![蓝底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a blue background](images/bird-af/wide-area-blue-background.png) |

## 版本更新 / Version history

### v0.33.0

- 主侧取到帧后用事件唤醒鸟类推理任务。R5 的副 E6 推理期间，主 E6 最多预留一帧待处理。搜索和重捕获时的最短采样间隔为 32 ms，已有有效跟踪时为 65 ms。
- The main processor signals the Bird AF task when a frame is ready. On R5, it can queue one frame while the second EXPEED 6 runs inference. The minimum capture interval is 32 ms during search and reacquisition and 65 ms while a track is valid.

同机位实机对照使用同一份优化主模块，开机恢复宽区域 AF（鸟）。安装副模块后，AF 候选所用的源帧明显更新。本次首框在主侧回退时较早，两轮首次记录到按住 AF-ON 时的对焦状态不同。

The on-camera comparison used the same optimized main module and camera position, with Wide-area AF (birds) restored at startup. The companion delivered AF candidates from more recent frames. The first box appeared earlier in the main-only run. The focus states differed when AF-ON was first recorded.

| 指标 / Metric | 装副模块 / With companion | 主模块单独运行 / Main only |
| --- | ---: | ---: |
| 派工到推理结果，平均 / Mean dispatch-to-result time | 38.1 ms（50 次） | 100.3 ms（29 次） |
| `0x203` AF 候选源帧帧龄，中位数 / Median source-frame age at AF handoff | 101 ms | 365 ms |
| 恢复鸟类区域到首框提交 / Bird-area restore to first box submission | 571 ms | 229 ms |
| 首个记录到按住 AF-ON 的作业到首候选 / First AF-ON job to first candidate | 196 ms | 198 ms |

这组数据比较副侧推理与主侧回退。屏幕刷新和镜头合焦需要另行测量。

The results compare companion inference with main-processor fallback. Screen refresh and lens focus acquisition require separate measurements.

### v0.32.0

- 鸟类 AF 结合鸟身置信度和位置筛选鸟头候选，减少背景误框和锁偏。已通过离线回放验证。使用 `1.70-r5` 宿主时，可用副 E6 进行鸟身和头眼检测。[安装与构建](#v0320-双-expeed-6--dual-expeed-6)
- Bird AF uses body confidence and position to screen head candidates, reducing background detections and misplaced locks in offline replay. Host firmware `1.70-r5` supports bird-body and head detection on the second EXPEED 6. [Setup and build](#v0320-双-expeed-6--dual-expeed-6)
- 训练集新增火烈鸟、家朱雀、环嘴鸥和美洲金翅雀。
- Added flamingos, House Finches, Ring-billed Gulls, and American Goldfinches to the training set.

#### 双 E6 验证 / Dual EXPEED 6 verification

鸟眼专用副模块在 CFexpress 实机两轮的平均推理耗时分别为主 E6 **110.2 ms**（75 次）和副 E6 **35.9 ms**（507 次）。从首框所用的源帧到提交，分别为 182 ms 和 113 ms。从首个合格取景作业到提交首框分别为 1.892 秒和 6.202 秒。后屏流畅度未直接测量。三模型共用副模块在 ARM 回放的 65 组鸟眼帧和区域中复现了相同的主副侧输出。

In two on-camera CFexpress runs with the bird-only companion, inference averaged **110.2 ms** on the main EXPEED 6 (75 requests) and **35.9 ms** on the second (507 requests). Submitting the first box took 182 ms and 113 ms from its source frame, respectively. From the first eligible live-view job, it took 1.892 s and 6.202 s, respectively. The tests did not measure screen smoothness directly. The shared companion matched the main processor's output across 65 bird frame-and-region cases in ARM replay.

### v0.30.0

- 改用整帧粗检加鸟头定位的两级模型。
- Switched to a two-stage model that searches the full frame for candidate birds and then localizes the head.

#### 离线定位 / Offline localization

以 384×256 灰度图进行单帧定点回放，使用发布模型的鸟头分数门槛 −425（Q9）。1 以候选点落在任一鸟身标注框内为命中。2 以候选点到标注鸟头中心的距离不超过 5 像素与头部标注跨度 35% 中的较大值为命中。3 无鸟帧统计误框。以下结果来自小规模样本，衡量单帧定位，实机追焦和镜头合焦另行验收。

The fixed-point replay used single 384×256 grayscale frames and the shipped Q9 head threshold of −425. On 1, a hit is a candidate point inside any annotated bird box. On 2, a hit is within the greater of 5 pixels or 35% of the annotated head span from the center. 3 measures false detections on bird-free frames. These small samples measure offline localization.

| 数据集 / Dataset              | 帧数 / Frames |  命中 / Hits | 错框或误报 / Wrong or false | 无输出 / No candidate |
| ----------------------------- | ------------: | -----------: | --------------------------: | --------------------: |
| 1 留出 / Holdout              |           128 | 83（64.84%） |                           6 |                    39 |
| 2 留出 / Holdout              |            24 | 11（45.83%） |                           5 |                     8 |
| 3 Test Clean 无鸟 / Bird-free |            32 |           — |                10（31.25%） |                    22 |

### v0.29.0

- 改用单级鸟头识别。取景时跟随已识别的鸟头，跟丢后重新搜索。支持照片 AF-S／AF-C 和 AF-ON。
- Switched to a single-stage bird-head detector. It tracks the detected head in live view and resumes searching when the target is lost. Supports photo AF-S, AF-C, and AF-ON.

### v0.28.2

#### 定位测试 / Localization results

固定点模型在 1,447 张 CUB 留出图上定位到 755 个带标注的鸟头，另有 489 张出框但落在标注容差外。在 FBD 留出的 823 个无鸟帧上，34 帧出现误框。阈值只用训练划分选定。

The fixed-point model correctly localized 755 heads on 1,447 held-out CUB images. On 489 other images, the accepted box was outside the annotation tolerance. It also produced false boxes on 34 of 823 held-out FBD frames without birds. The confidence threshold was selected on the training split.

跟随回放使用相机采集的灰度取景帧，模拟亮度变化、连续位移和遮挡。跟随器在目标移出后撤框，收到新的检测结果后重新建立跟随。实际合焦取决于相机的对焦结果。

Tracking replay applied brightness changes, motion, and occlusion to a grayscale frame captured by the camera. The tracker cleared the box when the target disappeared and resumed tracking after a new detection. Actual focus depends on the camera's autofocus result.

### v0.28.1

- 扩大可识别的鸟类范围，并新增照片 AF-S 支持。待机取景可显示识别框，按 AF-ON 可单次对焦。适用于自动区域、宽区域及设为鸟类的 C1／C2。
- Expanded the range of recognized birds and added photo AF-S support. Live view shows detection boxes, and AF-ON focuses once. This applies to auto-area, wide-area, and C1/C2 presets set to Birds.

### v0.28.0

- 照片 AF-C 新增宽区域和自动区域鸟类识别，支持取景识别框、AF-ON、C1／C2 和 f2 AF 区域快捷切换。
- Added wide-area and auto-area bird detection in photo AF-C, with live-view detection boxes, AF-ON focusing, C1/C2 presets, and f2 AF-area shortcuts.
