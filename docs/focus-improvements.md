# 对焦改进 / Focus improvements

## 照片和视频对焦

先把照片／视频选择器拨到要使用的模式，再打开对应拍摄菜单或 i 菜单的 **AF 区域模式**。高亮 i 菜单中的 AF 区域图标后也可转动指令拨盘。两种模式会分别记住选中的区域。

| 扩展功能 | 照片 | 视频 |
| --- | --- | --- |
| C1、C2 及鸟类、飞机、车辆、USB 外接识别的宽区域和自动区域 | AF-S、AF-C | AF-S、AF-C、AF-F |
| 主体跟踪和遮挡后找回主体 | AF-C | AF-C、AF-F |
| 非 CPU 镜头合焦辅助 | 手动对焦 | 手动对焦 |

在照片拍摄菜单中编辑 C1／C2 的尺寸和主体，或设置人脸、动物补检、主体切换和防遮挡。两种模式共用这些设置。视频 AF-F 可连续对焦，无需一直按住 AF-ON。使用主体跟踪时按 OK 开始或停止跟踪，按 W（Q）退出。视频保留 g2 按键分配，扩展不会播放 AF-C 蜂鸣音。

视频功能已通过模拟器检查，尚未实机验证。原厂对焦模式和镜头驱动保持不变。扩展需要相机提供兼容的识别帧，具体录制格式下的识别效果和对焦速度需要实测。

## Photo and movie focus

Set the photo/movie selector first. Open **AF-area mode** in the corresponding shooting menu or the i menu. You can also highlight the AF-area tile in the i menu and turn a command dial. Each mode remembers its own selection.

| Extension | Photo | Movie |
| --- | --- | --- |
| C1, C2 and the Wide and Auto areas for birds, aircraft, vehicles and USB recognition | AF-S, AF-C | AF-S, AF-C, AF-F |
| Subject tracking and reacquisition after occlusion | AF-C | AF-C, AF-F |
| Non-CPU lens focus assist | Manual focus | Manual focus |

Use the Photo Shooting Menu to edit C1/C2 dimensions and subjects or configure face and animal detection, subject switching and the occlusion guard. Both modes share those settings. Movie AF-F focuses continuously without holding AF-ON. For tracking, press OK to start or stop and W (Q) to exit. Movie mode retains g2 assignments and the extension keeps its AF-C beep off.

Movie support has been tested in emulation only. [Nikon’s focus modes](https://onlinemanual.nikonimglib.com/z7II_z6II/en/05_basic_settings_01.html) and lens control still apply. The extension needs compatible recognition frames from the camera. Detection and lens response at individual recording settings still need on-camera testing.

## 遮挡后找回主体

在照片拍摄菜单底部的「静音拍摄」之后，打开「遮挡后找回主体」并选择 ON 或 OFF。默认关闭，设置保存在加载卡的 `EXTENSIONS/REACQDEV.CFG`。

在照片模式选择 **AF-C → 主体跟踪**，对准目标后半按快门或按住 AF-ON。视频模式下选择 AF-C 或 AF-F，按 OK 开始跟踪。启用后，模块在低置信度时用最近可靠的位置引导原厂匹配。该位置从最后一次可靠匹配起保留 400 毫秒，辅助匹配之间至少间隔 80 毫秒。禁用时，主体跟踪使用原厂匹配流程。 [主体跟踪操作](subject-tracking.md)

菜单、设置保存和匹配回退已通过离线检查。

## Reacquire after occlusion

At the bottom of the Photo Shooting Menu, scroll past **Silent photography** to **Reacquire after occlusion**, then choose ON or OFF. It defaults to off and is saved in `EXTENSIONS/REACQDEV.CFG` on the module card.

In photo mode, select **AF-C → Subject tracking**, aim at the subject, and hold a half-press or AF-ON. In movie mode, select AF-C or AF-F and press OK to start tracking. When enabled, the module uses the last reliable position to guide native matching during low-confidence frames. The position expires 400 ms after the last reliable match, and assisted matches are at least 80 ms apart. With the switch disabled, subject tracking uses the native matching path. [Subject tracking controls](subject-tracking.md)

Menu navigation, settings persistence, and matcher fallback passed offline checks.

## 版本更新 / Version history

### v0.1.0-preview.28

- 加入「遮挡后找回主体」。照片 AF-C 主体跟踪可使用最近可靠位置引导低置信度画面的匹配，开关随 SD 模块设置保存。
- Added Reacquire after occlusion for photo AF-C subject tracking. Low-confidence frames can use the last reliable position to guide matching, and the setting is saved with the SD module preferences.
- 最近可靠位置保留 400 毫秒，辅助匹配最短间隔为 80 毫秒。可在设定菜单即时启停，默认关闭。
- The last reliable position remains available for 400 ms, and assisted matches are at least 80 ms apart. The Setup Menu switch takes effect immediately and defaults to Off.
