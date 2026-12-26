//! One state machine per tab. Native adapters only deliver events and render the resulting view.
use crate::{
    card,
    jobs::{self, Job, Message, Outcome, Video},
    pixelshift::{self, Algorithm},
};
use serde::{Deserialize, Serialize};
use std::{
    path::{Path, PathBuf},
    sync::mpsc::TryRecvError,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Language {
    English,
    Chinese,
}

impl Language {
    pub fn t(self, english: &'static str, chinese: &'static str) -> &'static str {
        if self == Self::Chinese {
            chinese
        } else {
            english
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Tool {
    Host,
    Lut,
    Merge,
    Video,
    Repair,
    PixelShift,
}
pub const TOOLS: [Tool; 6] = [
    Tool::Host,
    Tool::Lut,
    Tool::Merge,
    Tool::Video,
    Tool::Repair,
    Tool::PixelShift,
];

impl Tool {
    pub fn multiple(self) -> bool {
        matches!(self, Self::Repair | Self::Merge | Self::PixelShift)
    }

    pub fn extension(self) -> &'static str {
        match self {
            Self::Host => "bin",
            Self::Lut => "cube",
            Self::Merge | Self::PixelShift => "nef",
            Self::Video => "zrv",
            Self::Repair => "nefx",
        }
    }

    fn accepts(self, path: &Path) -> bool {
        if path.is_dir() {
            return self == Self::Repair;
        }
        if !path.is_file() {
            return false;
        }
        let ext = extension(path);
        ext.eq_ignore_ascii_case(self.extension())
            || (self == Self::Video
                && ext.len() >= 3
                && ext.as_bytes()[0].eq_ignore_ascii_case(&b'z')
                && ext.as_bytes()[1..].iter().all(u8::is_ascii_digit))
    }
}

pub fn extension(path: &Path) -> &str {
    path.extension().and_then(|s| s.to_str()).unwrap_or("")
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    Tab,
    Language,
    Input,
    Clear,
    Folder,
    Name,
    Step,
    Calibration,
    Reference,
    Algorithm,
    Scale,
    Compensation,
    LocalMotion,
    CorrectCa,
    Motion,
    Movie,
    Sync,
    Missing,
    Black,
    Run,
    Calculate,
    Report,
    Details,
    Cancel,
    Copy,
    Save,
    Confirm,
    Open,
}

#[derive(Deserialize)]
pub struct Event {
    pub action: Action,
    #[serde(default)]
    pub value: String,
    #[serde(default)]
    pub paths: Vec<PathBuf>,
}

#[cfg(any(windows, test))]
impl Event {
    pub fn new(action: Action, value: impl ToString) -> Self {
        Self {
            action,
            value: value.to_string(),
            paths: Vec::new(),
        }
    }
}

#[derive(Clone)]
pub struct Form {
    pub tool: Tool,
    pub files: Vec<PathBuf>,
    pub folder: Option<PathBuf>,
    pub name: String,
    pub modules: bool,
    pub calibration: bool,
    pub built: bool,
    pub correct_ca: bool,
    pub motion: bool,
    pub pixel: pixelshift::Options,
    pub video: Option<Video>,
    pub sync: bool,
    pub missing: usize,
    pub black: String,
}

fn lut_char(c: char) -> bool {
    c.is_ascii_alphanumeric() || " -_".contains(c)
}

impl Form {
    fn new(tool: Tool) -> Self {
        Self {
            tool,
            files: Vec::new(),
            folder: None,
            name: String::new(),
            modules: false,
            calibration: false,
            built: false,
            correct_ca: true,
            motion: false,
            pixel: pixelshift::Options::default(),
            video: None,
            sync: false,
            missing: 0,
            black: String::new(),
        }
    }

    pub fn hint(&self, lang: Language) -> Option<&'static str> {
        let t = |a, b| lang.t(a, b);
        if self.modules || self.built {
            return None;
        }
        if self.files.is_empty() {
            return Some(t("Choose input files to begin", "请选择输入文件"));
        }
        match self.tool {
            Tool::Repair => return None,
            Tool::PixelShift
                if self.pixel.algorithm == Algorithm::Legacy
                    && !matches!(self.files.len(), 4 | 8 | 16 | 32) =>
            {
                return Some(t(
                    "Legacy requires 4, 8, 16 or 32 NEFs",
                    "传统模式需要 4、8、16 或 32 张 NEF 原片",
                ));
            }
            Tool::PixelShift if !(2..=32).contains(&self.files.len()) => {
                return Some(t(
                    "Choose 2–32 NEFs from one burst",
                    "请选择同一组的 2–32 张 NEF 原片",
                ));
            }
            Tool::Merge if parsek_nefx::dimensions(self.files.len()).is_none() => {
                return Some(t(
                    "Merge requires 4, 8, 16 or 32 NEFs",
                    "合成需要 4、8、16 或 32 张 NEF 原片",
                ));
            }
            Tool::Video if self.video.is_none() => {
                return Some(t("Choose a readable ZRV clip", "请选择可读取的 ZRV 文件"));
            }
            Tool::Video
                if !self.black.is_empty() && !matches!(self.black.parse::<u16>(), Ok(0..=4094)) =>
            {
                return Some(t(
                    "Enter a black level from 0 to 4094",
                    "请输入 0–4094 之间的黑电平值",
                ));
            }
            _ => {}
        }
        if self.folder.is_none() {
            return Some(t("Choose an output folder", "请选择输出文件夹"));
        }
        if matches!(self.tool, Tool::Lut | Tool::Merge | Tool::PixelShift) {
            if self.name.trim().is_empty()
                || self
                    .name
                    .contains(['/', '\\', ':', '*', '?', '"', '<', '>', '|'])
                || self.name.chars().any(char::is_control)
                || self.name == "."
                || self.name == ".."
            {
                return Some(t("Enter a valid file name", "请输入有效的文件名"));
            }
            if self.tool == Tool::Lut && (self.name.len() > 19 || !self.name.chars().all(lut_char))
            {
                return Some(t("Check the LUT name", "请检查 LUT 名称"));
            }
        }
        None
    }

    fn suggest_name(&mut self) {
        let stem = self.files[0]
            .file_stem()
            .unwrap_or_default()
            .to_string_lossy();
        self.name = match self.tool {
            Tool::Lut => {
                let name: String = stem.chars().filter(|&c| lut_char(c)).take(19).collect();
                if name.trim().is_empty() {
                    "COLOR".into()
                } else {
                    name.trim().into()
                }
            }
            Tool::Merge | Tool::PixelShift => stem.into_owned(),
            _ => String::new(),
        };
    }

    fn clear(&mut self) {
        self.files.clear();
        self.pixel.reference = 0;
        self.name.clear();
        self.built = false;
        self.video = None;
        self.black.clear();
        self.missing = 0;
        self.sync = false;
    }

    fn select(&mut self, mut paths: Vec<PathBuf>, lang: Language) -> Result<(), &'static str> {
        if self.tool == Tool::PixelShift && paths.len() == 1 && paths[0].is_dir() {
            let error = lang.t("Couldn’t read the burst folder.", "无法读取连拍文件夹。");
            let entries = paths[0].read_dir().map_err(|_| error)?;
            paths.clear();
            for entry in entries {
                let file = entry.map_err(|_| error)?;
                if !file.file_name().to_string_lossy().starts_with('.')
                    && self.tool.accepts(&file.path())
                {
                    paths.push(file.path());
                    if paths.len() > 32 {
                        return Err(lang.t(
                            "Choose a folder with up to 32 NEFs.",
                            "请选择最多包含 32 张 NEF 原片的文件夹。",
                        ));
                    }
                }
            }
        }
        if paths.is_empty()
            || (!self.tool.multiple() && paths.len() != 1)
            || !paths.iter().all(|p| self.tool.accepts(p))
        {
            return Err(lang.t(
                "Invalid selection. Check the file type and number of files.",
                "选择无效，请检查文件类型和数量。",
            ));
        }
        if self.tool.multiple() {
            // Keep the existing reference when adding more files.
            paths.sort_by_cached_key(|p| {
                natural_key(&p.file_name().unwrap_or_default().to_string_lossy())
            });
            let mut seen: std::collections::HashSet<_> = self.files.iter().cloned().collect();
            paths.retain(|p| seen.insert(p.clone()));
            if matches!(self.tool, Tool::Merge | Tool::PixelShift) && seen.len() > 32 {
                return Err(lang.t("Select up to 32 NEFs.", "最多可选择 32 张 NEF 原片。"));
            }
        } else {
            self.clear();
        }
        let suggest = self.files.is_empty();
        self.files.extend(paths);
        if suggest {
            self.suggest_name();
        }
        Ok(())
    }
}

// Numeric filename components sort by magnitude, including DSC_2 before DSC_10.
fn natural_key(name: &str) -> Vec<(usize, String)> {
    let mut parts = Vec::new();
    let mut rest = name;
    while !rest.is_empty() {
        let digit = rest.as_bytes()[0].is_ascii_digit();
        let n = rest
            .find(|c: char| c.is_ascii_digit() != digit)
            .unwrap_or(rest.len());
        let (part, next) = rest.split_at(n);
        let part = if digit {
            part.trim_start_matches('0')
        } else {
            part
        };
        parts.push((if digit { part.len() } else { 0 }, part.to_lowercase()));
        rest = next;
    }
    parts
}

pub struct Session {
    pub form: Form,
    pub job: Option<Job>,
    pub status: String,
    pub log: String,
    pub failed: bool,
    pub result: Option<PathBuf>,
}

impl Session {
    fn new(tool: Tool) -> Self {
        Self {
            form: Form::new(tool),
            job: None,
            status: String::new(),
            log: String::new(),
            failed: false,
            result: None,
        }
    }

    fn reset_status(&mut self) {
        self.status.clear();
        self.log.clear();
        self.failed = false;
        self.result = None;
    }

    fn fail(&mut self, lang: Language, message: impl ToString) {
        self.failed = true;
        self.status = lang.t("Couldn’t complete the task", "任务未能完成").into();
        self.append(&message.to_string());
    }

    fn append(&mut self, line: &str) {
        if !self.log.is_empty() {
            self.log.push('\n');
        }
        self.log.push_str(line);
        if self.log.len() > 32768 {
            self.log.drain(..self.log.ceil_char_boundary(4096));
        }
    }

    fn start(&mut self, lang: Language, task: jobs::Task) {
        self.status = task.status(lang).into();
        match Job::start(task, lang) {
            Ok(job) => self.job = Some(job),
            Err(err) => self.fail(lang, err),
        }
    }

    fn poll(&mut self, lang: Language) -> bool {
        let mut changed = false;
        while let Some(job) = &self.job {
            match job.receiver.try_recv() {
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => {
                    self.job = None;
                    self.fail(
                        lang,
                        lang.t("Worker stopped unexpectedly.", "任务异常退出。"),
                    );
                }
                Ok(Message::Status(message)) => {
                    if !job.cancelling() {
                        self.status = message;
                    }
                }
                Ok(Message::Log(message)) => self.append(&message),
                Ok(Message::Finished(result)) => {
                    self.job = None;
                    match result {
                        Err(err) => self.fail(lang, format!("{err:#}")),
                        Ok(Outcome::Video(video)) => {
                            self.form.sync = video.movie.is_some();
                            self.form.video = Some(video);
                            self.status.clear();
                        }
                        Ok(Outcome::Built) => {
                            self.form.built = true;
                            self.result.clone_from(&self.form.folder);
                            self.status = lang
                                .t("Host built and verified", "宿主固件已生成并通过校验")
                                .into();
                        }
                        Ok(Outcome::Done(folder)) => {
                            self.result = folder;
                            self.status = lang.t("Completed", "已完成").into();
                        }
                        Ok(Outcome::Copied(folder, card)) => {
                            self.result = Some(folder);
                            self.status = if card {
                                lang.t(
                                    "Card verified. Eject it before removing.",
                                    "存储卡文件校验通过，请安全推出。",
                                )
                            } else {
                                lang.t("Files saved and verified", "文件已保存并通过校验")
                            }
                            .into();
                        }
                        Ok(Outcome::Cancelled) => {
                            self.status = lang.t("Export cancelled", "已取消导出").into()
                        }
                    }
                }
            }
            changed = true;
        }
        changed
    }
}

pub struct App {
    pub sessions: [Session; TOOLS.len()],
    pub selected: usize,
    pub lang: Language,
    pub review: Option<card::Plan>,
}

impl App {
    pub fn new(lang: Language) -> Self {
        Self {
            sessions: TOOLS.map(Session::new),
            selected: 0,
            lang,
            review: None,
        }
    }

    pub fn poll(&mut self) -> bool {
        let mut changed = false;
        for session in &mut self.sessions {
            changed |= session.poll(self.lang);
        }
        changed
    }

    pub fn dispatch(&mut self, event: Event) {
        use Action::*;
        let lang = self.lang;
        let s = &mut self.sessions[self.selected];
        if let Some(plan) = self.review.as_ref() {
            if event.action == Confirm {
                if event.value == "1" {
                    s.start(lang, jobs::Task::Copy(plan.clone()));
                }
                self.review = None;
            }
            return;
        }
        let index = event.value.parse::<usize>().unwrap_or(usize::MAX);
        let checked = event.value == "1";
        match event.action {
            Tab if index < TOOLS.len() => {
                self.selected = index;
                return;
            }
            Language => {
                self.lang = if checked {
                    self::Language::Chinese
                } else {
                    self::Language::English
                };
                return;
            }
            Cancel => {
                if let Some(job) = &s.job
                    && job.cancellable
                {
                    job.cancel();
                    s.status = lang.t("Cancelling…", "正在取消…").into();
                }
                return;
            }
            _ if s.job.is_some() => return,
            _ => {}
        }
        let f = &mut s.form;
        let path = event.paths.first();
        match event.action {
            Input if !f.modules => {
                s.reset_status();
                if let Err(err) = s.form.select(event.paths, lang) {
                    s.fail(lang, err);
                } else if s.form.tool == Tool::Video {
                    s.start(lang, jobs::Task::Inspect(s.form.files[0].clone(), None));
                }
                return;
            }
            Folder if path.is_some_and(|p| p.is_dir()) => {
                f.folder = path.cloned();
                f.built = false;
            }
            Clear => f.clear(),
            Name => f.name = event.value,
            Black => f.black = event.value,
            Step if f.tool == Tool::Host => f.modules = checked,
            Calibration => f.calibration = checked,
            CorrectCa => f.correct_ca = checked,
            Motion => f.motion = checked,
            Sync => f.sync = checked && f.video.as_ref().is_some_and(|v| v.movie.is_some()),
            Missing if index < 3 => f.missing = index,
            Algorithm if f.tool == Tool::PixelShift && index < pixelshift::Algorithm::ALL.len() => {
                f.pixel.algorithm = pixelshift::Algorithm::ALL[index];
            }
            Scale if f.tool == Tool::PixelShift && index <= 2 => f.pixel.scale = index,
            Compensation if f.tool == Tool::PixelShift && index <= 2 => {
                f.pixel.compensation = index
            }
            LocalMotion if f.tool == Tool::PixelShift => f.pixel.local_motion = checked,
            Reference if f.tool == Tool::PixelShift && index < f.files.len() => {
                // Nominal sensor offsets depend on capture order.
                f.pixel.reference = index;
            }
            Reference if f.tool == Tool::Merge && index < f.files.len() => {
                let reference = f.files.remove(index);
                f.files.insert(0, reference);
                f.suggest_name();
            }
            Movie if f.video.is_some() && path.is_some() => {
                let input = f.files[0].clone();
                f.sync = false;
                if let Some(video) = &mut f.video {
                    video.movie = None;
                }
                s.reset_status();
                s.start(lang, jobs::Task::Inspect(input, path.cloned()));
                return;
            }
            Copy | Save
                if f.tool == Tool::Host && (f.modules || (f.built && event.action == Copy)) =>
            {
                let Some(destination) = path else {
                    return;
                };
                s.reset_status();
                match card::Plan::prepare(&s.form, destination, event.action == Copy, lang) {
                    Ok(plan) if plan.card => self.review = Some(plan),
                    Ok(plan) => s.start(lang, jobs::Task::Copy(plan)),
                    Err(err) => s.fail(lang, err),
                }
                return;
            }
            Run | Calculate | Details | Report => {
                let allowed = match event.action {
                    Calculate => f.tool == Tool::Merge && parsek_nefx::can_calculate(f.files.len()),
                    Details | Report => f.video.is_some() && f.folder.is_some(),
                    _ => !f.modules && !f.built && f.hint(lang).is_none(),
                };
                if allowed {
                    let task = jobs::Task::Process(f.clone(), event.action);
                    s.reset_status();
                    s.start(lang, task);
                }
                return;
            }
            _ => return,
        }
        s.reset_status();
    }
}
