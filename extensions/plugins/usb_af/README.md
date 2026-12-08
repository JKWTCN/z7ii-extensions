# USB 外接识别

照片 AF-S 和 AF-C 提供「宽区域 AF（外接）」和「自动区域 AF（外接）」。两个模式沿用照片拍摄菜单、i 菜单、波轮和 f2 快捷切换。C1／C2 可将主体设为「外接识别」。Android 客户端通过 USB OTG 本地识鸟，相机使用返回的候选框对焦。[ZBridge v1.0](https://github.com/JKWTCN/ZBridge/releases/tag/v1.0)

[主体 AF SDK](../../sdk/core/subject_af.c)管理原厂 AF 候选回调、显示订阅和取景快照。[ptp.c](ptp.c)持有 USB 命令回调、PTP v2 传输缓冲及外接结果。与帧号、对焦模式或当前区域不符的结果会被拒绝，断开会话或超时后停止使用旧目标。PTP v2 的回传状态和候选计数供现有客户端读取。

[areas.c](areas.c)管理区域入口、USB 插头图标分配及载入卡的 `EXTENSIONS/USBAF.CFG`。C1／C2 的尺寸及主体设置由自定义宽区域 AF 保存到 `WIDEAF.CFG`，f2 绑定由 AF 区域快捷切换保存到 `AFAREA.CFG`。

2026-12-08，用户确认 USB 图标和外接识别通过 Z 7II 实机验证。
