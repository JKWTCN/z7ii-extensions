#![cfg_attr(all(windows, not(feature = "cli")), windows_subsystem = "windows")]

#[cfg(all(windows, not(feature = "cli")))]
mod gui;

#[cfg(all(windows, not(feature = "cli")))]
fn main() {
    gui::start();
}

#[cfg(any(not(windows), feature = "cli"))]
fn main() -> std::process::ExitCode {
    ibis_nefx_repair::cli(std::env::args_os().skip(1))
}
