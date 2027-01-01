# 扩展菜单的位置与编号 / Native menu locations and codes

简体中文 | [English](#english)

扩展项按尼康自己的归类方式放进照片拍摄、自定义设定、视频拍摄、播放和设定菜单，位于相关原厂项目旁边。自定义设定中的扩展项带有原厂样式的字母编号图片，排在其后的原厂项目顺延编号，组标题和页眉显示对应的字母和编号。

## 各菜单中的位置

| 菜单 | 位置 | 扩展项 |
| --- | --- | --- |
| 照片拍摄 | AF 区域模式之后 | 自定义宽区域 AF、增强人脸识别 |
| 照片拍摄 | 焦距变化拍摄（Focus shift shooting）之后 | 像素变化拍摄、自动拍摄 |
| 照片拍摄 | 静音拍摄之后（末尾） | H+ 提速、3D LUT、C 连拍、数码增距、追焦优化、自动主体识别等其他照片扩展项 |
| 视频拍摄 | 视频品质之后 | 提升视频码率 |
| 视频拍摄 | 视频文件类型之后 | RAW 视频录制、视频慢门 (M)、1080P25P N-Log 内录 |
| 视频拍摄 | 末尾 | 录制正计时、宽区域主体切换、自定义宽区域 AF、非 CPU 镜头合焦辅助、遮挡后找回主体、增强人脸识别、增强动物识别、主体识别 AF 防遮挡、自动主体识别 |
| 播放 | 双格式记录播放插槽（Dual-format recording PB slot）之后 | 筛选的播放条件 |
| 播放 | 旋转至竖直方向之后 | 旋转至倒置方向 |
| 设定 | 顶部 | [操作改进](lcd-hold.md)、安卓互传 |
| 设定 | 限制显示屏模式选择（Limit monitor mode selection）之后 | 自动旋转信息显示 |
| 设定 | 蜂鸣音选项之后 | 静音拍摄快门声音 |
| 设定 | 连接到 PC 之后 | FTP 上传、浏览器相册、Wi-Fi 设置 |
| 设定 | 电池信息之后 | 控制面板电量显示 |
| 设定 | 保存/载入菜单设定（Save/load menu settings）之后 | 屏幕截图 |
| 设定 | 末尾 | 自定义固件版本、导出日志、[功能开关](feature-modules.md)、[开发者模式](developer-mode.md) |

视频拍摄菜单末尾的最后六项在照片菜单中也有。遮挡后找回主体在照片侧位于自定义设定 a14，两处打开同一页面。

自定义设定中的编号如下。

| 编号 | 项目 | 说明 |
| --- | --- | --- |
| a13、a14 | 陷阱对焦、遮挡后找回主体 | 扩展项 |
| d3 | 预拍摄 | 扩展项 |
| d4 至 d15 | 原厂 d3 至 d14 | 顺延一位，取景网格显示为 d13 |
| d16、d17 | 照片拍摄加亮显示、构图辅助 | 扩展项 |
| d18、d19 | 自定义照片 DISP、自定义视频 DISP | 扩展项 |
| f13 | 按两次 ISO 切换 | 扩展项 |

当前宿主不支持的项目会隐藏，不占用行和编号。在[功能开关](feature-modules.md)中关闭的功能也是如此，其后的编号依次前移。例如关闭「预拍摄」后，取景网格显示回到 d12。

与原厂项目相同，自定义设定中的扩展项改为非默认值后，编号旁显示星号。「自定义设定菜单 → 重设自定义设定 → 是」会一并重设这些扩展项，并清除 f2 按键上的扩展功能。其他菜单中的扩展项保持不变。在「功能开关」中关闭的功能不参与重设，其设置保留。「f2 自定义控制」关闭时，f2 按键上的扩展功能也保留。

## 添加一行

1. 照常在 `z72_feature` 中提供 `setup`，并在 `extensions/build_modules.py` 中登记功能，再把它写入 `extensions/tools/module_registry.py`。构建时会生成 `Z72_INDEX_<功能名>`。
2. 在 `extensions/sdk/menu/menu_placement.c` 的 `placements[]` 中加一项：`P(功能名, 菜单, 锚点, 顺序)`。功能名省略 `z72_` 前缀。
   - 菜单为 `SETUP`、`PHOTO`、`MOVIE`、`PLAYBACK`、`A`、`D` 或 `F`。
   - 锚点是上一行原厂项目的标签 ID。`0` 表示第一行之前，`Z72_ANCHOR_END` 表示最后一行之后，在自定义设定中指该组的首尾。
   - 多个扩展项使用同一锚点时，按顺序值从小到大排列。
3. 自定义设定中的扩展项还应提供 `setup->changed`（非默认值时返回非零，用于星号）和 `reset_custom`（重设自定义设定时先快照，再应用；全部成功后提交，任一步失败则恢复）。
4. `setup->visible` 返回零时，本次开机隐藏该行。
5. 新图片会占用图片表的位置，位置有限。加入图片前请先阅读[编号图片](#编号图片)。

没有写入 `placements[]` 的功能，以及锚点缺失或重复时，沿用 `setup->group` 指定的固定位置。编号由最终位置计算，无需手写。照片功能的 `setup->movie` 会在视频拍摄菜单末尾再加一行，不写入 `placements[]`。

### 编号图片

a1 至 a14、d1 至 d14 和 f13 至 f20 直接使用原厂图片。a15 至 a29、d15 至 d29 由模块在相机上用原厂数字图片合成，每个编号有普通和带星号两张。图片首次显示时才占用图片表的一个位置，并保留到关机。

C 1.70 的菜单图片表原有 5604 项。项数过多时，在取景中用 i 菜单切换 AF 区域模式会让相机停住。实机测量中，5733 项会停住，5701 项正常，与图片内容无关。因此上限设为 5701 项，最多增加 97 张图片。模块在启动时先放入功能图片，再为编号和数值图片分配剩余位置，总数不会超过此限制。

在 v0.49.0 中，功能全部开启时这样分配：

| 用途 | 位置 |
| --- | --- |
| 功能图片 | 80 |
| 编号 d15 至 d19，普通和带星号各一张 | 10 |
| 合成的数值图片 | 7 |

- 合成的数值图片共有 26 种，例如 `SW1`、`0.3s`、`10%`。N-Log 文件分段的 `32` 在启动时占一个位置，其余按首次显示的先后占用。位置用完后，新的数值显示为短文字，直到关机。
- 关闭带有图片的功能，会为数值图片腾出位置。
- 功能图片最多还能增加 4 张，编号和星号不受影响。再增加时，d15 至 d19 中会有编号只剩一张图片，星号到下次开机才更新。功能图片超过 92 张时，剩余位置不足以显示全部编号，自定义设定中的扩展项会退回固定位置。

## 已知限制

- 自定义设定中的扩展项不能加入[我的菜单](my-menu.md)。
- 「我的菜单」中的原厂自定义设定项目仍显示原厂编号。
- 扩展项第一页以下的子页面使用设定菜单样式的标题，不显示编号。
- 图片表位置有限。全部功能开启时，一次开机中用过 7 种合成数值（含 `32`）后，其他合成数值显示为短文字。
- 原厂菜单表与 C 1.70 不符，或剩余位置不足以显示全部编号时，扩展项退回照片拍摄和设定菜单中的固定位置。
- 扩展编号最大为 a29、d29 和 f20。
- 重设时若有设置无法写入存储卡，模块会恢复之前的扩展设置，原厂重设也不执行。确认页仍会关闭，没有提示。编号旁仍有星号，说明没有重设。
- 主处理器模块约多占用 0.6 MB 内存。

## English

Extension rows now sit in the Photo Shooting, Custom Settings, Movie Shooting, Playback, and Setup menus next to the Nikon items they relate to. Rows in Custom Settings carry item codes drawn like Nikon's. Nikon items below them move to the next number, and group titles and page headers show the matching letter and code.

### Where each row is

| Menu | Position | Extension rows |
| --- | --- | --- |
| Photo Shooting | After AF-area mode | Custom wide-area AF, Enhanced face detection |
| Photo Shooting | After Focus shift shooting | Pixel shift shooting, Auto capture |
| Photo Shooting | After Silent photography (end) | H+ speed boost, 3D LUT, C-series bursts, Digital teleconverter, AF-C tracking optimization, Auto subject detection, and all other photo extensions |
| Movie Shooting | After Movie quality | Increase video bitrate |
| Movie Shooting | After Movie file type | RAW video recording, Extended shutter speeds (mode M), 1080P25P Internal N-Log |
| Movie Shooting | End | Recording count-up timer, Wide-area subject switching, Custom wide-area AF, Non-CPU lens focus assist, Reacquire after occlusion, Enhanced face detection, Enhanced animal detection, Subject AF occlusion guard, Auto subject detection |
| Playback | After Dual-format recording PB slot | Filtered playback criteria |
| Playback | After Rotate tall | Rotate inverted |
| Setup | Top | [Operation improvements](lcd-hold.md#english), Android transfer |
| Setup | After Limit monitor mode selection | Auto rotate info |
| Setup | After Beep options | Silent shutter sound |
| Setup | After Connect to PC | FTP upload, Browser gallery, Wi-Fi settings |
| Setup | After Battery info | Control panel battery % |
| Setup | After Save/load menu settings | Screen capture |
| Setup | End | Custom firmware version, Export log, [Feature modules](feature-modules.md#english), [Developer mode](developer-mode.md#english) |

The last six rows at the end of the Movie Shooting Menu also have a row for photos. For Reacquire after occlusion that row is a14 in Custom Settings, and both rows open the same page.

Custom Settings uses these codes.

| Code | Item | Type |
| --- | --- | --- |
| a13, a14 | Trap focus, Reacquire after occlusion | Extension |
| d3 | Pre-capture | Extension |
| d4 to d15 | Nikon's d3 to d14 | Moved down by one. Framing grid display is d13 |
| d16, d17 | Photo shooting highlights, Composition reference | Extension |
| d18, d19 | Custom photo DISP, Custom movie DISP | Extension |
| f13 | Double-press ISO shortcut | Extension |

A row that the current host does not support is hidden and takes no code. The same goes for a feature switched off in [Feature modules](feature-modules.md#english): the codes after it close up. With Pre-capture off, for example, Framing grid display is d12 again.

As with Nikon's items, an asterisk appears beside the code when an extension row in Custom Settings differs from its default. **Custom Settings Menu → Reset custom settings → Yes** also resets these rows and clears extension functions from the f2 buttons. Extension rows in the other menus keep their settings. A feature switched off in Feature modules is left out of the reset and keeps its settings. With **f2 controls** off, the extension functions of the f2 buttons are kept too.

### Adding a row

1. Provide `setup` in the `z72_feature` as usual, list the feature in `extensions/build_modules.py`, and add it to `extensions/tools/module_registry.py`. The build creates `Z72_INDEX_<feature name>`.
2. Add one entry to `placements[]` in `extensions/sdk/menu/menu_placement.c`: `P(feature, host, anchor, order)`. Leave the `z72_` prefix out of the feature name.
   - The host is `SETUP`, `PHOTO`, `MOVIE`, `PLAYBACK`, `A`, `D`, or `F`.
   - The anchor is the label ID of the Nikon row above. `0` means before the first row and `Z72_ANCHOR_END` after the last, counted within the group in Custom Settings.
   - Rows that share an anchor are sorted by order, lowest first.
3. Rows in Custom Settings should also provide `setup->changed` (nonzero when the setting differs from its default, for the asterisk) and `reset_custom` (for Reset custom settings: snapshot, then apply, then commit when every row succeeded or restore after a failure).
4. When `setup->visible` returns zero, the row is hidden until the next power-on.
5. New pictures take places in the picture table, and only a few are left. Read [Code pictures](#code-pictures) before adding one.

A feature without an entry in `placements[]`, or whose anchor is missing or found twice, keeps the fixed slot of its `setup->group`. Codes follow from the final position and are never written by hand. `setup->movie` of a photo feature adds a second row at the end of the Movie Shooting Menu and has no entry in `placements[]`.

#### Code pictures

Codes a1 to a14, d1 to d14, and f13 to f20 use the camera's own pictures. The module composes a15 to a29 and d15 to d29 on the camera from Nikon's digit pictures. Each of these codes has a plain picture and one with an asterisk. A picture takes a place in the picture table when it is first shown and keeps it until power-off.

The C 1.70 menu picture table holds 5604 entries. With too many entries, the camera freezes when you change the AF-area mode in the live view i menu. Measured on a camera, 5733 entries froze and 5701 ran, whatever the pictures showed. The limit is therefore 5701 entries, which leaves room for 97 added pictures. At startup the module places the feature pictures first, then shares the remaining places between codes and value pictures. The total never exceeds this limit.

In v0.49.0, with every feature on, the places are used like this.

| Use | Places |
| --- | --- |
| Feature pictures | 80 |
| Codes d15 to d19, plain and with an asterisk | 10 |
| Composed value pictures | 7 |

- There are 26 composed value pictures, such as `SW1`, `0.3s`, or `10%`. The `32` for N-Log file splitting takes a place at startup. The others take one when they are first shown. Once the places are used up, new values appear as short text until power-off.
- Switching off a feature that has pictures leaves more places for value pictures.
- Four more feature pictures fit without affecting codes or asterisks. Beyond that, some of d15 to d19 have only one picture, and their asterisk is updated at the next power-on. Above 92 feature pictures, too few places remain for all codes, and the rows in Custom Settings return to their fixed slots.

### Known limits

- Extension rows in Custom Settings cannot be added to [My Menu](my-menu.md#english).
- Nikon's Custom Settings items in My Menu keep Nikon's own codes.
- Pages below the first page of an extension use a Setup-style title without a code.
- The picture table has few places. With every feature on, after seven different composed values since power-on, including the `32`, other composed values appear as short text.
- If Nikon's menu tables do not match C 1.70, or too few places remain for all codes, the rows return to fixed slots in the Photo Shooting and Setup menus.
- Extension codes end at a29, d29, and f20.
- If a setting cannot be saved to the card during a reset, the module restores the previous extension settings and Nikon's reset is not run. The confirmation page still closes without a message. Asterisks that remain beside the codes show that nothing was reset.
- The main module uses about 0.6 MB more memory.
