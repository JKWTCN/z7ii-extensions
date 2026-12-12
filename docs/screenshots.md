# 相机屏幕截图 / On-camera screenshots

简体中文 | [English](#english)

把背屏上看到的画面直接保存到存储卡，方便写文档、报告问题和对比设置。默认关闭。

| 菜单 | 实时取景 | 回放 |
| --- | --- | --- |
| ![实机截图：照片拍摄菜单](images/z7ii-screenshot-menu.png) | ![实机截图：实时取景](images/z7ii-screenshot-liveview.png) | ![实机截图：回放信息](images/z7ii-screenshot-playback.png) |

## 使用

1. 在**模块加载卡**根目录的 `EXTENSIONS` 文件夹中新建一个空文件 `SHOT.ON`，然后完整关机再开机。
2. 按住 **Fn1**，在 5 秒内按下 **AF-ON**。
3. 保存完成后屏幕显示约 1.5 秒的「截图已保存」提示。提示本身不会出现在截图里。

在菜单中按 Fn1 时，菜单会照常关闭，但截图保存的是关闭之前的菜单画面。松开 Fn1、超过 5 秒或先按 AF-ON 都会取消本次截图。按键原有功能不受影响。

删除 `SHOT.ON` 并重启即可停用；停用时不会安装截图任务，也不占用内存。

## 截图内容

| 画面 | 保存内容 |
| --- | --- |
| 菜单 | 完整菜单画面 |
| 照片实时取景 | 取景画面加上方的拍摄信息 |
| 回放 | 只保存信息文字和图标，不包含照片本身 |
| 拍摄、录像进行中 | 不截图 |

## 文件

每次截图保存两份：

- `EXTENSIONS/SHOTS/Z72Snnnn.BMP`：720×480 原始像素，与屏幕逐点一致。
- 当前 DCIM 文件夹中的 JPEG：使用相机自己的文件编号，可直接在机内回放中查看和放大。为保证回放清晰，主图为 2160×1440（每个屏幕像素放大 3 倍），并附带缩略图和两张 MPF 预览图。不会覆盖已有照片。

JPEG 保存失败时仍保留 BMP，提示会注明。截图只写入模块加载卡（XQD/CFexpress 为 A:，SD 为 B:），不会写入另一张卡。

`EXTENSIONS/SHOTS/SHOTnnnn.LOG` 每次尝试记录一行结果，便于排查问题；单个文件达到 64 KiB 后换新文件。

## 实机验证

2026-12-11 在 Z 7II（C 1.70，`1.70-r5` 宿主）上，从 XQD 卡加载验证：菜单、照片实时取景和回放信息截图均正确保存，方向正确，JPEG 在机内回放中清晰显示，提示文字正常。实时取景单次转换约 0.4 秒。同次启动内连续多次实时取景截图也已确认正常。尚未在 EVF 上单独验证。

## 实现说明

Fn1 的物理按键状态在菜单处理之前被观察到，此时冻结当前选中的 GUI 画布，因此菜单关闭后仍能保存菜单画面。实时取景在 Fn1 处理期间请求并等待一帧由相机持有的 Y/UV 画面（实机为 1024×682，pitch 1024），用 BT.601 转换并缩放到 720×480，再用 GUI 的 alpha 叠加。回放不读取照片图层，也不复用旧的取景帧。Fn1 返回原生按键处理前完成转换；若没有及时帧则回退 GUI。正常约需 0.4 秒，含一次重试的等待上限为 1.6 秒，计入 5 秒确认窗口。AF-ON 只确认保存，已有的 AF 就绪变化不会中止只读转换；曝光、录像及存储保护仍保留。

内存只有一次有界分配：GUI 快照和 RGB 缓存共用，JPEG 编码复用其剩余空间并按行流式写出。JPEG/Exif 编码复用 pixel_merge，DCF 编号和回放通知复用 pre_capture 的原生路径。曝光、录像和存储保护保持不变。

方法参考作者自己的原 Z7 截图功能（MIT）；地址、显示和 DCF 路径均来自本仓库的 Z 7II 代码，未复制尼康固件或图形资源。

---

## English

Save what is on the rear monitor straight to the card, for documentation, bug reports and comparing settings. Off by default.

| Menu | Live view | Playback |
| --- | --- | --- |
| ![Camera screenshot: Photo shooting menu](images/z7ii-screenshot-menu.png) | ![Camera screenshot: live view](images/z7ii-screenshot-liveview.png) | ![Camera screenshot: playback information](images/z7ii-screenshot-playback.png) |

### Use

1. On the **module-loading card**, create an empty file `SHOT.ON` in the `EXTENSIONS` folder, then fully power off and on.
2. Hold **Fn1**, then press **AF-ON** within 5 seconds.
3. A native "Screenshot saved" message appears for about 1.5 seconds after saving. The message is never part of the screenshot.

In a menu, Fn1 closes the menu as usual, but the screenshot keeps the menu as it was before it closed. Releasing Fn1, waiting more than 5 seconds, or pressing AF-ON first cancels the attempt. Normal button functions are unchanged.

Delete `SHOT.ON` and restart to disable. When disabled, no screenshot task is installed and no memory is used.

### What is captured

| Screen | Saved |
| --- | --- |
| Menus | The full menu |
| Photo live view | The live-view image with the shooting information on top |
| Playback | Information text and icons only, not the photo itself |
| While shooting or recording | Nothing |

### Files

Each screenshot is saved twice:

- `EXTENSIONS/SHOTS/Z72Snnnn.BMP`: the exact 720×480 screen pixels.
- A JPEG in the current DCIM folder, numbered by the camera's own file numbering, so it appears in in-camera playback and can be zoomed. For sharp playback the main image is 2160×1440 (each screen pixel tripled), with a thumbnail and two MPF previews. Existing photos are never overwritten.

If the JPEG fails, the BMP is kept and the message says so. Screenshots are written only to the module-loading card (A: for XQD/CFexpress, B: for SD).

`EXTENSIONS/SHOTS/SHOTnnnn.LOG` records one line per attempt for troubleshooting, starting a new file at 64 KiB.

### Camera verification

Verified on 2026-12-11 on a Z 7II (C 1.70, `1.70-r5` host) loading from XQD: menu, photo live-view and playback-information screenshots save correctly and upright, JPEGs display sharply in in-camera playback, and the message text renders. One live-view conversion takes about 0.4 s. Repeated live-view captures in the same session are also confirmed. Not separately verified in the EVF.

### Implementation notes

The physical Fn1 state is observed before menu handling, and the selected GUI canvas is frozen at that moment, so the menu can be saved after it closes. During Fn1 handling, one camera-owned Y/UV frame is requested and awaited (1024×682, pitch 1024 on the camera), converted with BT.601, scaled to 720×480 and composited under the GUI using its alpha. Playback does not read the photo plane or reuse an old live-view frame. Conversion finishes before returning this Fn1 packet to native key handling; a missing timely frame falls back to GUI. This normally takes about 0.4 s, with a 1.6 s wait cap including one retry, counted inside the 5-second confirmation window. AF-ON only confirms saving. AF-associated readiness changes do not abort the read-only conversion; exposure, movie and storage guards remain.

Memory is one bounded allocation shared by the GUI snapshot and RGB cache; JPEG encoding reuses its remaining space and streams rows to the file. JPEG/Exif encoding reuses pixel_merge, and DCF numbering and playback notification reuse pre_capture's native path. Exposure, movie and storage guards are unchanged.

The approach follows the author's own original-Z7 screenshot feature (MIT). Addresses and display/DCF paths come from this repository's Z 7II code; no Nikon firmware or graphics assets were copied.
