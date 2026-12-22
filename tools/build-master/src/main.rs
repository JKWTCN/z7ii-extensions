#![cfg_attr(
    all(windows, not(feature = "cli"), not(debug_assertions)),
    windows_subsystem = "windows"
)]

#[cfg(all(windows, not(feature = "cli")))]
mod ui;

#[cfg(all(windows, not(feature = "cli")))]
fn main() {
    if let Err(error) = ui::run() {
        ui::startup_error(&error);
    }
}

#[cfg(any(not(windows), feature = "cli"))]
fn main() -> std::process::ExitCode {
    build_master::cli(std::env::args_os().skip(1))
}
