# 草稿：Z 7II 星光视图（照片取景）

以 v0.33.0 `3fa532f` 为基底，与 `native-menus` 独立。
新增「设定菜单 → 星光视图」原生 ON/OFF 子菜单，默认 OFF，使用现有设置 SDK 保存至 `EXTENSIONS/STARLITE.CFG`。
在受支持的照片取景颜色上传中应用约 +2 EV 暗部提亮曲线；不改变模拟增益、曝光参数或帧率。

选择设定菜单是为了沿用上游现有显示功能的菜单 SDK。
原 Z7 的 d9 使用不同固件的自定义设定表，本次不猜测 C 1.70 的 d9 地址，也不重排 d 组。
提供英文、简体和繁体中文标签。

使用 Flexible Color 已记录的 C 1.70 共享颜色发布入口和 RGB 布局，未读取或下载原厂固件。
新增单一发布服务，避免星光与 Flexible Color 同时占用入口；也覆盖 Flexible Color 预设切换的直接 RGB 快速路径。
输出使用独立缓冲区，保持输入表和第 66 个填充节点不变。
拍摄目标、录像、异常指针和不支持的布局均原样转发。
即使没有 NP3 文件，星光也可独立安装；不因此启用 Flexible Color 的拍摄策略。

来源：tylermcm 的 MIT `WonderLanternZ7/z7-native-modules/plugins/lv_boost.h` 曲线与插值方法。
这是独立 Z 7II 移植，未复制 Z7 固件地址、任务代码、尼康字节或其他许可证的代码。
完整地址依据见 [starlight-view.md](starlight-view.md)。

验证：

- 主模块、网络辅助模块及副 E6 模块编译成功（LLVM 20.1.2，原构建参数）。
- 主模块 658,464 字节，BSS 5,886,192 字节；副模块 74,324 字节，BSS 384,128 字节。
- 13 项合成 ARM 测试通过，覆盖布局、曲线、隔离、保存失败、刷新、入口检查及共享转发。
- 上游 Rust 测试 3 项通过，1 项依赖原厂固件的集成测试保持忽略。

尚未验证 Z 7II 相机行为、LCD/EVF 外观、真实缓存/双核时序、完整 NP3 场景或输出文件。
仓库无菜单/ISP 模拟器，因此没有新截图。测试中的原生边界由夹具提供。
没有升级包构建、存储卡或相机操作。本文件仅为本地草稿，未发布。

---

# Draft: Starlight view for Z 7II photo live view

Based directly on v0.33.0 `3fa532f`, independently of `native-menus`.
Add **Setup Menu → Starlight view (photo Lv)** with native ON/OFF controls,
English/Simplified/Traditional Chinese labels, default OFF, and persistence via
the existing settings SDK (`EXTENSIONS/STARLITE.CFG`). Lift shadows by about
2 EV on supported photo-live color publications without changing analog gain,
exposure or frame rate. Queue a re-notification of the existing Picture Control
values after a switch change.

Menu placement follows the upstream Setup-row SDK used by display extensions.
The original Z7's d9 mapping is firmware-specific; no C 1.70 Custom Settings
address or group renumbering is inferred. Group-d placement can be reviewed
separately.

Use the C 1.70 publisher/handle/table bindings already documented in Flexible
Color. A shared SDK service owns the entry once, runs Flexible Color first and
applies Starlight as the final filter under a mutex through native completion.
Include its direct RGB preset-switch path and allow standalone operation without
NP3 profiles. Preserve source tables, metadata and padding; pass through capture,
movie, malformed and unsupported layouts. Starlight does not enable Flexible
Color's capture policy/hooks by itself.

Port only tylermcm's MIT mathematical shoulder curve/interpolation from
`WonderLanternZ7/z7-native-modules/plugins/lv_boost.h`. No original-Z7 addresses,
worker bytes, Nikon firmware data or differently licensed code are copied.
The [binding table and design](starlight-view.md) identify all reused source paths.

Validation: master/network auxiliary/slave build with LLVM 20.1.2 and the existing
build flags. Master **658,464 bytes / 5,886,192 BSS**; slave **74,324 / 384,128**.
All **13 new compiled-ARM synthetic tests pass**. Upstream Rust: **3 pass, 1
firmware-dependent integration test ignored**.

No stock image was opened/downloaded, no update package built, and no card or
camera operated. There is no menu/ISP emulator here, so no new screenshot.
Real LCD/EVF rendering, queue refresh timing, cache/dual-core behavior, full NP3
compatibility, output files and recovery remain unverified. The tests supply the
native boundaries; original-Z7 camera results do not establish Z 7II behavior.
