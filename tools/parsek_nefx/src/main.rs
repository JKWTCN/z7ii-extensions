fn main() -> std::process::ExitCode {
    parsek_nefx::cli(std::env::args_os().skip(1))
}
