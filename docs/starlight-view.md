# 星光视图 / Starlight view (photo Lv)

简体中文 | [English](#english)

**实验性移植，仅离线编译和合成测试通过，未在 Z 7II 相机上验证。**
本分支从上游 v0.33.0 `3fa532f` 创建，不包含 `native-menus` 的改动。

## 功能与菜单

「设定菜单 → 星光视图」提供 ON/OFF，默认 OFF。
ON 时，在受支持的照片取景颜色上传中使用约 +2 EV 的暗部提亮曲线，高光平滑过渡至原有白点。
这沿用原 Z7 的 Starlight 方法：调整显示色调曲线，不增加传感器模拟增益、不改变曝光参数或取景帧率。
噪声可能更明显；不会凭空恢复未采集到的暗部信息。

本次沿用上游新增显示功能使用的设定菜单行和原厂 ON/OFF 子菜单。
原 Z7 的 d9 依赖 C 3.80 自定义设定表的独立映射，不能直接套用到 C 1.70。
本分支不重排 d 组、不猜测 Z 7II 的 d9 表地址；后续可单独讨论原生 d 组位置。
英文标签为 `Starlight view (photo Lv)`，并提供简体、繁体中文。

设置通过现有 SDK 保存为模块加载卡上的 `EXTENSIONS/STARLITE.CFG`，保留其 TMP/BAK 校验与恢复策略。
缺失、损坏或不支持的值按 OFF 处理；保存失败不改变当前开关。
修改后，在照片取景就绪时向原生队列重新通知当前优化校准值，请求刷新颜色表。
效果在原生上传发生时切换，并非直接写显示缓冲区。

## 原厂路径与隔离

没有移植 Z7 的上传任务地址或复制其固件代码。
Z 7II 现有 Flexible Color 实现已记录共享颜色发布入口、目标句柄、矩阵及 RGB 表结构。
新增 SDK 服务统一拥有该入口；Flexible Color 先生成自己的颜色表，星光滤镜最后处理取景 RGB 表。
Flexible Color 在预设间切换时直接调用 RGB 上传的快速路径也经过同一滤镜。
即使没有 NP3 文件，星光功能仍可独立安装发布钩子。

只处理照片模式下已识别的取景目标与完整的 65 节点 RGB 布局。
支持原生矩阵选择器 0/1 对应的两组交替表；保留第 66 个填充节点。
拍摄目标、录像模式、129 节点拆分布局、异常指针及超出 0–4095 的节点均原样转发。
原厂输入表不写入；输出缓冲区由互斥锁保护至同步原生调用返回，避免重复叠加提亮。

入口采用上游已有的操作码、后继指令、代码哈希与双核补丁服务检查。
忙时等待后续取景更新重试；入口不匹配时不启用提亮。菜单中的 ON 表示保存的请求，不能代替钩子安装或画面验证。
没有新增 AF、IBIS、拍摄路由或曝光预览属性写入。

## 验证范围

- Python 3.12.14、现有本地 Zig 工具链的 LLVM 20.1.2，使用 `extensions/build_modules.py` 原编译参数构建主模块、网络辅助模块和副 E6 模块。
- 主模块：658,464 字节，BSS 5,886,192 字节；副模块：74,324 字节，BSS 384,128 字节。
- `tools/test_starlight_view.py`：13 项通过。执行已编译 ARM 代码，使用合成 RAM、合成哈希字节及提供的原生边界，不加载尼康固件。
- 上游 Rust 测试：3 项通过；依赖 `Z7II_STOCK_FIRMWARE` 的 1 项测试保持忽略。
- 本仓库仅有副处理器加载器 QEMU 测试，没有 Z 7II 菜单/ISP 显示模拟器，未生成本分支截图。

测试覆盖两个 65 节点布局、曲线插值、填充节点、输入表不变、重复上传、OFF 恢复、照片/录像隔离、原生返回错误、设置失败、队列重试、入口拒绝和共享入口。
互斥锁、队列、文件 SDK、双核补丁事务及最终 ISP 调用由测试提供；未验证真实缓存一致性、双核时序、完整 NP3 场景、LCD/EVF 外观、开关响应、实拍文件或故障恢复。
原 Z7 的 `fcdc6e46` 相机结果仅为参考，不能作为 Z 7II 证据。

**实机验证（2026-12-11）：** 在 Z 7II（C 1.70，`1.70-r5` 宿主由源码构建，SHA-256 与上游公布值一致）上，从 CFexpress 卡加载本分支主模块（SHA-256 `3c12bbd4ebc422f597ba736b60bdda78ecebca73c1eeb76b12a16d3b7aa2abdc`）。设定菜单显示「星光视图」，开启后暗光照片取景明显提亮，功能正常。NP3 组合、双核时序和故障恢复未单独测试。
没有下载或读取原厂固件、生成升级包、访问存储卡或操作相机。

## English

Experimental Z 7II C 1.70 port, built from `3fa532f` independently of stage 1.
**Setup Menu → Starlight view (photo Lv)** is OFF by default. The saved switch
requests a shadow lift on supported photo live-view color publications. It uses
the original Z7's MIT shoulder curve, approximately +2 EV near black, preserving
the white endpoint. It changes tone rendering, not analog gain, exposure or frame
rate. Dark-scene noise remains visible.

The upstream Setup-row/ON-OFF-page SDK is used, as for its existing display
extensions. No Custom Settings d9 address or group renumbering is inferred from
the Z7. A future group-d placement change can be reviewed separately.
English, Simplified Chinese and Traditional Chinese labels are provided; font
coverage and visual fit have not been rendered on a Z 7II.

`EXTENSIONS/STARLITE.CFG` uses the existing settings SDK's validated records,
temporary file and backup. Invalid/missing settings default OFF; a failed save
keeps the current value. On the next ready photo-live GUI update, unchanged
Picture Control values are re-notified through the existing native queue. The
effect changes when the native color publication occurs.

### Binding evidence, without a stock image

The source of truth below is **upstream commit `3fa532f`**, especially
`extensions/plugins/flexible_color/render.c`, `flexible_style_tables.h`,
`extensions/sdk/display/display_state.h` and `extensions/sdk/core/inline_call.c`.
For example, inspect `git show 3fa532f:extensions/plugins/flexible_color/render.c`.
These are source-established C 1.70 bindings, not an independent firmware audit.

| Original Z7 dependency | Z 7II path used here | Existing source evidence |
| --- | --- | --- |
| Worker A `0x100D6130`, slot `0xA1D87FFC` | Shared publisher entry `0x102E49FE` / Thumb `0x102E49FF` | `cloud_publish_site`, described as serving both workers and running-update helpers |
| Uploader `0x100D59C7` | Publisher continuation `0x102E4A03`; direct RGB upload `0x102E56C9` | Original `cloud_publish_original` replay and `cloud_publish_live` |
| Copied span `0x100D6024`, length `0x310`, entry `+0x10C`, 11 branch relocations and hash `0xD20BE832` | No worker body is copied. Existing entry guard: original `0x41F0E92D`, continuation `0x4604460D`, island `0x100FFFC8`; FNV `0x4E0C5884` over 1,372 bytes | `cloud_publish_site`, `cloud_pipeline_prepare`, `inline_call.c` |
| Live handle cell `0xA180B698` | Live `*(0xB18095C8)`, capture `*(0xB18095CC)`; handle byte `+4` | `CLOUD_PUBLISH_TARGETS`, `cloud_publish_target`, `cloud_publish`, `cloud_publish_live` |
| Photo-mode byte `0xA201D510` | Word `0xB25519B8` plus app byte `0xB2018820`, excluding modes 5–7 | `cloud_photo_mode`; `display_state.h` photo gate |
| Root 53 words, matrix `root[21]`, RGB pointers `root[25]`, matrix selector `+0x3A`, six pointers, 65 nodes plus padding | Same documented C 1.70 layout; masks `0x15` / `0x2A` for selector 0 / 1 | `z72_style_state`, `z72_style_prepare`, `Z72_STYLE_RGB_BYTES` |
| Z7 cache calls at `0x101E9F39` / `0x101E9F77` and private copied-code cache invalidation | No copied worker or DMA-side cache primitive is ported. Native publishers consume private RAM tables using the same synchronous contract as Flexible Color. Code patch cache handling stays in `inline_call.c` | `z72_style_prepare` transaction lifetime comment; existing publisher calls; `inline_call.c` |
| Starlight's saved-file open/read/write/close addresses | Existing `extension_settings_select` / `extension_settings_save` | `extensions/sdk/settings/extension_settings.c` |
| Z7 Custom Settings row/label/page addresses | Existing Setup row, `setup_switch_prepare`, native ON/OFF images `0xD2` / `0xD1` | `menu.h`, `setup_switch.h`, existing display-plugin `menu.c` patterns |
| d8 `0xA24F1828`, a11 `0xA24F17B8`, probe clock/log writes and alternating-upload counters | Diagnostic-only Z7 dependencies omitted. No corresponding Z 7II property is read or written | Not required for the steady ON/OFF transform |

The new shared service reuses the already documented mutex API:
initialize `0x103D58D1`, lock `0x103D5919`, unlock `0x103D58FB`, with the existing
140-byte and 58-byte guard hashes `0x555F2EDD` and `0x3099B367`.
GUI readiness uses the same menu/playback/controller predicates as
`cloud_photo_live_ready`. Refresh uses the existing `cloud_restore_selection`
queue API (`0x101010DF`, `0x10101001`, `0x10100EE1`), current base at
`0xB2551958`, and property getter `0x1061D413` for notification `0x1684`;
base notification is `0x1677`. No new numerical binding was guessed.

**No required address lookup remains for this selected publisher path.** The
original Z7 worker relocation itself remains unmapped and is not installed. If
that alternative were pursued, its C 1.70 worker slot, complete copied span,
literal pools, every call/tail-branch target and integrity hash would first need
separate lookup. Nothing here treats a similar numerical address as a port.

### Composition and lifetime

`color_publisher.c` owns the one entry hook and its native prologue replay.
Flexible Color registers as the processor and forwards its composed transaction
to this service. Starlight is the final filter, serialized through native
completion. Without NP3 profiles, the service forwards directly through that
filter. The existing Flexible Color capture-policy changes are not enabled by
Starlight; its independent hook installation does not install capture hooks.

The direct preset-switch RGB path supplies an aligned copy of its cached native
matrix to the same filter. CPXS tables, matrix, root metadata, native inputs and
the padding node are retained. Capture handles and movie mode pass through.
Malformed/unsupported RGB layouts pass through rather than guessing a format.
Repeated publications start from the unmodified input, preventing accumulation.

The filter is stateless apart from its protected scratch buffers. New serialization
and the shared publisher refactor still need real-system validation. Native cache
and synchronous-consumption behavior are inherited from the existing source
contract; the synthetic tests cannot establish their hardware correctness.
Preflight only checks source fingerprints. The native mutex is created at
resident hook installation, so a later startup refusal cannot strand a resource
inside a discarded module image; invalid mutex initialization refuses the hook.

### Reproduce the fast checks

```powershell
python -B extensions/build_modules.py --output artifacts/starlight-view/Z72APP.BIN --slave-output artifacts/starlight-view/Z72SLV.BIN
python -B -m unittest discover -s tools -p test_starlight_view.py -v
cargo test --locked --manifest-path tools/build-master/Cargo.toml
```

The Python test needs Unicorn. A local Zig toolchain can be selected with
`Z72_TEST_ZIG` for that test. On this laptop, a private launcher selected Zig's
LLVM 20.1.2 `clang` and `ld.lld` drivers plus their bundled C headers for the
unchanged module-build flags. Python was 3.12.14. Master: **658,464 bytes**, BSS
**5,886,192**; slave: **74,324 bytes**, BSS **384,128**. The cumulative build also
compiles the network auxiliary image and validates module size/relocations.

All **13 new tests pass**. Upstream Rust: **3 pass, 1 stock-firmware integration
test ignored**. The tests execute compiled plugin/menu/shared-publisher ARM code
with synthetic tables and supplied settings, mutex, patch, queue and ISP
boundaries. They do not run Nikon instructions or prove dual-core exclusion.
Private binaries, hashes and logs are under `artifacts/starlight-view/`; the
refreshed Graphify graph remains locally ignored under `graphify-out/`.

There is no Z 7II menu/ISP renderer in this repository; its QEMU harness tests
only the slave loader. No screenshot or visual parity claim is supplied.
Unverified: LCD and EVF brightness/font coverage, actual queue refresh timing,
real cache behavior, NP3 combinations, photo/video output integrity, hardware
performance and recovery. The original-Z7 `fcdc6e46` camera result establishes
none of these on a Z 7II.

**Camera check (2026-12-11):** on a Z 7II (C 1.70, `1.70-r5` host built from
source, SHA-256 matching upstream's published value), this branch's master module
(SHA-256 `3c12bbd4ebc422f597ba736b60bdda78ecebca73c1eeb76b12a16d3b7aa2abdc`) loaded
from CFexpress. The Setup row appears and ON visibly brightens dim photo live
view. NP3 combinations, dual-core timing and recovery were not tested separately.

Provenance: only the mathematical curve/interpolation approach from tylermcm's
MIT `WonderLanternZ7/z7-native-modules/plugins/lv_boost.h` is ported. The
`--starlight` / `--lv-boost` builder, checkpoint files, `starlight_menu.h`,
`STARLIGHT_VIEW_TEST.md` and release notes were read-only references. Z7-specific
addresses, worker bytes and logging were not copied. Existing MIT and font
licenses remain in place; this is independent fork work.
