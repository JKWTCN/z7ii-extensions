fn main() {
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
