//! Native Pixel Shift driver. The C entry point installs process-wide signal
//! handlers and may call exit(), so it only runs in command-line mode.
use crate::{
    app::{Form, Language},
    jobs::{Message, Outcome},
};
use anyhow::{Context, Result, ensure};
use std::{
    ffi::{CString, OsString, c_char, c_int},
    io::{BufRead, BufReader},
    path::Path,
    process::{Command, ExitCode, Stdio},
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc::Sender,
    },
    thread,
    time::Duration,
};

unsafe extern "C" {
    fn z7ii_pixelshift_main(argc: c_int, argv: *mut *mut c_char) -> c_int;
}

pub fn cli(args: impl Iterator<Item = OsString>) -> ExitCode {
    let mut strings = vec![b"z7ii-pixelshift\0".to_vec()];
    for arg in args {
        let Some(arg) = arg.to_str().and_then(|s| CString::new(s).ok()) else {
            eprintln!("Pixel Shift requires UTF-8 arguments.");
            return ExitCode::FAILURE;
        };
        strings.push(arg.into_bytes_with_nul());
    }
    let mut argv: Vec<_> = strings.iter_mut().map(|s| s.as_mut_ptr().cast()).collect();
    let argc = argv.len() as c_int;
    argv.push(std::ptr::null_mut());
    // SAFETY: the writable strings and null-terminated pointer array stay
    // alive for the entire call. The driver runs once and owns no Rust data.
    let code = unsafe { z7ii_pixelshift_main(argc, argv.as_mut_ptr()) };
    ExitCode::from(code as u8)
}

#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub enum Algorithm {
    #[default]
    Adaptive,
    Fast,
    Handheld,
    Legacy,
    Reference,
}

impl Algorithm {
    pub const ALL: [Self; 5] = [
        Self::Adaptive,
        Self::Fast,
        Self::Handheld,
        Self::Legacy,
        Self::Reference,
    ];

    pub fn reference_frame(self) -> bool {
        !matches!(self, Self::Legacy | Self::Reference)
    }

    pub fn compensation(self) -> bool {
        !matches!(self, Self::Legacy | Self::Fast)
    }
}

#[derive(Clone, Default)]
pub struct Options {
    pub algorithm: Algorithm,
    pub scale: usize,
    pub compensation: usize,
    pub local_motion: bool,
    pub reference: usize,
}

impl Options {
    pub fn supports_local_motion(&self) -> bool {
        matches!(self.algorithm, Algorithm::Adaptive | Algorithm::Handheld)
            && self.compensation != 2
    }

    pub fn configure(&self, cmd: &mut Command) {
        let algorithm = match self.algorithm {
            Algorithm::Adaptive => "adaptive",
            Algorithm::Fast => "fast",
            Algorithm::Handheld => "handheld",
            Algorithm::Legacy => "legacy",
            Algorithm::Reference => "reference",
        };
        cmd.args(["pixelshift", "merge", "--algorithm", algorithm]);
        if self.algorithm != Algorithm::Legacy && self.scale != 0 {
            cmd.arg("--scale").arg(self.scale.to_string());
        }
        if self.algorithm.reference_frame() {
            cmd.arg("--reference").arg(self.reference.to_string());
        }
        if self.algorithm.compensation() && self.compensation != 0 {
            cmd.args([
                "--motion-compensation",
                if self.compensation == 1 { "on" } else { "off" },
            ]);
        }
        if self.supports_local_motion() && self.local_motion {
            cmd.arg("--local-motion");
        }
    }
}

pub fn merge(
    f: &Form,
    folder: &Path,
    lang: Language,
    tx: &Sender<Message>,
    cancel: &AtomicBool,
) -> Result<Outcome> {
    let name = format!("{}.DNG", f.name);
    let output = folder.join(&name);
    ensure!(
        !output.try_exists()?,
        "{}",
        lang.t(
            "A DNG with this name already exists. Choose another name.",
            "同名 DNG 已存在，请更改文件名。"
        )
    );

    // Isolate the driver's own temporary files too. A cancelled job can
    // stop at any point without leaving a partial DNG in the output folder.
    let stage = tempfile::tempdir_in(folder)?;
    let mut cmd = Command::new(std::env::current_exe()?);
    f.pixel.configure(&mut cmd);
    cmd.current_dir(stage.path())
        .arg("--output")
        .arg(&name)
        .arg("--files");
    for path in &f.files {
        cmd.arg(std::path::absolute(path)?);
    }
    let mut child = cmd
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()?;
    let stderr = child.stderr.take().unwrap();
    let status = thread::scope(|s| {
        s.spawn(|| {
            for line in BufReader::new(stderr).lines().map_while(Result::ok) {
                let _ = tx.send(Message::Log(line));
            }
        });
        loop {
            if cancel.load(Ordering::Relaxed) {
                let _ = child.kill();
                break child.wait();
            }
            match child.try_wait() {
                Ok(Some(status)) => break Ok(status),
                Ok(None) => thread::sleep(Duration::from_millis(100)),
                Err(e) => break Err(e),
            }
        }
    })?;
    if cancel.load(Ordering::Relaxed) {
        return Ok(Outcome::Cancelled);
    }
    ensure!(
        status.success(),
        "{}",
        lang.t(
            "Pixel Shift merge failed. Check the log.",
            "像素偏移合成失败，请查看记录。"
        )
    );
    tempfile::TempPath::try_from_path(stage.path().join(name))?
        .persist_noclobber(&output)
        .with_context(|| output.display().to_string())?;
    let _ = tx.send(Message::Log(output.display().to_string()));
    Ok(Outcome::Done(Some(folder.to_owned())))
}
