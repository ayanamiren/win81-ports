//! 更新地址，暂时留空，以后可填自己的。
//!
//! Win8.1 版不使用官方的更新地址：官方发布的版本在 Windows 8.1 上打不开。所有与更新有关的地址
//! 都集中在这一个文件里，留空时：不检查更新、不读取更新日志、不打开下载页，相关入口隐藏或提示
//! 「此版本未设置更新地址」，不会发出任何网络请求。
//!
//! 以后要启用，在下面填上自己的地址即可（也可以在构建时用环境变量覆盖）：
//! - [`UPDATE_BASE`]：发布站点的根地址，例如 `https://example.com`。更新日志取
//!   `{UPDATE_BASE}/releases/notes/zh-cn.md`（英文为 `en.md`），下载页为
//!   `{UPDATE_BASE}/downloads`（中文为 `{UPDATE_BASE}/zh-cn/downloads`），完整更新日志页为下载页
//!   加 `#changelog`。
//! - [`UPDATE_CHANNELS`]：更新通道，写法为 `名称=地址`，多个用空格分隔，例如
//!   `stable=https://example.com/releases/stable/`；远端主机的服务进程也从第一个通道下载。
//! - [`UPDATE_PUBLIC_KEY`]：用来验证更新包签名的 EdDSA 公钥。通道和公钥都填了才会检查更新。

// 更新地址，暂时留空，以后可填自己的。
pub(crate) const UPDATE_BASE: &str = "";
// 更新通道，暂时留空，以后可填自己的。
pub(crate) const UPDATE_CHANNELS: &str = "";
// 更新包签名公钥，暂时留空，以后可填自己的。
pub(crate) const UPDATE_PUBLIC_KEY: &str = "";

/// 返回发布站点的根地址（去掉末尾的 `/`）；没有设置时返回 `None`。
///
/// 构建时的环境变量 `WINC_UPDATE_BASE` 优先于 [`UPDATE_BASE`]。
pub(crate) fn base() -> Option<&'static str> {
    let base = option_env!("WINC_UPDATE_BASE")
        .unwrap_or(UPDATE_BASE)
        .trim()
        .trim_end_matches('/');
    (!base.is_empty()).then_some(base)
}

/// 返回更新通道；没有设置时为空字符串。
///
/// 构建时的环境变量 `WINC_UPDATE_CHANNELS` 优先于 [`UPDATE_CHANNELS`]。
pub(crate) fn channels() -> &'static str {
    option_env!("WINC_UPDATE_CHANNELS")
        .unwrap_or(UPDATE_CHANNELS)
        .trim()
}

/// 返回更新包签名公钥；没有设置时返回 `None`。
///
/// 构建时的环境变量 `WINC_UPDATE_PUBLIC_KEY` 优先于 [`UPDATE_PUBLIC_KEY`]。
pub(crate) fn public_key() -> Option<&'static str> {
    let key = option_env!("WINC_UPDATE_PUBLIC_KEY")
        .unwrap_or(UPDATE_PUBLIC_KEY)
        .trim();
    (!key.is_empty()).then_some(key)
}

/// 没有设置更新地址时显示的提示。
pub(crate) fn not_configured() -> &'static str {
    match winc_i18n::locale() {
        winc_i18n::Locale::ZhCn => "此版本未设置更新地址",
        winc_i18n::Locale::EnUs => "No update address is set for this build",
    }
}
