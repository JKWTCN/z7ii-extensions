//! Workers never own native controls. Progress and completion return to the originating tab.
use crate::app::{Action, Form, Language, Tool, extension};
use crate::card;
use anyhow::{Result, anyhow, ensure};
use std::{
    path::{Path, PathBuf},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, Sender},
    },
    thread,
};
use zrv_cinemadng::{
    dng,
    zrv::{ClipInfo, ClipSequence, MovieFrameCounts},
};

#[derive(Clone)]
pub struct Video {
    pub info: ClipInfo,
    pub parts: usize,
    pub supports_movie: bool,
    pub movie: Option<(PathBuf, u32, MovieFrameCounts)>,
}

impl Video {
    pub fn has_report(&self) -> bool {
        self.info.tracks_dropped_frames || self.info.dropped_frames > 0
    }
}

pub enum Task {
    Inspect(PathBuf, Option<PathBuf>),
    Process(Form, Action),
    Copy(card::Plan),
}

impl Task {
    pub fn status(&self, lang: Language) -> &'static str {
        match self {
            Task::Inspect(..) => lang.t("Reading clip…", "正在读取视频…"),
            Task::Process(..) => lang.t("Working…", "正在处理…"),
            Task::Copy(_) => lang.t("Copying and verifying…", "正在复制并校验…"),
        }
    }
}

pub enum Message {
    Status(String),
    Log(String),
    Finished(Result<Outcome>),
}
pub enum Outcome {
    Video(Video),
    Built,
    Copied(PathBuf, bool),
    Done(Option<PathBuf>),
    Cancelled,
}

pub struct Job {
    pub receiver: Receiver<Message>,
    pub cancellable: bool,
    cancel: Arc<AtomicBool>,
}

impl Job {
    pub fn cancelling(&self) -> bool {
        self.cancel.load(Ordering::Relaxed)
    }
    pub fn cancel(&self) {
        self.cancel.store(true, Ordering::Relaxed);
    }

    pub fn start(task: Task, lang: Language) -> Result<Self> {
        let cancellable = matches!(&task, Task::Process(f, Action::Run) if matches!(f.tool, Tool::Video | Tool::PixelShift));
        let (sender, receiver) = mpsc::channel();
        let cancel = Arc::new(AtomicBool::new(false));
        let flag = cancel.clone();
        thread::Builder::new()
            .name("Z7II worker".into())
            .spawn(move || {
                let result = execute(task, lang, &sender, &flag);
                let _ = sender.send(Message::Finished(result));
            })?;
        Ok(Self {
            receiver,
            cancel,
            cancellable,
        })
    }
}

fn inspect(source: &Path, movie: Option<PathBuf>, tx: &Sender<Message>) -> Result<Video> {
    let sequence = ClipSequence::open(source)?;
    let supports_movie =
        extension(source).eq_ignore_ascii_case("zrv") && sequence.movie_positions(None).is_ok();
    let mut video = Video {
        info: sequence.info,
        parts: sequence.part_count(),
        supports_movie,
        movie: None,
    };
    if supports_movie {
        let path = movie.or_else(|| {
            ["MOV", "MP4", "mov", "mp4"]
                .iter()
                .map(|ext| source.with_extension(ext))
                .find(|p| p.is_file())
        });
        if let Some(path) = path {
            match dng::movie_timeline(&sequence, source, &path) {
                Ok((positions, total)) => {
                    video.movie =
                        Some((path, total, sequence.movie_frame_counts(&positions, total)))
                }
                Err(error) => {
                    // An incompatible sidecar must not block export of the RAW timeline.
                    let _ = tx.send(Message::Log(format!("{}\n{error}", path.display())));
                }
            }
        }
    }
    Ok(video)
}

fn execute(
    task: Task,
    lang: Language,
    tx: &Sender<Message>,
    cancel: &AtomicBool,
) -> Result<Outcome> {
    let log = |message| {
        let _ = tx.send(Message::Log(message));
    };
    let status = |message| {
        let _ = tx.send(Message::Status(message));
    };
    let (f, action) = match task {
        Task::Inspect(source, movie) => return Ok(Outcome::Video(inspect(&source, movie, tx)?)),
        Task::Process(form, action) => (form, action),
        Task::Copy(plan) => {
            if let Some(backup) = plan.copy()? {
                log(format!(
                    "{} {}",
                    lang.t("Previous files saved in", "原有文件已备份到"),
                    backup.display()
                ));
            }
            return Ok(Outcome::Copied(plan.directory, plan.card));
        }
    };
    let chinese = lang == Language::Chinese;
    let source = f.files.first().ok_or_else(|| anyhow!("Missing input"))?;
    let folder = || {
        f.folder
            .as_deref()
            .ok_or_else(|| anyhow!("Missing output folder"))
    };
    match f.tool {
        Tool::Host => {
            use build_master::{firmware, language::Language as Locale};
            let language = if chinese {
                Locale::Chinese
            } else {
                Locale::English
            };
            card::check_folder(folder()?, lang)?;
            let output = folder()?.join(card::HOST);
            let report = firmware::build(source, &output, |stage| {
                status(language.stage(stage).into())
            })
            .map_err(|e| anyhow!(language.error(&e)))?;
            log(language.success(&report));
            return Ok(Outcome::Built);
        }
        Tool::Lut => {
            let output = folder()?.join(format!("{}.LUT", f.name));
            log(cube_to_lut::export(source, &output, chinese).map_err(anyhow::Error::msg)?);
        }
        Tool::Repair => {
            use ibis_nefx_repair::Update;
            let ok = ibis_nefx_repair::process(f.files, chinese, |update| match update {
                Update::Status(text) => status(text),
                Update::Log(text) | Update::Done(text) => log(text),
            });
            ensure!(
                ok,
                "{}",
                lang.t(
                    "Some files failed. Check the log.",
                    "部分文件处理失败，请查看记录。"
                )
            );
            return Ok(Outcome::Done(None));
        }
        Tool::Merge => {
            use parsek_nefx::{Language as Locale, Options, Update};
            let language = if chinese {
                Locale::Chinese
            } else {
                Locale::English
            };
            let report = |update| match update {
                Update::Status(_, text) => status(text),
                Update::Log(text) => log(text),
            };
            if action == Action::Calculate {
                parsek_nefx::calculate_alignment(&f.files, language, report)?;
                return Ok(Outcome::Done(None));
            }
            let options = Options {
                correct_ca: f.correct_ca,
                reference_motion: f.motion,
            };
            let output = folder()?.join(format!("{}.NEFX", f.name));
            parsek_nefx::merge(&f.files, &output, options, language, report)?;
            log(output.display().to_string());
        }
        Tool::PixelShift => return crate::pixelshift::merge(&f, folder()?, lang, tx, cancel),
        Tool::Video => {
            let movie = if f.sync && action != Action::Details {
                f.video
                    .as_ref()
                    .and_then(|v| v.movie.as_ref())
                    .map(|m| m.0.as_path())
            } else {
                None
            };
            if matches!(action, Action::Details | Action::Report) {
                let (path, _) =
                    dng::write_frame_report(source, folder()?, movie, action == Action::Details)?
                        .ok_or_else(|| {
                        anyhow!(lang.t("No timeouts recorded.", "此视频没有超时记录。"))
                    })?;
                log(path.display().to_string());
            } else {
                let black = if f.black.is_empty() {
                    None
                } else {
                    Some(f.black.parse()?)
                };
                let missing = match f.missing {
                    1 => Some(dng::MissingFrame::Previous),
                    2 => Some(dng::MissingFrame::Black),
                    _ => None,
                };
                let result = dng::export(
                    source,
                    folder()?,
                    black,
                    missing,
                    movie,
                    cancel,
                    |done, total| {
                        if done % 8 == 0 || done == total {
                            status(format!("{} {done}/{total}", lang.t("Frames", "正在导出帧")));
                        }
                    },
                );
                match result {
                    Err(e)
                        if e.kind() == std::io::ErrorKind::Interrupted
                            && cancel.load(Ordering::Relaxed) =>
                    {
                        return Ok(Outcome::Cancelled);
                    }
                    other => log(other?.display().to_string()),
                }
            }
        }
    }
    Ok(Outcome::Done(f.folder))
}
