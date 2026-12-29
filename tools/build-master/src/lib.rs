pub mod firmware;
pub mod language;
mod patch;

pub fn cli(args: impl Iterator<Item = std::ffi::OsString>) -> std::process::ExitCode {
    use crate::{firmware, language::Language};
    use std::{path::PathBuf, process::ExitCode};

    const USAGE: &str = "Usage: build-master Z7_2_0170.bin OUTPUT.bin\nBuild the 1.70-r5 host and OUTPUT.bin.json from original Z 7II C 1.70 firmware.";
    let args: Vec<_> = args.map(PathBuf::from).collect();
    if args.len() == 1 && matches!(args[0].to_str(), Some("-h" | "--help")) {
        println!("{USAGE}");
        return ExitCode::SUCCESS;
    }
    let [input, output] = args.as_slice() else {
        eprintln!("{USAGE}");
        return ExitCode::FAILURE;
    };
    let language = if std::env::var("Z7II_TOOLS_LANG").as_deref() == Ok("zh-Hans") {
        Language::Chinese
    } else {
        Language::system()
    };
    match firmware::build(input, output, |stage| {
        eprintln!("{}", language.stage(stage))
    }) {
        Ok(report) => {
            println!("{}", language.success(&report));
            ExitCode::SUCCESS
        }
        Err(error) => {
            eprintln!("{}", language.error(&error));
            ExitCode::FAILURE
        }
    }
}
