#![cfg_attr(windows, windows_subsystem = "windows")]

mod app;
mod card;
mod jobs;
mod pixelshift;
#[cfg(target_os = "macos")]
#[path = "macos.rs"]
mod platform;
#[cfg(windows)]
#[path = "windows.rs"]
mod platform;
mod ui;

use std::process::ExitCode;

fn main() -> ExitCode {
    let mut args = std::env::args_os().skip(1);
    let Some(command) = args.next() else {
        return platform::run();
    };
    #[cfg(windows)]
    platform::attach_console();
    match command.to_str() {
        Some("lut" | "cube-to-lut") => cube_to_lut::cli(args),
        Some("repair" | "ibis-nefx-repair") => ibis_nefx_repair::cli(args),
        Some("merge" | "parsek-nefx") => parsek_nefx::cli(args),
        Some("pixelshift" | "z7ii-pixelshift") => pixelshift::cli(args),
        Some("host" | "build-master") => build_master::cli(args),
        Some("video" | "zrv-cinemadng") => match zrv_cinemadng::cli::run(args) {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => {
                eprintln!("ZRV: {error}");
                ExitCode::FAILURE
            }
        },
        Some("--help" | "-h") => {
            println!(
                "Usage: z7ii-tools [host|lut|merge|video|repair|pixelshift] [OPTIONS]\nLaunch without arguments for the desktop interface. Use <command> --help for options."
            );
            ExitCode::SUCCESS
        }
        #[cfg(target_os = "macos")]
        Some(arg) if arg.starts_with("-psn_") || arg.starts_with("-Apple") => platform::run(),
        _ => {
            eprintln!("Unknown command. Run z7ii-tools --help.");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests;
