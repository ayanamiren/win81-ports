//! 更新地址：Win8.1 版从 GitHub 仓库 `ayanamiren/win81-ports` 取更新。
//!
//! Win8.1 版不使用官方的更新地址：官方发布的版本在 Windows 8.1 上打不开。所有与更新有关的地址
//! 都集中在这一个文件里：
//!
//! - [`UPDATE_CHANNELS`]：appcast 所在的目录，写法为 `名称=地址`，多个用空格分隔。appcast 文件为
//!   `{地址}/appcast-windows.xml`，放在仓库的 `updates/winc/` 下，经 raw.githubusercontent.com 读取；
//!   appcast 末尾有 EdDSA 签名，用 [`UPDATE_PUBLIC_KEY`] 核对。通道和公钥都填了才会检查更新。
//! - [`UPDATE_PUBLIC_KEY`]：用来验证 appcast 和更新包签名的 Ed25519 公钥（base64）。
//! - [`NOTES_BASE`]：更新日志所在目录，取 `{NOTES_BASE}/zh-cn.md`（英文为 `en.md`）。
//! - [`DOWNLOADS`]：下载页，便携版发现新版本时打开这里手动下载（GitHub Releases）。
//! - [`NOTES_PAGE`]：在浏览器中查看完整更新日志的页面。
//!
//! 便携版只提醒、不自动替换自身（见 `crate::updates::Delivery::Download`）。Win8.1 版的版本号为
//! `{上游版本}-win81.{WIN81_BUILD}`，例如 `0.2.991-win81.1`；对应的 Release 标签为
//! `winc-v0.2.991-win81.1`。
//!
//! 每一项都可以改成空字符串来关闭；也可以在构建时用对应的 `WINC_*` 环境变量覆盖。

/// 更新通道（appcast 所在目录）。
pub(crate) const UPDATE_CHANNELS: &str =
    "stable=https://raw.githubusercontent.com/ayanamiren/win81-ports/main/updates/winc";
/// 更新包签名公钥（Ed25519，base64）。
pub(crate) const UPDATE_PUBLIC_KEY: &str = "qhqo14rX7m95fFwZc7RzUTFFFPuqlYdPxBNxPpFfAzA=";
/// 更新日志目录。
pub(crate) const NOTES_BASE: &str =
    "https://raw.githubusercontent.com/ayanamiren/win81-ports/main/updates/winc/notes";
/// 下载页。
pub(crate) const DOWNLOADS: &str = "https://github.com/ayanamiren/win81-ports/releases";
/// 完整更新日志页。
pub(crate) const NOTES_PAGE: &str =
    "https://github.com/ayanamiren/win81-ports/blob/main/updates/winc/notes/zh-cn.md";
/// Win8.1 版在同一个上游版本上的第几次发布；每发一次新的 Win8.1 版加一。
pub(crate) const WIN81_BUILD: u32 = 1;

/// 去掉首尾空白和末尾的 `/`；为空时返回 `None`。
fn non_empty(value: &'static str) -> Option<&'static str> {
    let value = value.trim().trim_end_matches('/');
    (!value.is_empty()).then_some(value)
}

/// 返回更新通道；没有设置时为空字符串。`WINC_UPDATE_CHANNELS` 优先。
pub(crate) fn channels() -> &'static str {
    option_env!("WINC_UPDATE_CHANNELS")
        .unwrap_or(UPDATE_CHANNELS)
        .trim()
}

/// 远端主机服务进程（winc-server）的下载通道。Win8.1 仓库不发布服务进程，留空：远端功能
/// 照常提示这个构建没有服务进程，不会到更新仓库里下载不存在的文件。
#[allow(dead_code)]
pub(crate) fn server_channels() -> &'static str {
    option_env!("WINC_SERVER_CHANNELS").unwrap_or("").trim()
}

/// 返回更新包签名公钥；没有设置时返回 `None`。`WINC_UPDATE_PUBLIC_KEY` 优先。
pub(crate) fn public_key() -> Option<&'static str> {
    non_empty(option_env!("WINC_UPDATE_PUBLIC_KEY").unwrap_or(UPDATE_PUBLIC_KEY))
}

/// 更新日志目录；没有设置时返回 `None`。`WINC_UPDATE_NOTES` 优先。
pub(crate) fn notes_base() -> Option<&'static str> {
    non_empty(option_env!("WINC_UPDATE_NOTES").unwrap_or(NOTES_BASE))
}

/// 下载页；没有设置时返回 `None`。`WINC_UPDATE_DOWNLOADS` 优先。
pub(crate) fn downloads() -> Option<&'static str> {
    non_empty(option_env!("WINC_UPDATE_DOWNLOADS").unwrap_or(DOWNLOADS))
}

/// 完整更新日志页；没有设置时返回 `None`。`WINC_UPDATE_NOTES_PAGE` 优先。
pub(crate) fn notes_page() -> Option<&'static str> {
    non_empty(option_env!("WINC_UPDATE_NOTES_PAGE").unwrap_or(NOTES_PAGE))
}

/// 用来和 appcast 比较的当前版本：`{上游版本}-win81.{WIN81_BUILD}`。
pub(crate) fn current_version() -> &'static str {
    static VERSION: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    VERSION.get_or_init(|| format!("{}-win81.{WIN81_BUILD}", winc_version::VERSION))
}

/// 没有设置更新地址时显示的提示。
pub(crate) fn not_configured() -> &'static str {
    match winc_i18n::locale() {
        winc_i18n::Locale::ZhCn => "此版本未设置更新地址",
        winc_i18n::Locale::EnUs => "No update address is set for this build",
    }
}
