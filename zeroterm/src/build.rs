fn main() {
    println!("cargo:rerun-if-changed=assets/zero-terminal.ico");

    #[cfg(windows)]
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        winresource::WindowsResource::new()
            .set_icon("assets/zero-terminal.ico")
            .set("ProductName", "Zero Terminal")
            .compile()
            .expect("Embed the Zero Terminal icon");
    }

    // Cross-compiling for Windows (GNU) from another OS: embed the icon with MinGW windres.
    #[cfg(not(windows))]
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows")
        && std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("gnu")
    {
        let out = std::path::PathBuf::from(std::env::var("OUT_DIR").unwrap());
        let manifest = std::env::var("CARGO_MANIFEST_DIR").unwrap();
        let ico = std::path::Path::new(&manifest).join("assets/zero-terminal.ico");
        let rc = out.join("zero-terminal.rc");
        std::fs::write(
            &rc,
            format!(
                "1 ICON \"{}\"\n1 VERSIONINFO\nBEGIN\n BLOCK \"StringFileInfo\"\n BEGIN\n  BLOCK \"040904B0\"\n  BEGIN\n   VALUE \"ProductName\", \"Zero Terminal\"\n   VALUE \"FileDescription\", \"Zero Terminal\"\n   VALUE \"ProductVersion\", \"0.0.1-win81.1 (Windows 8.1 build)\"\n  END\n END\n BLOCK \"VarFileInfo\"\n BEGIN\n  VALUE \"Translation\", 0x409, 1200\n END\nEND\n",
                ico.display().to_string().replace('\\', "/")
            ),
        )
        .expect("Write resource script");
        let obj = out.join("zero-terminal-res.o");
        let windres = std::env::var("WINDRES").unwrap_or_else(|_| "x86_64-w64-mingw32-windres".into());
        let status = std::process::Command::new(windres)
            .args(["--input-format=rc", "--output-format=coff", "-i"])
            .arg(&rc)
            .arg("-o")
            .arg(&obj)
            .status()
            .expect("Run windres");
        assert!(status.success(), "windres failed");
        println!("cargo:rustc-link-arg-bins={}", obj.display());
    }
}
