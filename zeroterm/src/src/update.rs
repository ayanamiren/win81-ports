//! Windows 8.1 build: check the GitHub repository `ayanamiren/win81-ports` for a newer Zero Terminal.
//!
//! Shortly after start-up a background thread reads the GitHub Releases list once and looks for a
//! tag starting with [`TAG_PREFIX`] whose version is newer than this build. When one exists, the
//! title bar shows an "Update" button that opens that release's page in the browser. Nothing is
//! downloaded or replaced, and network errors are silent.
//!
//! Versions are `{upstream version}-win81.{WIN81_BUILD}`, e.g. `0.0.1-win81.1`, tagged
//! `zeroterm-v0.0.1-win81.1`.
//!
//! All addresses live in the constants below; set [`RELEASES_API`] to an empty string (or the
//! environment variable `ZERO_TERMINAL_NO_UPDATE_CHECK`) to turn the check off.

use std::sync::mpsc::{Receiver, TryRecvError, channel};
use std::time::Duration;

/// Releases list API (public repositories need no sign-in).
pub(crate) const RELEASES_API: &str =
    "https://api.github.com/repos/ayanamiren/win81-ports/releases?per_page=50";
/// Releases page; a newer release opens `{RELEASES_PAGE}/tag/{tag}`.
pub(crate) const RELEASES_PAGE: &str = "https://github.com/ayanamiren/win81-ports/releases";
/// Tag prefix of Zero Terminal releases.
pub(crate) const TAG_PREFIX: &str = "zeroterm-v";
/// Windows 8.1 release number on top of the upstream version; bump for every new release.
pub(crate) const WIN81_BUILD: u32 = 1;

/// Delay before the check so it does not compete with opening the window.
const FIRST_CHECK: Duration = Duration::from_secs(5);

/// This build's version: `{upstream version}-win81.{WIN81_BUILD}`.
pub(crate) fn current_version() -> String {
    format!("{}-win81.{WIN81_BUILD}", env!("CARGO_PKG_VERSION"))
}

/// A newer release.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct Release {
    pub(crate) version: String,
    pub(crate) tag: String,
}

impl Release {
    pub(crate) fn page(&self) -> String {
        format!("{RELEASES_PAGE}/tag/{}", self.tag)
    }
}

/// State of the background check.
#[derive(Default)]
pub(crate) struct UpdateCheck {
    started: bool,
    pending: Option<Receiver<Option<Release>>>,
    found: Option<Release>,
}

impl UpdateCheck {
    /// Starts the check on the first call; `wake` requests a repaint when the result arrives.
    pub(crate) fn start(&mut self, wake: impl Fn() + Send + 'static) {
        if self.started {
            return;
        }
        self.started = true;
        if RELEASES_API.trim().is_empty() || std::env::var_os("ZERO_TERMINAL_NO_UPDATE_CHECK").is_some() {
            return;
        }
        let (tx, rx) = channel();
        self.pending = Some(rx);
        std::thread::spawn(move || {
            std::thread::sleep(FIRST_CHECK);
            let found = fetch(RELEASES_API)
                .and_then(|body| newest(&String::from_utf8_lossy(&body), &current_version()));
            let _ = tx.send(found);
            wake();
        });
    }

    /// Collects the background result and returns the newer release, if any.
    pub(crate) fn found(&mut self) -> Option<&Release> {
        if let Some(rx) = &self.pending {
            match rx.try_recv() {
                Ok(found) => {
                    self.found = found;
                    self.pending = None;
                }
                Err(TryRecvError::Disconnected) => self.pending = None,
                Err(TryRecvError::Empty) => {}
            }
        }
        self.found.as_ref()
    }
}

/// Splits a version into its numeric core and pre-release parts.
fn parse(version: &str) -> (Vec<u64>, Vec<String>) {
    let version = version.split('+').next().unwrap_or(version);
    let (core, pre) = version.split_once('-').unwrap_or((version, ""));
    let mut core: Vec<u64> = core.split('.').map(|n| n.trim().parse().unwrap_or(0)).collect();
    core.resize(core.len().max(3), 0);
    let pre = pre.split('.').filter(|p| !p.is_empty()).map(str::to_owned).collect();
    (core, pre)
}

/// Whether `a` is newer than `b`: numeric core first, then SemVer pre-release precedence.
pub(crate) fn newer(a: &str, b: &str) -> bool {
    use std::cmp::Ordering;
    let (ac, ap) = parse(a);
    let (bc, bp) = parse(b);
    let pre = || match (ap.is_empty(), bp.is_empty()) {
        (true, true) => Ordering::Equal,
        (true, false) => Ordering::Greater,
        (false, true) => Ordering::Less,
        (false, false) => {
            for (x, y) in ap.iter().zip(&bp) {
                let order = match (x.parse::<u64>(), y.parse::<u64>()) {
                    (Ok(x), Ok(y)) => x.cmp(&y),
                    (Ok(_), Err(_)) => Ordering::Less,
                    (Err(_), Ok(_)) => Ordering::Greater,
                    _ => x.cmp(y),
                };
                if order != Ordering::Equal {
                    return order;
                }
            }
            ap.len().cmp(&bp.len())
        }
    };
    ac.cmp(&bc).then_with(pre) == Ordering::Greater
}

/// Finds the newest release in the Releases JSON whose tag starts with [`TAG_PREFIX`] and is newer
/// than `current`. Only `"tag_name"` fields are read; drafts are invisible to anonymous requests.
pub(crate) fn newest(json: &str, current: &str) -> Option<Release> {
    const KEY: &str = "\"tag_name\"";
    let mut best: Option<Release> = None;
    let mut rest = json;
    while let Some(at) = rest.find(KEY) {
        rest = &rest[at + KEY.len()..];
        let Some(value) = rest
            .trim_start()
            .strip_prefix(':')
            .map(str::trim_start)
            .and_then(|v| v.strip_prefix('"'))
        else {
            continue;
        };
        let Some(end) = value.find('"') else { break };
        let tag = &value[..end];
        let Some(version) = tag.strip_prefix(TAG_PREFIX) else {
            continue;
        };
        if !version.starts_with(|c: char| c.is_ascii_digit()) || !newer(version, current) {
            continue;
        }
        if best.as_ref().is_none_or(|b| newer(version, &b.version)) {
            best = Some(Release {
                version: version.to_owned(),
                tag: tag.to_owned(),
            });
        }
    }
    best
}

/// Opens `url` in the default browser.
pub(crate) fn open_in_browser(url: &str) {
    #[cfg(windows)]
    {
        #[link(name = "shell32")]
        unsafe extern "system" {
            fn ShellExecuteW(
                hwnd: *mut core::ffi::c_void,
                op: *const u16,
                file: *const u16,
                params: *const u16,
                dir: *const u16,
                show: i32,
            ) -> *mut core::ffi::c_void;
        }
        let wide = |s: &str| s.encode_utf16().chain(Some(0)).collect::<Vec<u16>>();
        let (op, file) = (wide("open"), wide(url));
        // SAFETY: NUL-terminated strings that outlive the call. SW_SHOWNORMAL = 1.
        unsafe {
            ShellExecuteW(
                std::ptr::null_mut(),
                op.as_ptr(),
                file.as_ptr(),
                std::ptr::null(),
                std::ptr::null(),
                1,
            );
        }
    }
    #[cfg(target_os = "macos")]
    let _ = std::process::Command::new("open").arg(url).spawn();
    #[cfg(all(unix, not(target_os = "macos")))]
    let _ = std::process::Command::new("xdg-open").arg(url).spawn();
}

/// Fetches `url`; `None` on any failure.
#[cfg(windows)]
fn fetch(url: &str) -> Option<Vec<u8>> {
    winhttp::get(url).ok()
}

/// Other systems: use `curl`.
#[cfg(not(windows))]
fn fetch(url: &str) -> Option<Vec<u8>> {
    let output = std::process::Command::new("curl")
        .args(["--fail", "--silent", "--location", "--max-time", "15"])
        .args(["--user-agent", "zero-terminal-win81"])
        .arg(url)
        .output()
        .ok()?;
    output.status.success().then_some(output.stdout)
}

/// Windows 8.1 ships no curl, so use WinHTTP (TLS 1.2 capable on 8.1). The proxy follows the system
/// (IE) settings, or an HTTP proxy from `https_proxy`/`all_proxy`.
#[cfg(windows)]
mod winhttp {
    use std::ffi::c_void;
    use std::ptr::{null, null_mut};

    #[link(name = "winhttp")]
    unsafe extern "system" {
        fn WinHttpOpen(agent: *const u16, access: u32, proxy: *const u16, bypass: *const u16, flags: u32) -> *mut c_void;
        fn WinHttpSetTimeouts(h: *mut c_void, resolve: i32, connect: i32, send: i32, receive: i32) -> i32;
        fn WinHttpSetOption(h: *mut c_void, option: u32, buffer: *const c_void, length: u32) -> i32;
        fn WinHttpConnect(h: *mut c_void, server: *const u16, port: u16, reserved: u32) -> *mut c_void;
        fn WinHttpOpenRequest(
            h: *mut c_void,
            verb: *const u16,
            object: *const u16,
            version: *const u16,
            referrer: *const u16,
            accept: *const *const u16,
            flags: u32,
        ) -> *mut c_void;
        fn WinHttpAddRequestHeaders(h: *mut c_void, headers: *const u16, length: u32, modifiers: u32) -> i32;
        fn WinHttpSendRequest(
            h: *mut c_void,
            headers: *const u16,
            headers_length: u32,
            optional: *const c_void,
            optional_length: u32,
            total_length: u32,
            context: usize,
        ) -> i32;
        fn WinHttpReceiveResponse(h: *mut c_void, reserved: *mut c_void) -> i32;
        fn WinHttpQueryHeaders(
            h: *mut c_void,
            level: u32,
            name: *const u16,
            buffer: *mut c_void,
            length: *mut u32,
            index: *mut u32,
        ) -> i32;
        fn WinHttpReadData(h: *mut c_void, buffer: *mut c_void, to_read: u32, read: *mut u32) -> i32;
        fn WinHttpCloseHandle(h: *mut c_void) -> i32;
        fn WinHttpSetCredentials(h: *mut c_void, targets: u32, scheme: u32, user: *const u16, password: *const u16, params: *mut c_void) -> i32;
    }

    const ACCESS_TYPE_DEFAULT_PROXY: u32 = 0;
    const ACCESS_TYPE_NAMED_PROXY: u32 = 3;
    const ACCESS_TYPE_AUTOMATIC_PROXY: u32 = 4;
    const OPTION_SECURE_PROTOCOLS: u32 = 84;
    const PROTOCOLS_TLS1_0_TO_1_2: u32 = 128 | 512 | 2048;
    const FLAG_SECURE: u32 = 0x0080_0000;
    const QUERY_STATUS_CODE_NUMBER: u32 = 19 | 0x2000_0000;
    const ADDREQ_FLAG_ADD: u32 = 0x2000_0000;
    const LIMIT: usize = 4 << 20;
    const AUTH_TARGET_PROXY: u32 = 1;
    const AUTH_SCHEME_BASIC: u32 = 1;

    struct Handle(*mut c_void);
    impl Drop for Handle {
        fn drop(&mut self) {
            if !self.0.is_null() {
                // SAFETY: the handle came from WinHTTP and is closed once.
                unsafe { WinHttpCloseHandle(self.0) };
            }
        }
    }

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(Some(0)).collect()
    }

    /// HTTP proxy from the environment: (`host:port`, optional user name and password).
    fn named_proxy() -> Option<(String, Option<(String, String)>)> {
        let names = ["https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"];
        let value = names.iter().find_map(|n| std::env::var(n).ok().filter(|v| !v.trim().is_empty()))?;
        parse_proxy(&value)
    }

    /// Parses `http://user:password@host:port`.
    pub(super) fn parse_proxy(value: &str) -> Option<(String, Option<(String, String)>)> {
        let value = value.trim();
        let rest = match value.split_once("://") {
            Some((scheme, rest)) if scheme.eq_ignore_ascii_case("http") => rest,
            Some(_) => return None,
            None => value,
        };
        let rest = rest.split('/').next()?;
        let (user, host) = match rest.rsplit_once('@') {
            Some((user, host)) => (Some(user), host),
            None => (None, rest),
        };
        let credentials = user.map(|user| {
            let (name, password) = user.split_once(':').unwrap_or((user, ""));
            (percent_decode(name), percent_decode(password))
        });
        (!host.is_empty()).then(|| (host.to_owned(), credentials))
    }

    fn percent_decode(text: &str) -> String {
        let bytes = text.as_bytes();
        let mut out = Vec::with_capacity(bytes.len());
        let mut i = 0;
        while i < bytes.len() {
            let hex = |b: u8| (b as char).to_digit(16);
            if bytes[i] == b'%'
                && let (Some(Some(h)), Some(Some(l))) =
                    (bytes.get(i + 1).map(|b| hex(*b)), bytes.get(i + 2).map(|b| hex(*b)))
            {
                out.push((h * 16 + l) as u8);
                i += 3;
            } else {
                out.push(bytes[i]);
                i += 1;
            }
        }
        String::from_utf8_lossy(&out).into_owned()
    }

    /// GETs an https URL and returns the body of a 2xx response.
    pub(super) fn get(url: &str) -> Result<Vec<u8>, ()> {
        let rest = url.strip_prefix("https://").ok_or(())?;
        let (host, path) = rest.find('/').map_or((rest, "/"), |at| rest.split_at(at));
        let agent = wide(&format!("ZeroTerminal/{} (Windows 8.1 build)", super::current_version()));
        // SAFETY: NUL-terminated strings outlive the calls; `Handle` closes every handle.
        unsafe {
            let proxy = named_proxy();
            let session = match &proxy {
                Some((proxy, _)) => {
                    let (proxy, bypass) = (wide(&proxy), wide("<local>"));
                    WinHttpOpen(agent.as_ptr(), ACCESS_TYPE_NAMED_PROXY, proxy.as_ptr(), bypass.as_ptr(), 0)
                }
                None => {
                    let s = WinHttpOpen(agent.as_ptr(), ACCESS_TYPE_AUTOMATIC_PROXY, null(), null(), 0);
                    if s.is_null() {
                        WinHttpOpen(agent.as_ptr(), ACCESS_TYPE_DEFAULT_PROXY, null(), null(), 0)
                    } else {
                        s
                    }
                }
            };
            let session = Handle(session);
            if session.0.is_null() {
                return Err(());
            }
            WinHttpSetTimeouts(session.0, 15_000, 15_000, 15_000, 15_000);
            let protocols = PROTOCOLS_TLS1_0_TO_1_2;
            WinHttpSetOption(session.0, OPTION_SECURE_PROTOCOLS, (&raw const protocols).cast(), 4);
            let host = wide(host);
            let connect = Handle(WinHttpConnect(session.0, host.as_ptr(), 443, 0));
            if connect.0.is_null() {
                return Err(());
            }
            let (verb, path) = (wide("GET"), wide(path));
            let request = Handle(WinHttpOpenRequest(
                connect.0,
                verb.as_ptr(),
                path.as_ptr(),
                null(),
                null(),
                null(),
                FLAG_SECURE,
            ));
            if request.0.is_null() {
                return Err(());
            }
            let headers = wide("Accept: application/vnd.github+json\r\n");
            WinHttpAddRequestHeaders(request.0, headers.as_ptr(), u32::MAX, ADDREQ_FLAG_ADD);
            // A 407 from the proxy is answered once with the credentials from the proxy URL.
            for attempt in 0..2 {
                if WinHttpSendRequest(request.0, null(), 0, null(), 0, 0, 0) == 0
                    || WinHttpReceiveResponse(request.0, null_mut()) == 0
                {
                    return Err(());
                }
                let (mut status, mut size) = (0u32, 4u32);
                if WinHttpQueryHeaders(
                    request.0,
                    QUERY_STATUS_CODE_NUMBER,
                    null(),
                    (&raw mut status).cast(),
                    &mut size,
                    null_mut(),
                ) == 0
                {
                    return Err(());
                }
                match (&proxy, status, attempt) {
                    (Some((_, Some((user, password)))), 407, 0) => {
                        let (user, password) = (wide(user), wide(password));
                        WinHttpSetCredentials(request.0, AUTH_TARGET_PROXY, AUTH_SCHEME_BASIC, user.as_ptr(), password.as_ptr(), null_mut());
                    }
                    (_, 200..=299, _) => break,
                    _ => return Err(()),
                }
            }
            let mut body = Vec::new();
            let mut chunk = vec![0u8; 64 * 1024];
            loop {
                let mut read = 0u32;
                if WinHttpReadData(request.0, chunk.as_mut_ptr().cast(), chunk.len() as u32, &mut read) == 0 {
                    return Err(());
                }
                if read == 0 {
                    return Ok(body);
                }
                body.extend_from_slice(&chunk[..read as usize]);
                if body.len() > LIMIT {
                    return Err(());
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compares_versions() {
        assert!(newer("0.0.1-win81.2", "0.0.1-win81.1"));
        assert!(newer("0.0.1-win81.10", "0.0.1-win81.9"));
        assert!(newer("0.0.2-win81.1", "0.0.1-win81.5"));
        assert!(!newer("0.0.1-win81.1", "0.0.1-win81.1"));
        assert!(!newer("0.0.1-win81.1", "0.0.1-win81.2"));
    }

    #[test]
    fn picks_newest_matching_tag() {
        let json = r#"[{"tag_name":"winc-v0.2.991-win81.3"},{"tag_name": "zeroterm-v0.0.1-win81.2"},
            {"tag_name":"zeroterm-v0.0.1-win81.3"},{"tag_name":"zeroterm-v0.0.1-win81.1"}]"#;
        let found = newest(json, "0.0.1-win81.1").unwrap();
        assert_eq!(found.tag, "zeroterm-v0.0.1-win81.3");
        assert_eq!(found.page(), "https://github.com/ayanamiren/win81-ports/releases/tag/zeroterm-v0.0.1-win81.3");
        assert_eq!(newest(json, "0.0.1-win81.3"), None);
    }

    #[cfg(windows)]
    #[test]
    fn parses_proxy_urls() {
        assert_eq!(
            winhttp::parse_proxy("http://u%40x:p@proxy:3128/"),
            Some(("proxy:3128".into(), Some(("u@x".into(), "p".into()))))
        );
        assert_eq!(winhttp::parse_proxy("socks5://h:1"), None);
    }
}
