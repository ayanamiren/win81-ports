//! 构建脚本：把应用图标和版本信息嵌入 Windows 的 `winc.exe`，文件管理器、右键「打开方式」、
//! 文件关联和任务栏都从这里读取图标与应用名称。

#[path = "build_icon.rs"]
mod build_icon;

use std::env::var;
use std::path::Path;

/// 图标组的资源编号，运行时按此编号加载窗口图标（见 `App::resumed`）。
const ICON_GROUP: u16 = 1;
/// 应用图标的路径，相对于本 crate 的目录。
const ICO: &str = "../winc-app/assets/winc.ico";
/// 产品版本号文件的路径，相对于本 crate 的目录。
const VERSION: &str = "../../VERSION";

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=build_icon.rs");
    println!("cargo:rerun-if-changed={ICO}");
    println!("cargo:rerun-if-changed={VERSION}");

    let windows = var("CARGO_CFG_TARGET_OS").is_ok_and(|os| os == "windows");
    let msvc = windows && var("CARGO_CFG_TARGET_ENV").is_ok_and(|env| env == "msvc");
    let gnu = windows && var("CARGO_CFG_TARGET_ENV").is_ok_and(|env| env == "gnu");
    if gnu {
        gnu_resources();
        return;
    }
    if !msvc {
        return;
    }
    let ico = std::fs::read(ICO).expect("读取应用图标");
    let version = std::fs::read_to_string(VERSION).expect("读取产品版本号");
    let res =
        build_icon::app_resources(&ico, ICON_GROUP, version.trim()).expect("生成 Windows 资源");
    let out = Path::new(&var("OUT_DIR").expect("Cargo 总是设置 OUT_DIR")).join("winc.res");
    std::fs::write(&out, res).expect("写入资源文件");
    println!("cargo:rustc-link-arg-bin=winc={}", out.display());
}

/// Win8.1 移植（`*-windows-gnu` 目标）：用 MinGW 的 windres 把图标和版本信息编成 COFF 目标文件，
/// 链接进 `winc.exe`。图标组编号与 MSVC 路径相同（[`ICON_GROUP`]），运行时照常加载窗口图标。
/// windres 取自环境变量 `WINDRES`，未设置时用 `x86_64-w64-mingw32-windres`。
fn gnu_resources() {
    println!("cargo:rerun-if-env-changed=WINDRES");
    let out_dir = Path::new(&var("OUT_DIR").expect("Cargo 总是设置 OUT_DIR")).to_path_buf();
    let ico = std::fs::canonicalize(ICO).expect("找到应用图标");
    let ico = ico.to_string_lossy().replace('\\', "/");
    println!("cargo:rerun-if-changed=../../VERSION");
    let version = std::fs::read_to_string("../../VERSION")
        .map(|v| v.trim().to_string())
        .unwrap_or_else(|_| "0.0.0".into());
    let mut nums: Vec<u16> = version
        .split(|c: char| !c.is_ascii_digit())
        .filter(|s| !s.is_empty())
        .take(4)
        .map(|s| s.parse().unwrap_or(0))
        .collect();
    nums.resize(4, 0);
    let commas = format!("{},{},{},{}", nums[0], nums[1], nums[2], nums[3]);
    let rc = format!(
        "#pragma code_page(65001)\n\
         {ICON_GROUP} ICON \"{ico}\"\n\
         1 VERSIONINFO\n\
         FILEVERSION {commas}\n\
         PRODUCTVERSION {commas}\n\
         FILEOS 0x40004\n\
         FILETYPE 0x1\n\
         BEGIN\n\
           BLOCK \"StringFileInfo\"\n\
           BEGIN\n\
             BLOCK \"040904B0\"\n\
             BEGIN\n\
               VALUE \"CompanyName\", \"DEEIX\"\n\
               VALUE \"FileDescription\", \"Winc\"\n\
               VALUE \"FileVersion\", \"{version}\"\n\
               VALUE \"InternalName\", \"winc\"\n\
               VALUE \"OriginalFilename\", \"winc.exe\"\n\
               VALUE \"ProductName\", \"Winc\"\n\
               VALUE \"ProductVersion\", \"{version} (Windows 8.1 build)\"\n\
             END\n\
           END\n\
           BLOCK \"VarFileInfo\"\n\
           BEGIN\n\
             VALUE \"Translation\", 0x409, 1200\n\
           END\n\
         END\n"
    );
    let rc_path = out_dir.join("winc.rc");
    std::fs::write(&rc_path, rc).expect("写入资源脚本");
    let obj = out_dir.join("winc_res.o");
    let windres = var("WINDRES").unwrap_or_else(|_| "x86_64-w64-mingw32-windres".into());
    let status = std::process::Command::new(&windres)
        .arg("-O")
        .arg("coff")
        .arg("-i")
        .arg(&rc_path)
        .arg("-o")
        .arg(&obj)
        .status()
        .expect("运行 windres");
    assert!(status.success(), "windres 编译资源失败");
    println!("cargo:rustc-link-arg-bin=winc={}", obj.display());
}
