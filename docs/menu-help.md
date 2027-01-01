# 菜单帮助与数值显示 / Menu help and values

简体中文 | [English](#english)

## 机内帮助

在照片拍摄、视频拍摄、回放、自定义设定或设定菜单中选中带 `?` 图标的扩展项，按机身的 `?` 键打开帮助。用上下方向键滚动正文。帮助支持简体中文、繁体中文和英文，其他菜单语言显示英文帮助。

v0.49.0 扩展了帮助覆盖范围，包括照片拍摄菜单的「日期水印」「皮肤柔和」和「C 连拍」、视频拍摄菜单的「RAW 视频录制」、回放菜单的「筛选的播放」及设定菜单的「功能开关」。自定义设定菜单中的[陷阱对焦](trap-focus.md)、[预拍摄](jpeg-pre-capture.md)和[构图辅助](composition-reference.md)等扩展项也有帮助。帮助注明功能的使用条件，例如日期水印开启后会把连拍切为单张。 [功能互斥与连拍限制](feature-compatibility.md)

在 **设定菜单 → 操作改进** 中，选中子项也可按 `?` 查看说明。

[机内合成](pixel-shift.md#机内合成)的「输出格式」页中，每种格式都有单独的帮助。

v0.49.0 补齐了简体和繁体中文帮助用到的缺字，日语、韩语等界面的英文帮助使用完整的拉丁字库。修正版已通过 Z 7 II 实机验证。本地用原厂字形查找检查了 48 个主菜单和 15 个子菜单帮助页。

## 菜单右侧数值

预拍摄时间、像素变化拍摄的张数和间隔、构图辅助的不透明度、自定义 DISP 的网格和静音快门声音的音量等，会用原厂样式的图片显示当前值。预拍摄子菜单中的 `1.0 s` 在右侧显示为 `1s`。选择页仍显示完整选项名称。

| 右侧显示 | 含义 |
| --- | --- |
| `SW1` | 仅半按快门 |
| `AFON` | 仅按 AF-ON |
| `ANY` | 半按快门或按 AF-ON |
| `AUTO` | 陷阱对焦持续检测 |
| `RAW+J` | RAW＋JPEG |

有对应的原厂图片时直接复用。合成图片不可用时，对应数值会回退到短文字。全部功能开启时，一次开机最多显示 7 种合成图片，包括 `32`（N-Log 文件分段和像素偏移拍摄张数）。 [图片表的位置](native-menus.md#编号图片)

v0.36.0 的 R2 测试包已在 Z 7 II C 1.70 上验证繁体帮助的显示和滚动，以及取景时从 i 菜单切换 AF 区域的操作。

## English

### On-camera help

In the Photo Shooting, Video Recording, Playback, Custom Settings, or Setup menu, highlight an extension row showing a `?` icon and press the camera’s `?` button. Use the up and down controls to scroll. Help is available in Simplified Chinese, Traditional Chinese, and English. Other menu languages show English help.

v0.49.0 extends help to entries including **Date stamp**, **Skin softening**, **C-series bursts**, **RAW video recording**, **Filtered playback**, and **Feature modules**. Extension rows in the Custom Settings Menu, such as [Trap focus](trap-focus.md#english), [Pre-capture](jpeg-pre-capture.md), and [Composition reference](composition-reference.md#english), have help too. Help also explains what each feature requires. For example, enabling Date stamp switches continuous release to single frame. [Feature compatibility and burst limits](feature-compatibility.md#english)

Under **Setup Menu → Operation improvements**, highlight an option and press `?` to read its help.

On the **Output format** page of [In-camera merge](pixel-shift.md#in-camera-merge), each format has its own help.

v0.49.0 fills in missing glyphs in Simplified and Traditional Chinese help. English help uses a complete Latin font in Japanese, Korean, and other menu languages. The revised build passed on-camera testing on a Z 7 II. Offline checks used the camera’s font lookup on 48 main-menu and 15 submenu help pages.

### Menu values

Menu rows show the current pre-capture time, pixel-shift shot count and interval, composition-reference opacity, custom DISP grid, or silent shutter sound volume using Nikon-style pictures. The pre-capture choice `1.0 s` appears as `1s` in the value column. The choice pages show the full option names.

| Value | Meaning |
| --- | --- |
| `SW1` | Shutter half-press only |
| `AFON` | AF-ON only |
| `ANY` | Shutter half-press or AF-ON |
| `AUTO` | Continuous detection in Trap focus |
| `RAW+J` | RAW+JPEG |

The module reuses the camera’s pictures where available. If a composed picture is unavailable, the value falls back to short text. With every feature on, up to seven different composed pictures can be shown between power-on and power-off, including `32` (N-Log file splitting and the number of Pixel shift shots). [Places in the picture table](native-menus.md#code-pictures)

The v0.36.0 R2 test build verified Traditional Chinese help display and scrolling, and switching AF areas from the live-view i menu on a Z 7 II running C 1.70.

## 版本更新 / Version history

### v0.36.0

- 陷阱对焦、预拍摄、像素变化拍摄、构图辅助和星光视图新增机内帮助。按 `?` 可查看说明，支持简体中文、繁体中文和英文。
- Press `?` to view on-camera help for Trap focus, Pre-capture, Pixel shift shooting, Composition reference, and Starlight view in Simplified Chinese, Traditional Chinese, or English.
- 预拍摄、陷阱对焦和像素变化拍摄等菜单的右侧数值改用原厂样式的图片。图片不可用时显示简短文字。
- Menu values for Pre-capture, Trap focus, Pixel shift shooting, and other settings now use Nikon-style images. Short text appears when an image is unavailable.
