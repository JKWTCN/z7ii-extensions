//! Shared screen definitions for the native renderers.
use crate::{
    app::{Action, App, Form, Language, TOOLS, Tool},
    card,
    jobs::Video,
    pixelshift::Algorithm,
};
use serde::Serialize;

#[derive(Serialize)]
pub struct View {
    pub tabs: Vec<Tab>,
    pub selected: usize,
    pub heading: &'static str,
    pub summary: &'static str,
    pub rows: Vec<Row>,
    pub buttons: Vec<Button>,
    pub status: String,
    pub log: String,
    pub failed: bool,
    pub result: Option<String>,
    pub review: Option<Review>,
    pub quit_warning: &'static str,
    pub tools_menu: &'static str,
}

#[derive(Serialize)]
pub struct Review {
    pub title: String,
    pub message: String,
    pub cancel: &'static str,
    pub confirm: &'static str,
}

#[derive(Serialize)]
pub struct Tab {
    pub title: &'static str,
    pub symbol: &'static str,
    pub busy: bool,
}

#[derive(Serialize, Clone)]
pub struct Picker {
    pub folder: bool,
    pub multiple: bool,
    pub extensions: Vec<&'static str>,
    pub title: &'static str,
}

#[derive(Serialize, Clone)]
pub struct Button {
    pub action: Action,
    pub label: &'static str,
    pub enabled: bool,
    pub primary: bool,
    pub picker: Option<Picker>,
}

impl Button {
    fn new(action: Action, label: &'static str) -> Self {
        Self {
            action,
            label,
            enabled: true,
            primary: false,
            picker: None,
        }
    }

    fn files(mut self, multiple: bool, extensions: Vec<&'static str>) -> Self {
        self.picker = Some(Picker {
            folder: false,
            title: self.label,
            multiple,
            extensions,
        });
        self
    }

    fn folder(mut self, title: &'static str) -> Self {
        self.picker = Some(Picker {
            folder: true,
            title,
            multiple: false,
            extensions: vec![],
        });
        self
    }

    fn enabled(mut self, enabled: bool) -> Self {
        self.enabled = enabled;
        self
    }
    fn primary(mut self) -> Self {
        self.primary = true;
        self
    }
}

#[derive(Serialize)]
#[serde(tag = "kind")]
pub enum Row {
    Files {
        label: String,
        detail: String,
        buttons: Vec<Button>,
    },
    Folder {
        label: &'static str,
        value: String,
        button: Button,
    },
    Field {
        action: Action,
        label: &'static str,
        value: String,
        suffix: String,
    },
    Choice {
        action: Action,
        label: &'static str,
        options: Vec<String>,
        selected: usize,
        segmented: bool,
    },
    Toggle {
        action: Action,
        label: &'static str,
        checked: bool,
        enabled: bool,
    },
    Note {
        label: String,
        warning: bool,
    },
}

fn note(text: impl Into<String>) -> Row {
    Row::Note {
        label: text.into(),
        warning: false,
    }
}

struct Page {
    title: &'static str,
    symbol: &'static str,
    heading: &'static str,
    summary: &'static str,
    drop: &'static str,
    run: &'static str,
}

impl Tool {
    fn page(self, lang: Language) -> Page {
        let t = |a, b| lang.t(a, b);
        match self {
            Self::Host => Page {
                title: t("Camera Update", "相机更新"),
                symbol: "cpu",
                heading: t("Update your Nikon Z 7II", "更新尼康 Z 7II"),
                summary: t(
                    "Check Setup Menu → Custom firmware version. Start with the host for a first install. Already on 1.70-r5? Skip to Card modules.",
                    "请在相机的「设定菜单 → 自定义固件版本」中查看宿主版本。首次安装请先生成宿主固件。已有 1.70-r5 时，可直接选择「卡上模块」。",
                ),
                drop: t(
                    "Drop Z7_2_0170.bin here",
                    "将原厂固件 Z7_2_0170.bin 拖到这里",
                ),
                run: t("Build Host Firmware", "生成宿主固件"),
            },
            Self::Lut => Page {
                title: t("Photo LUT", "照片 LUT"),
                symbol: "cube",
                heading: t("Convert a photo LUT", "转换照片 LUT"),
                summary: t(
                    "Convert a 2–65 point SDR 3D Cube at full strength. Copy both output files to LUT/ on the module card.",
                    "按 100% 强度转换边长为 2–65 的 SDR 3D Cube。请将生成的两个文件一起复制到模块卡的 LUT 文件夹。",
                ),
                drop: t("Drop a .cube file here", "将 .cube 文件拖到这里"),
                run: t("Create LUT Pair", "生成 LUT 文件组"),
            },
            Self::Merge => Page {
                title: t("Parsek NEFX", "Parsek 合成"),
                symbol: "square.stack.3d.up",
                heading: t("Merge pixel-shift photos", "合成像素变化照片"),
                summary: t(
                    "Merge 4, 8, 16 or 32 full-size 14-bit FX NEFs. Use Calculate Only to measure alignment for 2–32 frames without writing a file.",
                    "合成 4、8、16 或 32 张全尺寸 14 位 FX 格式 NEF 原片。「仅计算配准」可检查 2–32 张原片的对齐情况，不写入文件。",
                ),
                drop: t("Drop .NEF files here", "将多张 .NEF 原片拖到这里"),
                run: t("Merge NEFX", "合成 NEFX"),
            },
            Self::PixelShift => Page {
                title: t("Pixel Shift", "像素偏移"),
                symbol: "square.grid.2x2",
                heading: t(
                    "Merge pixel-shift photos into a DNG",
                    "将像素偏移照片合成为 DNG",
                ),
                summary: t(
                    "Choose 2–32 full-size 14-bit FX NEFs from one Z 7II burst. Keep the same exposure and lens. Each selection is sorted by file name.",
                    "请选择 Z 7II 同一组连拍的 2–32 张全尺寸 14 位 FX 格式 NEF 原片。曝光和镜头须一致，每次添加的文件会按文件名排序。",
                ),
                drop: t(
                    "Drop .NEF files or a burst folder here",
                    "将 .NEF 原片或连拍文件夹拖到这里",
                ),
                run: t("Merge DNG", "合成 DNG"),
            },
            Self::Video => Page {
                title: t("CinemaDNG", "CinemaDNG 导出"),
                symbol: "film",
                heading: t("Export RAW video", "导出 RAW 视频"),
                summary: t(
                    "Select the first .ZRV for the whole recording or a numbered segment for one part. Audio is exported when available.",
                    "选择首段 .ZRV 文件可导出整段录制内容。选择带编号的分段文件可单独导出该段。如有音频，将一并导出。",
                ),
                drop: t(
                    "Drop a .ZRV or numbered segment here",
                    "将 .ZRV 文件或带编号的分段文件拖到这里",
                ),
                run: t("Export CinemaDNG", "导出 CinemaDNG"),
            },
            Self::Repair => Page {
                title: t("NEFX Repair", "NEFX 修复"),
                symbol: "wrench.and.screwdriver",
                heading: t("Repair legacy NEFX files", "修复旧版 NEFX 文件"),
                summary: t(
                    "Fix the compression tag in older NX Studio merges. Each affected file gets a new _NX_compatible.NEFX copy alongside the original.",
                    "修复旧版 NX Studio 合成文件的压缩标记。程序会在原文件旁生成以 _NX_compatible.NEFX 结尾的副本，保留原文件。",
                ),
                drop: t(
                    "Drop .NEFX files or folders here",
                    "将 .NEFX 文件或文件夹拖到这里",
                ),
                run: t("Check and Repair", "检查并修复"),
            },
        }
    }
}

fn input(f: &Form, page: &Page, lang: Language) -> Row {
    let t = |a, b| lang.t(a, b);
    let mut buttons = Vec::new();
    if !f.files.is_empty() {
        buttons.push(Button::new(Action::Clear, t("Clear", "清除")));
    }
    if matches!(f.tool, Tool::Repair | Tool::PixelShift) {
        buttons.push(
            Button::new(Action::Input, t("Add Folder…", "添加文件夹…"))
                .folder(t("Add Folder", "添加文件夹")),
        );
    }
    let extensions = if f.tool == Tool::Video {
        vec![]
    } else {
        vec![f.tool.extension()]
    };
    let choose = if f.tool.multiple() && !f.files.is_empty() {
        t("Add Files…", "添加文件…")
    } else {
        t("Choose…", "选择…")
    };
    buttons.push(Button::new(Action::Input, choose).files(f.tool.multiple(), extensions));
    let (label, detail) = match f.files.as_slice() {
        [] => (page.drop.into(), String::new()),
        [one] => (
            one.file_name()
                .unwrap_or(one.as_os_str())
                .to_string_lossy()
                .into_owned(),
            one.parent().unwrap_or(one).display().to_string(),
        ),
        many => (
            format!("{} {}", many.len(), t("items selected", "项已选择")),
            many.iter()
                .map(|p| p.display().to_string())
                .collect::<Vec<_>>()
                .join(", "),
        ),
    };
    Row::Files {
        label,
        detail,
        buttons,
    }
}

fn output(rows: &mut Vec<Row>, f: &Form, lang: Language) {
    let t = |a, b| lang.t(a, b);
    rows.push(Row::Folder {
        label: t("Output", "输出"),
        value: f
            .folder
            .as_ref()
            .map(|p| p.display().to_string())
            .unwrap_or_else(|| t("Select a destination folder", "请选择输出文件夹").into()),
        button: Button::new(Action::Folder, t("Choose Folder…", "选择文件夹…"))
            .folder(t("Choose Folder", "选择文件夹")),
    });
    if matches!(f.tool, Tool::Lut | Tool::Merge | Tool::PixelShift) {
        rows.push(Row::Field {
            action: Action::Name,
            label: t("File name", "文件名"),
            value: f.name.clone(),
            suffix: match f.tool {
                Tool::Lut => ".LUT  +  .Y3D",
                Tool::PixelShift => ".DNG",
                _ => ".NEFX",
            }
            .into(),
        });
    }
    if f.tool == Tool::Lut {
        rows.push(note(t(
            "Use 1–19 letters (A–Z, a–z), digits, spaces, hyphens or underscores.",
            "名称长度为 1–19 个字符，仅限英文字母、数字、空格、短横线和下划线。",
        )));
    }
}

fn pixel_options(rows: &mut Vec<Row>, f: &Form, lang: Language) {
    let t = |a, b| lang.t(a, b);
    let p = &f.pixel;
    rows.push(Row::Choice {
        action: Action::Algorithm,
        label: t("Algorithm", "合成算法"),
        selected: p.algorithm as usize,
        options: Algorithm::ALL
            .map(|algorithm| {
                match algorithm {
                    Algorithm::Adaptive => t("Adaptive", "自适应"),
                    Algorithm::Fast => t("Fast", "快速"),
                    Algorithm::Handheld => t("Handheld", "手持"),
                    Algorithm::Legacy => t("Legacy", "传统"),
                    Algorithm::Reference => t("Reference", "参考算法"),
                }
                .to_owned()
            })
            .into(),
        segmented: false,
    });
    if p.algorithm == Algorithm::Legacy {
        rows.push(note(t(
            "Legacy uses the first frame and automatic scale. Select 4, 8, 16 or 32 NEFs.",
            "传统模式使用首张原片作为参考，自动选择倍率。请选择 4、8、16 或 32 张 NEF 原片。",
        )));
        return;
    }
    rows.push(Row::Choice {
        action: Action::Scale,
        label: t("Output scale", "输出倍率"),
        selected: p.scale,
        options: vec![
            t(
                "Auto (2× for 16 or more frames)",
                "自动（16 张及以上为 2×）",
            )
            .into(),
            "1×".into(),
            "2×".into(),
        ],
        segmented: false,
    });
    if p.algorithm.compensation() {
        rows.push(Row::Choice {
            action: Action::Compensation,
            label: t("Motion correction", "运动补偿"),
            selected: p.compensation,
            options: vec![
                t("Default", "默认").into(),
                t("On", "开启").into(),
                t("Off", "关闭").into(),
            ],
            segmented: false,
        });
    }
    if p.supports_local_motion() {
        rows.push(Row::Toggle {
            action: Action::LocalMotion,
            label: t("Search for local motion (slower)", "搜索局部运动（较慢）"),
            checked: p.local_motion,
            enabled: true,
        });
    }
}

fn video_options(rows: &mut Vec<Row>, f: &Form, clip: &Video, lang: Language) {
    let t = |a, b| lang.t(a, b);
    let info = clip.info;
    let audio = match info.audio {
        Some(track) if track.status == 0 => t("Stereo PCM", "立体声 PCM"),
        Some(track) if track.has_samples() => t("Partial PCM", "部分 PCM 音频"),
        _ => t("No audio", "无音频"),
    };
    let segments = if clip.parts == 1 {
        "segment"
    } else {
        "segments"
    };
    let mut summary = format!(
        "{} × {}  ·  {:.2} fps  ·  {} {} ({:.2} s)  ·  {audio}  ·  {} {}",
        info.width,
        info.height,
        info.fps(),
        info.frames,
        t("frames", "帧"),
        f64::from(info.frames) / info.fps(),
        clip.parts,
        t(segments, "个分段")
    );
    if clip.has_report() {
        summary += &format!("  ·  {} {}", info.dropped_frames, t("timeouts", "帧超时"));
    }
    rows.push(note(summary));
    if !matches!(info.end, Some(1 | 2 | 7)) {
        rows.push(Row::Note {
            label: t(
                "Recording interrupted. Only complete frames can be recovered.",
                "录制中断，只能恢复完整帧。",
            )
            .into(),
            warning: true,
        });
    }
    rows.push(Row::Field {
        action: Action::Black,
        label: t("Black level", "黑电平"),
        value: f.black.clone(),
        suffix: info
            .black_level
            .map(|v| format!("{} {v}", t("Recorded", "记录值")))
            .unwrap_or_else(|| t("Estimated 256", "估算值 256").into()),
    });
    if info.dropped_frames > 0 {
        let default = if info.prefer_black {
            t("Camera setting (black)", "按相机设置（插入黑帧）")
        } else {
            t("Camera setting (previous)", "按相机设置（重复上一帧）")
        };
        rows.push(Row::Choice {
            action: Action::Missing,
            label: t("Timeout frames", "超时帧处理"),
            selected: f.missing,
            options: vec![
                default.into(),
                t("Repeat previous frame", "重复上一帧").into(),
                t("Insert black frame", "插入黑帧").into(),
            ],
            segmented: false,
        });
    }
    if clip.supports_movie {
        rows.push(Row::Folder {
            label: t("Video", "同期视频"),
            value: clip
                .movie
                .as_ref()
                .map(|(path, ..)| path.display().to_string())
                .unwrap_or_else(|| t("Optional MOV or MP4", "可选 MOV 或 MP4").into()),
            button: Button::new(Action::Movie, t("Choose Video…", "选择视频…"))
                .files(false, vec!["mov", "mp4"]),
        });
        if let Some((_, frames, counts)) = &clip.movie {
            rows.push(Row::Toggle {
                action: Action::Sync,
                label: t("Sync to MOV or MP4", "与 MOV 或 MP4 同步"),
                checked: f.sync,
                enabled: true,
            });
            if f.sync {
                rows.push(note(format!(
                    "{frames} {}  ·  {} {}  ·  {} {}  ·  {} {}",
                    t("frames", "帧"),
                    counts.timeout,
                    t("timeouts", "帧超时"),
                    counts.sync,
                    t("sync frames", "个同步帧"),
                    counts.unknown,
                    t("unclassified", "帧未分类")
                )));
            }
        }
    }
}

fn review(plan: &card::Plan, lang: Language) -> Review {
    let t = |a, b| lang.t(a, b);
    let host = plan.names == [card::HOST];
    let version = if host {
        t("host 1.70-r5", "宿主固件 1.70-r5")
    } else {
        card::version()
    };
    let dir = plan.directory.display();
    let mut message = format!(
        "{dir}\n\n{} {}",
        t("Write", "将写入"),
        plan.names.join(", ")
    );
    if !plan.previous.is_empty() {
        message += &format!(
            "\n\n{} {}",
            t(
                "Move these files to a new backup folder on this card first.",
                "先将以下文件移入卡上的新备份文件夹。"
            ),
            plan.previous.join(", ")
        );
    }
    message += "\n\n";
    message += if host {
        t(
            "Modified firmware can brick a Z 7II. The update starts only when confirmed in the camera menu.",
            "刷入修改版固件可能导致 Z 7II 变砖。只有在相机菜单中确认后，才会开始升级。",
        )
    } else {
        t(
            "Use only with a Z 7II running host 1.70-r5.",
            "仅适用于已安装 1.70-r5 宿主的 Z 7II。",
        )
    };
    Review {
        title: format!("{} {version}?", t("Copy to card", "复制到存储卡")),
        message,
        cancel: t("Cancel", "取消"),
        confirm: t("Copy to Card", "复制到存储卡"),
    }
}

impl App {
    pub fn view(&self) -> View {
        use Action::*;
        let lang = self.lang;
        let t = |a, b| lang.t(a, b);
        let s = &self.sessions[self.selected];
        let f = &s.form;
        let page = f.tool.page(lang);
        let mut rows = Vec::new();
        let mut buttons = Vec::new();
        if f.tool == Tool::Host {
            rows.push(Row::Choice {
                action: Step,
                label: t("Update step", "更新步骤"),
                selected: usize::from(f.modules),
                segmented: true,
                options: vec![
                    t(
                        "1   Host firmware   ·   1.70-r5",
                        "1   宿主固件   ·   1.70-r5",
                    )
                    .into(),
                    format!(
                        "{}   ·   {}",
                        t("2   Card modules", "2   卡上模块"),
                        card::version()
                    ),
                ],
            });
        }
        if f.modules {
            rows.push(note(t(
                "Requires host firmware 1.70-r5. Move the firmware update file off the card first.",
                "需要 1.70-r5 宿主固件。请先将固件升级文件移出存储卡。",
            )));
            rows.push(note(t(
                "Main              Z72APP.BIN + Z72MAIN.BIN\nCompanion     Z72SLV.BIN + Z72SMAIN.BIN",
                "主模块     Z72APP.BIN + Z72MAIN.BIN\n副模块     Z72SLV.BIN + Z72SMAIN.BIN",
            )));
            rows.push(Row::Toggle {
                action: Calibration,
                label: t(
                    "Include Flexible Color calibration (Z72NPCAL.BIN)",
                    "一并复制灵活颜色校准文件 (Z72NPCAL.BIN)",
                ),
                checked: f.calibration,
                enabled: true,
            });
            rows.push(note(t("Copy all four BIN files to the root of the same card. Eject it, insert it with the camera off and check Custom firmware version. SD takes priority if both cards contain modules.",
                "请将四个 BIN 文件复制到同一张卡的根目录。推出存储卡，关机插卡，开机后检查「自定义固件版本」。若两张卡都有模块，相机会优先从 SD 卡加载。")));
        } else {
            rows.push(input(f, &page, lang));
            if f.tool == Tool::PixelShift {
                pixel_options(&mut rows, f, lang);
            }
            if !f.files.is_empty()
                && (f.tool == Tool::Merge
                    || (f.tool == Tool::PixelShift && f.pixel.algorithm.reference_frame()))
            {
                rows.push(Row::Choice {
                    action: Reference,
                    label: t("Reference frame", "参考原片"),
                    selected: if f.tool == Tool::Merge {
                        0
                    } else {
                        f.pixel.reference
                    },
                    segmented: false,
                    options: f
                        .files
                        .iter()
                        .map(|p| {
                            p.file_name()
                                .unwrap_or_default()
                                .to_string_lossy()
                                .into_owned()
                        })
                        .collect(),
                });
            }
            if f.tool == Tool::Merge {
                rows.push(Row::Toggle {
                    action: CorrectCa,
                    label: t("Correct lateral chromatic aberration", "矫正横向色差"),
                    checked: f.correct_ca,
                    enabled: true,
                });
                rows.push(Row::Toggle {
                    action: Motion,
                    label: t(
                        "Favor the reference frame in moving areas",
                        "运动区域优先使用参考原片",
                    ),
                    checked: f.motion,
                    enabled: true,
                });
            }
            if let Some(video) = &f.video {
                video_options(&mut rows, f, video, lang);
            }
            if f.tool != Tool::Repair {
                output(&mut rows, f, lang);
            }
            if f.tool == Tool::Host {
                rows.push(note(t("Choose a separate folder for Z7_2_0170.bin and its verification report. Only the BIN goes on the card.",
                    "请另选文件夹保存 Z7_2_0170.bin 和校验报告。只需将生成的 BIN 文件复制到存储卡。")));
                rows.push(Row::Note { label: t("Modified firmware can brick your camera. Back up your files and fully charge the battery. Never interrupt the update.",
                    "刷入修改版固件可能导致相机变砖。请先备份文件并将电池充满。切勿中断升级。").into(), warning: true });
                if f.built {
                    rows.push(note(t("Eject the card, use the primary slot and follow Setup Menu → Firmware version. After updating, power off and move the BIN off the card before installing modules.",
                        "复制后请推出存储卡，插入主卡槽，按「设定菜单 → 固件版本」提示操作。升级完成后请关机，将升级文件移出存储卡，再安装模块。")));
                }
            }
        }
        let hint = f.hint(lang);
        if let Some(job) = &s.job {
            if job.cancellable {
                buttons.push(Button::new(Cancel, t("Cancel", "取消")).enabled(!job.cancelling()));
            }
        } else {
            if s.result.is_some() {
                buttons.push(Button::new(Open, t("Open Folder", "打开文件夹")));
            }
            if f.tool == Tool::Merge {
                buttons.push(
                    Button::new(Calculate, t("Calculate Only", "仅计算配准"))
                        .enabled(parsek_nefx::can_calculate(f.files.len())),
                );
            }
            if let Some(clip) = &f.video {
                buttons.push(
                    Button::new(Details, t("Frame CSV", "逐帧 CSV")).enabled(f.folder.is_some()),
                );
                buttons.push(
                    Button::new(
                        Report,
                        if f.sync {
                            t("Sync CSV", "同步 CSV")
                        } else {
                            t("Timeout CSV", "超时 CSV")
                        },
                    )
                    .enabled(f.folder.is_some() && (clip.has_report() || f.sync)),
                );
            }
            if f.modules {
                buttons.push(
                    Button::new(Save, t("Save to Folder…", "保存到文件夹…"))
                        .folder(t("Save Modules", "保存模块")),
                );
            }
            if f.modules || f.built {
                buttons.push(
                    Button::new(Copy, t("Copy to Card…", "复制到存储卡…"))
                        .folder(t(
                            "Select the top level of your camera-formatted card.",
                            "请选择已在相机中格式化的存储卡根目录。",
                        ))
                        .primary(),
                );
            } else {
                buttons.push(Button::new(Run, page.run).enabled(hint.is_none()).primary());
            }
        }
        View {
            tabs: TOOLS
                .iter()
                .zip(&self.sessions)
                .map(|(tool, session)| {
                    let page = tool.page(lang);
                    self::Tab {
                        title: page.title,
                        symbol: page.symbol,
                        busy: session.job.is_some(),
                    }
                })
                .collect(),
            selected: self.selected,
            heading: page.heading,
            summary: page.summary,
            rows,
            buttons,
            failed: s.failed,
            log: s.log.clone(),
            status: if s.status.is_empty() {
                hint.unwrap_or(t("Ready", "就绪")).to_owned()
            } else {
                s.status.clone()
            },
            result: s.result.as_ref().map(|p| p.display().to_string()),
            review: self.review.as_ref().map(|p| review(p, lang)),
            quit_warning: t(
                "Wait for the running task to finish before quitting Z7II Tools.",
                "请等待任务完成后再退出 Z7II Tools。",
            ),
            tools_menu: t("Tools", "工具"),
        }
    }
}
