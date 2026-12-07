# 车辆 AF / Vehicle AF

在照片 AF-S 或 AF-C 下，从 **照片拍摄菜单 → AF 区域模式** 或 **i 菜单 → AF 区域模式** 选择「自动区域 AF（车辆）」或「宽区域 AF（车辆）」。需要调整宽区域尺寸时，在「照片拍摄菜单 → 自定义宽区域 AF → C1／C2 → 主体识别」中选择「车辆」。指令拨盘和 f2 AF 区域快捷键也可调用车辆区域。在宽区域模式中，车辆中心须位于搜索范围内。

取景时黄色框标出模型检测到的车辆。半按快门或按 AF-ON 时，相机使用车辆中心附近的候选对焦。独立区域选择保存在加载模块的卡上的 `EXTENSIONS/CARAF.CFG`。

## English

In photo AF-S or AF-C, choose **Auto-area AF (vehicles)** or **Wide-area AF (vehicles)** from **Photo Shooting Menu → AF-area mode** or the **i** menu. For a resizable region, set **Photo Shooting Menu → Custom wide-area AF → C1/C2 → Subject detection** to **Vehicles**. You can also use the command dial or an f2 AF-area shortcut. Wide-area AF uses candidates whose centers are inside the selected region.

The yellow box shows the detected vehicle in live view. Half-press the shutter-release button or press AF-ON to focus near its center. The dedicated AF area selection is saved in `EXTENSIONS/CARAF.CFG` on the module card.

## 离线评估 / Offline evaluation

v0.30.0 使用 384×256 灰度输入、8 像素输出步长和 Q9 定点分数门槛 −619。每帧评估最高分候选。中心命中和框召回以有车帧为分母，要求候选通过门槛，并分别满足候选中心落在标注框内或框的 IoU ≥ 0.50。误报率以无车帧为分母。两组有车测试集绝大多数标注框长边超过 128 像素，远处小车的表现仍需更多样本。以下数字衡量单帧模型识别，实机追焦与合焦另行验收。

The model takes 384×256 grayscale frames with an 8-pixel output stride and a Q9 score threshold of −619. Each frame contributes its highest-scoring candidate. A center hit requires a score at or above the threshold and a center inside the annotated box. Box recall also uses the threshold and requires IoU ≥ 0.50. False positives are measured on vehicle-free frames. Most annotated vehicles in both positive test splits span more than 128 pixels along the longest box edge. More samples are needed to assess small or distant vehicles.

| 数据划分 / Split                | 帧数 / Frames | 中心命中 / Center hit | 框召回 / Box recall | 误报率 / False positives |
| ------------------------------- | ------------: | --------------------: | ------------------: | -----------------------: |
| 校准 / Calibration              |         1,800 |                88.61% |              86.72% |                       — |
| 校准 / Calibration              |         1,000 |                83.50% |              81.40% |                       — |
| 校准 / Calibration · 无车      |         1,800 |                    — |                  — |      1.00%（18 / 1,800） |
| 留出测试 / Held-out test        |        14,939 |                90.92% |              89.72% |                       — |
| 留出测试 / Held-out test        |         8,041 |                83.99% |              81.63% |                       — |
| 留出测试 / Held-out test ·无车 |         3,519 |                    — |                  — |      1.39%（49 / 3,519） |

## 实机画面 / On-camera examples

以下照片记录相机对着屏幕上的赛车画面取景时的识别框。 / These photos show live-view detections while the camera was pointed at racing footage on a screen.

| 取景示例 / Live-view example                                                                        | 取景示例 / Live-view example                                                                        |
| --------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| ![侧向赛车 / Race car from the side](images/vehicle-af/gt-race-side.jpg)                            | ![正面赛车 / Race car head-on](images/vehicle-af/gt-race-front.jpg)                                 |
| ![多辆方程式赛车迎面驶来 / Oncoming pack of formula cars](images/vehicle-af/formula-pack-front.jpg) | ![从后方取景的方程式赛车 / Formula cars seen from behind](images/vehicle-af/formula-pack-rear.jpg)  |
| ![部分遮挡的赛车 / Partly obscured race car](images/vehicle-af/partly-obscured-race-car.jpg)        | ![赛事转播中的多辆赛车 / Several cars in a race broadcast](images/vehicle-af/formula-broadcast.jpg) |
