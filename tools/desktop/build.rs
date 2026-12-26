fn main() {
    pixelshift();
    #[cfg(target_os = "macos")]
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("macos") {
        swift();
    }
    #[cfg(windows)]
    {
        println!("cargo:rerun-if-changed=windows");
        winresource::WindowsResource::new()
            .set("FileDescription", "Z7II Tools")
            .set("ProductName", "Z7II Tools")
            .set_manifest_file("windows/app.manifest")
            .set_icon("windows/AppIcon.ico")
            .compile()
            .expect("compile Windows resources");
    }
}

// Compile the same C11 sources as z7ii_pixelshift/CMakeLists.txt. Use the
// target's baseline CPU so builds work on machines other than the runner.
fn pixelshift() {
    const CORE: &str = "../../extensions/plugins/pixel_merge/core";
    const DRIVER: &str = "../z7ii_pixelshift/src";
    let mut base = cc::Build::new();
    base.std("gnu11").include(CORE).include(DRIVER);
    #[cfg(windows)]
    base.compiler("gcc").archiver("ar");
    let windows = std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows");
    if windows {
        assert_eq!(
            std::env::var("CARGO_CFG_TARGET_ENV").unwrap(),
            "gnu",
            "Build Z7II Tools with MinGW-w64 and --target x86_64-pc-windows-gnu"
        );
    }
    for dir in [DRIVER, CORE] {
        println!("cargo:rerun-if-changed={dir}");
        let mut build = base.clone();
        for entry in std::fs::read_dir(dir).unwrap() {
            let path = entry.unwrap().path();
            if path.extension().is_some_and(|ext| ext == "c") {
                build.file(path);
            }
        }
        if dir == CORE {
            build
                .flag("-ffreestanding")
                .flag("-fno-builtin")
                .compile("ps_core");
        } else {
            build.define("main", "z7ii_pixelshift_main").compile("z7ps");
        }
    }
    if windows {
        let output = base
            .get_compiler()
            .to_command()
            .arg("-print-file-name=libwinpthread.a")
            .output()
            .expect("run MinGW-w64 GCC");
        let archive = String::from_utf8(output.stdout).unwrap();
        let archive = std::path::Path::new(archive.trim());
        assert!(
            archive.is_file(),
            "MinGW-w64 with static winpthreads is required"
        );
        println!(
            "cargo:rustc-link-search=native={}",
            archive.parent().unwrap().display()
        );
        println!("cargo:rustc-link-lib=static=winpthread");
    }
}

#[cfg(target_os = "macos")]
fn swift() {
    use std::{env, path::PathBuf, process::Command};
    println!("cargo:rerun-if-changed=macos");
    println!("cargo:rerun-if-changed=../macos/Z7IITools.swift");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let arch = match env::var("CARGO_CFG_TARGET_ARCH").unwrap().as_str() {
        "aarch64" => "arm64",
        "x86_64" => "x86_64",
        _ => panic!("unsupported Mac target"),
    };
    let compiler = || {
        let mut cmd = Command::new("xcrun");
        cmd.args(["swiftc", "-target", &format!("{arch}-apple-macosx13.0")]);
        cmd
    };
    let info = compiler().arg("-print-target-info").output().unwrap();
    let info: serde_json::Value = serde_json::from_slice(&info.stdout).unwrap();
    for path in info["paths"]["runtimeLibraryPaths"].as_array().unwrap() {
        println!("cargo:rustc-link-search=native={}", path.as_str().unwrap());
    }
    // rustc passes -nodefaultlibs. Swift's availability guards need Clang's runtime.
    let runtime = Command::new("xcrun")
        .args(["clang", "-print-file-name=libclang_rt.osx.a"])
        .output()
        .unwrap();
    println!(
        "cargo:rustc-link-arg={}",
        String::from_utf8(runtime.stdout).unwrap().trim()
    );
    println!("cargo:rustc-link-arg=-Wl,-rpath,/usr/lib/swift");
    let status = compiler()
        .args([
            "-parse-as-library",
            "-O",
            "-emit-library",
            "-static",
            "-module-name",
            "Z7IINative",
            "-import-objc-header",
            "macos/Bridge.h",
            "-module-cache-path",
        ])
        .arg(out.join("modules"))
        .args(["../macos/Z7IITools.swift", "-o"])
        .arg(out.join("libZ7IINative.a"))
        .status()
        .expect("run swiftc");
    assert!(status.success(), "SwiftUI compilation failed");
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=Z7IINative");
}
