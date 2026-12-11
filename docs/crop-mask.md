# 取景遮挡 / Crop mask

在 **设定菜单 → 取景遮挡** 中选择 **关闭**、**1:1**、**4:3**、**16:9**、**2:1** 或 **XPan**（65:24）。选择比例后，照片后屏取景会用 75% 不透明的黑色遮挡画框以外的区域，画框外的景物仍隐约可见。比 3:2 更宽的比例（16:9、2:1、65:24）遮挡上下两侧，更窄的比例（1:1、4:3）遮挡左右两侧。遮挡只用于构图参考，不改变拍摄的照片，也不改变相机的影像区域设置。

- 遮挡位于拍摄信息之下，不会挡住快门速度、光圈等显示。
- 与[构图辅助](composition-reference.md)同时开启时，遮挡叠在参考图之上。
- 进入菜单、回放、视频、放大取景或切换到取景器时不显示遮挡，回到照片后屏取景后自动恢复。
- 竖拍界面下遮挡仍按传感器方向显示。

设定菜单右侧显示当前选择，例如 **OFF** 或 **16:9**。进入子菜单时聚焦当前选项，确认并保存成功后更新。选择保存在实际加载 `Z72APP.BIN` 的卡上的 `EXTENSIONS/CROPDEV.CFG`。

### i 菜单

在自定义设定 **f1 自定义 i 菜单** 中可把 **取景遮挡** 放入照片 i 菜单的任一位置。

- 图块显示当前比例；开启遮挡时右上角显示裁切图标。光标停在图块上时，i 菜单顶部显示「取景遮挡」。
- 转动指令拨盘切换比例。
- 按 OK 或点按图块，打开与原厂项目相同样式的比例选择面板。
- 以取景器优先等方式让 i 菜单显示在后屏信息显示上时（例如后屏关闭时按 i），按 OK 直接切换到下一个比例。
- i 菜单打开期间不显示遮挡，关闭 i 菜单后按新的比例显示。

**状态：** 已在 Z 7 II（C 1.70）上实机验证。目前仅支持后屏，取景器中不显示遮挡。

## English

Choose **OFF**, **1:1**, **4:3**, **16:9**, **2:1**, or **XPan** (65:24) in **Setup Menu → Crop mask**. With a ratio selected, photo live view on the rear screen darkens everything outside that frame with 75% black, so you can still see what lies just outside it. Ratios wider than 3:2 (16:9, 2:1, 65:24) mask the top and bottom; narrower ones (1:1, 4:3) mask the sides. The mask is a framing guide only: it does not change captured images or the camera's image area setting.

- The mask sits under the shooting information, so shutter speed, aperture, and other readouts stay visible.
- When [Composition reference](composition-reference.md#english) is also shown, the mask covers the reference image.
- The mask is hidden in menus, playback, movie mode, magnified view, and the viewfinder. It returns with photo live view on the rear screen.
- In the portrait interface, the mask follows the sensor's orientation.

The Setup Menu shows the active choice, such as **OFF** or **16:9**. The picker opens with the current choice highlighted and updates it after a successful save. The setting is stored in `EXTENSIONS/CROPDEV.CFG` on the card that loaded `Z72APP.BIN`.

### i menu

You can put **Crop mask** in any photo i-menu slot from Custom Settings **f1 Customize i menu**.

- The tile shows the current ratio, with a crop icon in its top-right corner while a mask is on. With the cursor on the tile, the top of the i menu reads **Crop mask**.
- Turn a command dial to change the ratio.
- Press OK or tap the tile to open a ratio panel like the camera's own items have.
- When the i menu opens over the information display on the rear screen (for example, pressing i with viewfinder priority while the rear screen is off), OK moves straight to the next ratio.
- The mask is hidden while the i menu is open and shows the new ratio once it closes.

**Status:** Verified on a Z 7II (C 1.70). Only the rear screen is supported; the viewfinder shows no mask.
