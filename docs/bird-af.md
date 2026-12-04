# 鸟类 AF / Bird AF

## 中文

1. 在照片模式选择 **AF-S** 或 **AF-C**。AF-S 支持从 v0.28.1 开始。通过 i 菜单或「照片拍摄菜单 → AF 区域模式」选择 **自动区域 AF（鸟）** 或 **宽区域 AF（鸟）**。
2. 自动区域会在取景画面内搜索鸟头。宽区域只在红色区域框内搜索。要独立调节宽高，在「设定菜单 → 自定义宽区域 AF」中配置 C1 或 C2，将「主体识别」设为「鸟类」，再调节「对焦区域大小」。
3. 取景时出现黄色识别框，按 **AF-ON** 对鸟类目标对焦。AF-S 单次对焦，AF-C 连续对焦。也可以在 f2「自定义控制」里将鸟类 AF 区域分配给现有的 AF 区域快捷键。

鸟类 AF 模式、C1／C2 的鸟类识别选项，以及鸟类 AF 快捷键保存在模块所在卡的 `EXTENSIONS/BIRD.CFG`。C1／C2 的区域尺寸和原有设置仍使用 `Z72APP.CFG`。

## English

1. In photo mode, select **AF-S** or **AF-C**. AF-S is available from v0.28.1. Choose **Auto-area AF (birds)** or **Wide-area AF (birds)** from the i menu or **Photo shooting menu → AF-area mode**.
2. Auto-area AF searches the live view for a bird's head. Wide-area AF searches within the red area. To set the width and height independently, open **Setup menu → Custom wide-area AF**, choose C1 or C2, set **Subject detection** to **Birds**, and adjust **Focus area size**.
3. The yellow detection box appears in live view. Press **AF-ON** to focus on the detected bird. AF-S focuses once and AF-C focuses continuously. You can also assign the bird AF areas to the existing AF-area shortcuts under f2 **Custom controls**.

The selected bird AF mode, C1/C2 bird detection, and bird AF shortcuts are saved in `EXTENSIONS/BIRD.CFG` on the module card. C1/C2 dimensions and existing settings remain in `Z72APP.CFG`.

## 实机画面 / On-camera examples

以下四张照片记录了相机对着屏幕上的鸟图取景时显示的识别框。黄色框表示识别位置，宽区域画面中的红色框表示搜索范围。小目标的识别框有时会落在鸟头附近的上半身。

These four photos show the camera's detection boxes while it was pointed at bird images on a screen. Yellow marks the detected position, and red marks the search area in wide-area mode. On small subjects, the box can land on the upper body near the head.

| 自动区域 AF（鸟） / Auto-area AF (birds) | 自动区域 AF（鸟） / Auto-area AF (birds) |
| --- | --- |
| ![冠羽鸟的头部出现黄色识别框 / Yellow detection box on a crested bird](images/bird-af/auto-area-crested-bird.png) | ![岩石上鸟的眼部附近出现黄色框 / Yellow box near the eye of a bird on a rock](images/bird-af/auto-area-bird-on-rock.png) |

| 宽区域 AF（鸟） / Wide-area AF (birds) | 宽区域 AF（鸟） / Wide-area AF (birds) |
| --- | --- |
| ![绿底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a green background](images/bird-af/wide-area-green-background.png) | ![蓝底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a blue background](images/bird-af/wide-area-blue-background.png) |

## 定位测试 / Localization results

在 92 张留出测试图中，选取带可见眼标注且通过鸟头检测的 43 张。在 384×256 的回放画面上，测量识别框中心到最近眼部标注的距离。

Of 92 held-out test images, 43 had a visible eye annotation and an accepted head detection. On those 384×256 replay images, the test measured the distance from the box center to the nearest annotated eye.

| 定位误差 / Localization error | 鸟头候选 / Head candidate | 眼部细化后 / After eye refinement |
| --- | ---: | ---: |
| 5 像素以内 / Within 5 pixels | 19 / 43 | 21 / 43 |
| 10 像素以内 / Within 10 pixels | 30 / 43 | 31 / 43 |

眼部细化使 13 张图的误差减少超过 1 像素，2 张的误差增加超过 1 像素。在一张实机采集的黄莺取景帧中，回放定位误差从约 8 像素降至约 1 像素。以上数据衡量的是画面上的定位误差，实际合焦还取决于相机的对焦结果。

Eye refinement reduced the error by more than one pixel in 13 images and increased it by more than one pixel in two. In a replay of a warbler frame captured by the camera, the error fell from about eight pixels to about one. These figures measure localization in the frame. Actual focus depends on the camera's autofocus result.
