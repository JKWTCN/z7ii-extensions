# 鸟类 AF / Bird AF

## 中文

1. 在照片模式选择 **AF-S** 或 **AF-C**。AF-S 支持从 v0.28.1 开始。通过 i 菜单或「照片拍摄菜单 → AF 区域模式」选择 **自动区域 AF（鸟）** 或 **宽区域 AF（鸟）**。
2. 自动区域会在取景画面内搜索鸟头。宽区域只在红色区域框内搜索。要独立调节宽高，在「设定菜单 → 自定义宽区域 AF」中配置 C1 或 C2，将「主体识别」设为「鸟类」，再调节「对焦区域大小」。
3. 取景时出现黄色识别框，按 **AF-ON** 对鸟类目标对焦。AF-S 单次对焦，AF-C 连续对焦。也可以在 f2「自定义控制」里将鸟类 AF 区域分配给现有的 AF 区域快捷键。

从 v0.28.2 起，模块直接定位鸟头。首框出现后按取景帧更新位置，跟丢后继续搜索。自动区域分区扫描，首框时间取决于鸟头的位置。鸟头太小、被遮挡或移出宽区域时，识别框可能消失。

鸟类 AF 模式、C1／C2 的鸟类识别选项，以及鸟类 AF 快捷键保存在模块所在卡的 `EXTENSIONS/BIRD.CFG`。C1／C2 的区域尺寸和原有设置仍使用 `Z72APP.CFG`。

## English

1. In photo mode, select **AF-S** or **AF-C**. AF-S is available from v0.28.1. Choose **Auto-area AF (birds)** or **Wide-area AF (birds)** from the i menu or **Photo shooting menu → AF-area mode**.
2. Auto-area AF searches the live view for a bird's head. Wide-area AF searches within the red area. To set the width and height independently, open **Setup menu → Custom wide-area AF**, choose C1 or C2, set **Subject detection** to **Birds**, and adjust **Focus area size**.
3. The yellow detection box appears in live view. Press **AF-ON** to focus on the detected bird. AF-S focuses once and AF-C focuses continuously. You can also assign the bird AF areas to the existing AF-area shortcuts under f2 **Custom controls**.

Starting in v0.28.2, the module detects bird heads directly. It updates the box from live-view frames and resumes the search when it loses the target. Auto-area AF scans the frame in sections, so the time to the first box depends on the bird's position. The box may disappear when the head is too small, obscured, or outside the wide-area box.

The selected bird AF mode, C1/C2 bird detection, and bird AF shortcuts are saved in `EXTENSIONS/BIRD.CFG` on the module card. C1/C2 dimensions and existing settings remain in `Z72APP.CFG`.

## 实机画面 / On-camera examples

以下四张照片记录了早期版本对着屏幕上的鸟图取景时显示的识别框。黄色框表示识别位置，宽区域画面中的红色框表示搜索范围。

These four photos show live-view detection boxes from an earlier version while the camera was pointed at bird images on a screen. Yellow marks the detection, and red marks the wide-area search region.

| 自动区域 AF（鸟） / Auto-area AF (birds) | 自动区域 AF（鸟） / Auto-area AF (birds) |
| --- | --- |
| ![冠羽鸟的头部出现黄色识别框 / Yellow detection box on a crested bird](images/bird-af/auto-area-crested-bird.png) | ![岩石上鸟的眼部附近出现黄色框 / Yellow box near the eye of a bird on a rock](images/bird-af/auto-area-bird-on-rock.png) |

| 宽区域 AF（鸟） / Wide-area AF (birds) | 宽区域 AF（鸟） / Wide-area AF (birds) |
| --- | --- |
| ![绿底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a green background](images/bird-af/wide-area-green-background.png) | ![蓝底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a blue background](images/bird-af/wide-area-blue-background.png) |

## v0.28.2 定位测试 / v0.28.2 localization results

固定点模型在 1,447 张 CUB 留出图上定位到 755 个带标注的鸟头，另有 489 张出框但落在标注容差外。在 FBD 留出的 823 个无鸟帧上，34 帧出现误框。阈值只用训练划分选定。

The fixed-point model correctly localized 755 heads on 1,447 held-out CUB images. On 489 other images, the accepted box was outside the annotation tolerance. It also produced false boxes on 34 of 823 held-out FBD frames without birds. The confidence threshold was selected on the training split.

跟随回放使用相机采集的灰度取景帧，模拟亮度变化、连续位移和遮挡。跟随器在目标移出后撤框，收到新的检测结果后重新建立跟随。实际合焦取决于相机的对焦结果。

Tracking replay applied brightness changes, motion, and occlusion to a grayscale frame captured by the camera. The tracker cleared the box when the target disappeared and resumed tracking after a new detection. Actual focus depends on the camera's autofocus result.
