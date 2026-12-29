#![cfg_attr(all(windows, not(feature = "cli")), windows_subsystem = "windows")]

#[cfg(all(windows, not(feature = "cli")))]
mod gui;

#[cfg(all(windows, not(feature = "cli")))]
fn main() {
    gui::start();
}

#[cfg(any(not(windows), feature = "cli"))]
use zrv_cinemadng::cli;

#[cfg(any(not(windows), feature = "cli"))]
fn main() -> std::process::ExitCode {
    match cli::run(std::env::args_os().skip(1)) {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            let label = if cli::use_chinese() {
                "ZRV 错误"
            } else {
                "ZRV error"
            };
            eprintln!("{label}: {error}");
            std::process::ExitCode::FAILURE
        }
    }
}
