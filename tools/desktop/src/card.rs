//! Shared review, stage, verify and rollback for Camera Update.
//! Only volume classification and identity depend on the operating system.
use crate::{
    app::{Form, Language},
    platform,
};
use anyhow::{Context, Result, bail, ensure};
use sha2::{Digest, Sha256};
use std::{
    fs,
    io::Write,
    path::{Path, PathBuf},
};
use tempfile::{Builder, NamedTempFile};

pub const HOST: &str = "Z7_2_0170.bin";
// Same known-good package as tools/build-master/tests/dual_host.rs.
const HOST_HASH: &str = "5620bc096b66f702106156711cbd0994bc876408081727b5dab1f1e0d8c9d91e";
const VERSION_FILE: &str = include_str!("../../../releases/latest/VERSION");
const MANIFEST: &str = include_str!("../../../releases/latest/SHA256SUMS");
const APP: &str = "Z72APP.BIN";
const SLAVE: &str = "Z72SLV.BIN";
const MAIN: &str = "Z72MAIN.BIN";
const SLAVE_MAIN: &str = "Z72SMAIN.BIN";
const CALIBRATION: &str = "Z72NPCAL.BIN";

pub fn version() -> &'static str {
    VERSION_FILE.trim()
}

#[derive(Debug, PartialEq, Eq)]
pub enum Location {
    Folder,
    Card,
    OtherRoot,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Plan {
    pub directory: PathBuf,
    pub card: bool,
    pub names: Vec<&'static str>,
    pub previous: Vec<String>,
    identity: (u64, u64),
    host: Option<PathBuf>,
    lang: Language,
}

fn check(directory: &Path, card: bool, lang: Language) -> Result<(u64, u64)> {
    let (location, identity) = platform::directory_info(directory)?;
    if card {
        ensure!(
            location == Location::Card,
            "{}",
            lang.t(
                "Select the root of a writable, removable exFAT or FAT32 card.",
                "请选择可写入的 exFAT 或 FAT32 存储卡根目录。"
            )
        );
    } else {
        ensure!(
            location == Location::Folder,
            "{}",
            lang.t(
                "Choose a folder. Use Copy to Card for a memory card.",
                "请选择文件夹。如需写入存储卡，请使用「复制到存储卡」。"
            )
        );
    }
    Ok(identity)
}

pub fn check_folder(directory: &Path, lang: Language) -> Result<()> {
    check(directory, false, lang).map(|_| ())
}

fn verify(name: &str, bytes: &[u8], lang: Language) -> Result<()> {
    let expected = if name == HOST {
        HOST_HASH
    } else {
        let mut hashes = MANIFEST.lines().filter_map(|line| {
            let (hash, file) = line.split_once("  ")?;
            (file == name).then_some(hash)
        });
        let hash = hashes.next().context("Missing module checksum")?;
        ensure!(hashes.next().is_none(), "Duplicate module checksum");
        hash
    };
    ensure!(
        format!("{:x}", Sha256::digest(bytes)) == expected,
        "{} {name}",
        lang.t("SHA-256 verification failed for", "SHA-256 校验失败")
    );
    Ok(())
}

// macOS exFAT rejects RENAME_EXCL with ENOTSUP and cannot create hard links.
// Reserve the name exclusively before a normal same-volume rename. Track the
// reservation immediately so a failed rename also rolls back the empty file.
#[cfg(target_os = "macos")]
fn publish_reserved(
    failure: tempfile::PersistError,
    path: &Path,
    written: &mut Vec<PathBuf>,
) -> Result<()> {
    if failure.error.raw_os_error() != Some(libc::ENOTSUP)
        && failure.error.kind() != std::io::ErrorKind::Unsupported
    {
        return Err(failure.into());
    }
    fs::File::create_new(path)?;
    written.push(path.to_owned());
    failure.file.persist(path)?;
    Ok(())
}

impl Plan {
    pub fn prepare(form: &Form, directory: &Path, card: bool, lang: Language) -> Result<Self> {
        let (names, host) = if form.modules {
            verify("VERSION", VERSION_FILE.as_bytes(), lang)?;
            let mut names = Vec::new();
            if form.calibration {
                names.push(CALIBRATION);
            }
            // Publish both payloads before their loaders, with the main entry point last.
            names.extend([MAIN, SLAVE_MAIN, SLAVE, APP]);
            (names, None)
        } else {
            ensure!(card && form.built, "No verified build");
            (
                vec![HOST],
                Some(
                    form.folder
                        .as_ref()
                        .context("Missing host folder")?
                        .join(HOST),
                ),
            )
        };
        let mut plan = Self {
            directory: directory.into(),
            card,
            names,
            previous: vec![],
            identity: check(directory, card, lang)?,
            host,
            lang,
        };
        plan.previous = plan.existing()?;
        Ok(plan)
    }

    fn existing(&self) -> Result<Vec<String>> {
        let mut previous = vec![];
        for entry in fs::read_dir(&self.directory)? {
            let entry = entry?;
            let name = entry.file_name().to_string_lossy().into_owned();
            let upper = name.to_ascii_uppercase();
            if upper.starts_with("Z7_2_") && upper.ends_with(".BIN") {
                bail!(
                    "{} {name}",
                    self.lang.t(
                        "Move the existing firmware file first.",
                        "请先移走现有升级文件。"
                    )
                );
            }
            // A host upgrade only retires the two entry files.
            if self.names.contains(&upper.as_str())
                || (self.host.is_some() && [APP, SLAVE].contains(&upper.as_str()))
            {
                ensure!(
                    self.card && entry.file_type()?.is_file(),
                    "{} {name}",
                    self.lang
                        .t("Cannot replace an existing item.", "无法替换已有项目。")
                );
                previous.push(name);
            }
        }
        previous.sort();
        Ok(previous)
    }

    fn recheck(&self) -> Result<()> {
        ensure!(
            self.identity == check(&self.directory, self.card, self.lang)?
                && self.existing()? == self.previous,
            "{}",
            self.lang.t(
                "The destination changed. Choose it again.",
                "目标位置已更改，请重新选择。"
            )
        );
        Ok(())
    }

    pub fn copy(&self) -> Result<Option<PathBuf>> {
        self.recheck()?;
        let mut staged = Vec::new();
        for &name in &self.names {
            let host;
            let bytes: &[u8] = match name {
                HOST => {
                    host = fs::read(self.host.as_ref().context("Missing host")?)?;
                    &host
                }
                APP => include_bytes!("../../../releases/latest/Z72APP.BIN"),
                SLAVE => include_bytes!("../../../releases/latest/Z72SLV.BIN"),
                MAIN => include_bytes!("../../../releases/latest/Z72MAIN.BIN"),
                SLAVE_MAIN => include_bytes!("../../../releases/latest/Z72SMAIN.BIN"),
                CALIBRATION => include_bytes!("../../../releases/latest/Z72NPCAL.BIN"),
                _ => bail!("Unknown module"),
            };
            verify(name, bytes, self.lang)?;
            let mut temp = NamedTempFile::new_in(&self.directory)?;
            temp.write_all(bytes)?;
            temp.as_file().sync_all()?;
            verify(name, &fs::read(temp.path())?, self.lang)?;
            staged.push((name, temp));
        }
        self.recheck()?;
        self.publish(staged)
    }

    fn publish(&self, staged: Vec<(&str, NamedTempFile)>) -> Result<Option<PathBuf>> {
        let backup = if self.previous.is_empty() {
            None
        } else {
            Some(
                Builder::new()
                    .prefix("Z7II Backup ")
                    .tempdir_in(&self.directory)?
                    .keep(),
            )
        };
        let mut moved = Vec::new();
        let mut written = Vec::new();
        let result: Result<()> = (|| {
            if let Some(backup) = &backup {
                for name in &self.previous {
                    let original = self.directory.join(name);
                    let saved = backup.join(name);
                    fs::rename(&original, &saved)?;
                    moved.push((original, saved));
                }
            }
            for (name, temp) in staged {
                let path = self.directory.join(name);
                match temp.persist_noclobber(&path) {
                    Ok(_) => written.push(path.clone()),
                    #[cfg(target_os = "macos")]
                    Err(failure) => publish_reserved(failure, &path, &mut written)?,
                    #[cfg(windows)]
                    Err(failure) => return Err(failure.into()),
                }
                verify(name, &fs::read(path)?, self.lang)?;
            }
            Ok(())
        })();
        if let Err(error) = result {
            // Leave the backup in place if the card disappeared or a restore failed.
            if check(&self.directory, self.card, self.lang).ok() == Some(self.identity) {
                for path in written.iter().rev() {
                    let _ = fs::remove_file(path);
                }
                for (original, saved) in moved.iter().rev() {
                    if matches!(original.try_exists(), Ok(false)) {
                        let _ = fs::rename(saved, original);
                    }
                }
                if let Some(backup) = &backup {
                    // Only removes an empty directory after a complete restore.
                    let _ = fs::remove_dir(backup);
                }
            }
            let note = self.lang.t(
                "Copy failed. Check the destination and backups before using the card.",
                "复制失败。请检查目标位置和备份，确认无误后再使用存储卡。",
            );
            bail!("{note}\n{error}");
        }
        Ok(backup)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::App;

    fn local_plan(path: &Path) -> Plan {
        let mut app = App::new(Language::English);
        let form = &mut app.sessions[0].form;
        form.modules = true;
        Plan::prepare(form, path, false, app.lang).unwrap()
    }

    #[cfg(target_os = "macos")]
    #[test]
    fn exfat_fallback_reserves_a_new_name_and_preserves_collisions() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join(APP);
        let staged = |code| {
            let mut file = NamedTempFile::new_in(dir.path()).unwrap();
            file.write_all(b"verified").unwrap();
            tempfile::PersistError {
                file,
                error: std::io::Error::from_raw_os_error(code),
            }
        };
        let mut written = Vec::new();
        assert!(publish_reserved(staged(libc::EIO), &path, &mut written).is_err());
        assert!(!path.exists() && written.is_empty());
        publish_reserved(staged(libc::ENOTSUP), &path, &mut written).unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"verified");
        assert_eq!(written.as_slice(), std::slice::from_ref(&path));
        fs::write(&path, b"keep").unwrap();
        written.clear();
        assert!(publish_reserved(staged(libc::ENOTSUP), &path, &mut written).is_err());
        assert_eq!(fs::read(path).unwrap(), b"keep");
        assert!(written.is_empty());
    }

    #[test]
    fn reject_changed_destination_and_firmware() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("card");
        fs::create_dir(&path).unwrap();
        let plan = local_plan(&path);
        fs::rename(&path, dir.path().join("old")).unwrap();
        fs::create_dir(&path).unwrap();
        assert!(plan.copy().is_err());
        let plan = local_plan(&path);
        fs::write(path.join("z7_2_OLD.bin"), b"untouched").unwrap();
        assert!(plan.copy().is_err());
        // macOS adds AppleDouble sidecars on exFAT. Check the actual module names.
        assert!(plan.names.iter().all(|name| !path.join(name).exists()));
        assert_eq!(fs::read(path.join("z7_2_OLD.bin")).unwrap(), b"untouched");
        assert!(verify(HOST, b"wrong model", Language::English).is_err());
        assert!(verify(APP, b"bad module", Language::English).is_err());
        #[cfg(target_os = "macos")]
        assert!(check_folder(Path::new("/"), Language::English).is_err());
    }

    #[test]
    fn rollback_restores_all_four_files_if_final_publish_fails() {
        let dir = tempfile::tempdir().unwrap();
        let mut plan = local_plan(dir.path());
        assert_eq!(plan.names, [MAIN, SLAVE_MAIN, SLAVE, APP]);
        let mut staged = Vec::new();
        for &name in &plan.names {
            plan.previous.push(name.into());
            fs::write(dir.path().join(name), b"old").unwrap();
            let mut file = NamedTempFile::new_in(dir.path()).unwrap();
            if name != APP {
                let source = Path::new(env!("CARGO_MANIFEST_DIR"))
                    .join("../../releases/latest")
                    .join(name);
                file.write_all(&fs::read(source).unwrap()).unwrap();
            }
            staged.push((name, file));
        }
        assert!(plan.publish(staged).is_err());
        for name in &plan.previous {
            assert_eq!(fs::read(dir.path().join(name)).unwrap(), b"old");
        }
        assert!(fs::read_dir(dir.path()).unwrap().all(|entry| {
            !entry
                .unwrap()
                .file_name()
                .to_string_lossy()
                .starts_with("Z7II Backup ")
        }));
    }
}
