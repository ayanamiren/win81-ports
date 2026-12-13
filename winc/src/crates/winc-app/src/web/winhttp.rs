//! Win8.1 版：系统里没有 `curl.exe`（Windows 10 1803 起才自带）时，用系统的 WinHTTP 取回文件。
//!
//! 只做 [`super::fetch`] 需要的 GET：跟随重定向，TLS 1.2/1.1/1.0（Windows 8.1 的 WinHTTP 支持
//! TLS 1.2），证书由系统验证。代理：设置里填了 HTTP 代理（或环境变量 `https_proxy` 等）时用它，
//! 否则按系统（IE）的代理设置自动选择。

#![allow(unsafe_code, reason = "WinHTTP 只有 C 接口")]

use std::ffi::c_void;
use std::process::Command;
use std::ptr::{null, null_mut};

use windows_sys::Win32::Foundation::GetLastError;
use windows_sys::Win32::Networking::WinHttp::*;

use super::Failure;

/// 关闭 WinHTTP 句柄。
struct Handle(*mut c_void);

impl Drop for Handle {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: 句柄由 WinHTTP 返回，只关闭一次。
            unsafe { WinHttpCloseHandle(self.0) };
        }
    }
}

/// 以 0 结尾的 UTF-16。
fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

/// 把 `https://主机[:端口]/路径` 拆成（是否 https，主机，端口，路径）。
fn split(url: &str) -> Option<(bool, String, u16, String)> {
    let (secure, rest) = if let Some(rest) = url.strip_prefix("https://") {
        (true, rest)
    } else {
        (false, url.strip_prefix("http://")?)
    };
    let (authority, path) = rest.find('/').map_or((rest, "/"), |at| rest.split_at(at));
    let authority = authority.rsplit('@').next()?;
    let (host, port) = match authority.rsplit_once(':') {
        Some((host, port)) if !host.ends_with(']') || authority.starts_with('[') => {
            (host, port.parse().ok()?)
        }
        _ => (authority, if secure { 443 } else { 80 }),
    };
    (!host.is_empty()).then(|| (secure, host.to_owned(), port, path.to_owned()))
}

/// 设置或环境里的 HTTP 代理：（`主机:端口`，用户名和密码）；没有、或不是 HTTP 代理（如 socks）时
/// 返回 `None`。
fn named_proxy() -> Option<(String, Option<(String, String)>)> {
    let mut probe = Command::new("winc-proxy-probe");
    winc_editor::proxy::apply(&mut probe);
    let names = ["https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY", "http_proxy", "HTTP_PROXY"];
    let value = names.iter().find_map(|name| {
        let set = probe
            .get_envs()
            .find(|(key, _)| key.eq_ignore_ascii_case(name))
            .and_then(|(_, value)| value.map(|v| v.to_string_lossy().into_owned()));
        set.or_else(|| std::env::var(name).ok())
            .filter(|value| !value.trim().is_empty())
    })?;
    parse_proxy(&value)
}

/// 解析 `http://用户:密码@主机:端口` 形式的代理地址。
fn parse_proxy(value: &str) -> Option<(String, Option<(String, String)>)> {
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

/// 解码 `%xx`。
fn percent_decode(text: &str) -> String {
    let bytes = text.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        let hex = |b: u8| (b as char).to_digit(16);
        if bytes[i] == b'%'
            && let (Some(Some(h)), Some(Some(l))) = (bytes.get(i + 1).map(|b| hex(*b)), bytes.get(i + 2).map(|b| hex(*b)))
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

/// 最近一次 WinHTTP 错误对应的 [`Failure`]；`proxied` 是请求是否经过指定的代理。
fn last_failure(proxied: bool) -> Failure {
    // SAFETY: 只读取本线程的错误码。
    let code = unsafe { GetLastError() };
    match code {
        ERROR_WINHTTP_TIMEOUT => Failure::Timeout,
        ERROR_WINHTTP_SECURE_FAILURE => Failure::Certificate,
        ERROR_WINHTTP_CANNOT_CONNECT | ERROR_WINHTTP_NAME_NOT_RESOLVED if proxied => Failure::Proxy,
        ERROR_WINHTTP_CANNOT_CONNECT | ERROR_WINHTTP_NAME_NOT_RESOLVED => Failure::Network,
        // 12030 连接被中断、12031 连接被重置、12152 无效应答。
        12030 | 12031 | 12152 => Failure::Network,
        other => Failure::Other(format!("WinHTTP error {other}")),
    }
}

/// 用 WinHTTP 取回 `url`；`timeout` 秒，`limit` 是长度上限（字节）。
///
/// # Errors
///
/// 请求失败、服务器返回错误或超过上限时返回失败的原因。
pub(super) fn fetch(url: &str, timeout: u64, limit: Option<u64>) -> Result<Vec<u8>, Failure> {
    let (secure, host, port, path) = split(url).ok_or(Failure::Invalid)?;
    let agent = wide(&format!("Winc/{} (Windows 8.1 build)", winc_version::VERSION));
    let proxy = named_proxy();
    let proxied = proxy.is_some();
    // SAFETY: 传给 WinHTTP 的字符串都以 0 结尾，在调用期间有效；句柄由 `Handle` 关闭。
    unsafe {
        let session = match &proxy {
            Some((proxy, _)) => {
                let proxy = wide(proxy);
                let bypass = wide("<local>");
                WinHttpOpen(agent.as_ptr(), WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.as_ptr(), bypass.as_ptr(), 0)
            }
            None => {
                // 按系统代理设置自动选择（Windows 8.1 起）；不支持时退回默认设置。
                let session =
                    WinHttpOpen(agent.as_ptr(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, null(), null(), 0);
                if session.is_null() {
                    WinHttpOpen(agent.as_ptr(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, null(), null(), 0)
                } else {
                    session
                }
            }
        };
        let session = Handle(session);
        if session.0.is_null() {
            return Err(last_failure(proxied));
        }
        let ms = i32::try_from(timeout.saturating_mul(1000)).unwrap_or(i32::MAX);
        WinHttpSetTimeouts(session.0, ms, ms, ms, ms);
        let protocols: u32 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1
            | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1
            | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(
            session.0,
            WINHTTP_OPTION_SECURE_PROTOCOLS,
            (&raw const protocols).cast(),
            4,
        );
        let host_w = wide(&host);
        let connect = Handle(WinHttpConnect(session.0, host_w.as_ptr(), port, 0));
        if connect.0.is_null() {
            return Err(last_failure(proxied));
        }
        let verb = wide("GET");
        let path_w = wide(&path);
        let flags = if secure { WINHTTP_FLAG_SECURE } else { 0 };
        let request = Handle(WinHttpOpenRequest(
            connect.0,
            verb.as_ptr(),
            path_w.as_ptr(),
            null(),
            null(),
            null(),
            flags,
        ));
        if request.0.is_null() {
            return Err(last_failure(proxied));
        }
        // 代理要求认证（407）时，用代理地址里的用户名和密码（Basic）重发一次。
        let mut status: u32 = 0;
        for attempt in 0..2 {
            if WinHttpSendRequest(request.0, null(), 0, null(), 0, 0, 0) == 0
                || WinHttpReceiveResponse(request.0, null_mut()) == 0
            {
                return Err(last_failure(proxied));
            }
            let mut size: u32 = 4;
            if WinHttpQueryHeaders(
                request.0,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                null(),
                (&raw mut status).cast(),
                &mut size,
                null_mut(),
            ) == 0
            {
                return Err(last_failure(proxied));
            }
            match (&proxy, status, attempt) {
                (Some((_, Some((user, password)))), 407, 0) => {
                    let (user, password) = (wide(user), wide(password));
                    WinHttpSetCredentials(
                        request.0,
                        WINHTTP_AUTH_TARGET_PROXY,
                        WINHTTP_AUTH_SCHEME_BASIC,
                        user.as_ptr(),
                        password.as_ptr(),
                        null_mut(),
                    );
                }
                _ => break,
            }
        }
        match status {
            200..=299 => {}
            407 => return Err(Failure::ProxyAuth),
            _ => return Err(Failure::Server),
        }
        let mut body = Vec::new();
        let mut chunk = vec![0u8; 64 * 1024];
        loop {
            let mut read: u32 = 0;
            if WinHttpReadData(request.0, chunk.as_mut_ptr().cast(), chunk.len() as u32, &mut read) == 0 {
                return Err(last_failure(proxied));
            }
            if read == 0 {
                break;
            }
            body.extend_from_slice(&chunk[..read as usize]);
            if limit.is_some_and(|limit| body.len() as u64 > limit) {
                return Err(Failure::Invalid);
            }
        }
        Ok(body)
    }
}

#[cfg(test)]
mod tests {
    use super::split;

    #[test]
    fn splits_urls() {
        assert_eq!(
            split("https://raw.githubusercontent.com/a/b/main/x.xml"),
            Some((true, "raw.githubusercontent.com".into(), 443, "/a/b/main/x.xml".into()))
        );
        assert_eq!(split("http://h:8080"), Some((false, "h".into(), 8080, "/".into())));
        assert_eq!(split("ftp://h/"), None);
        assert_eq!(
            super::parse_proxy("http://u%40x:p%3Aw@proxy:3128/"),
            Some(("proxy:3128".into(), Some(("u@x".into(), "p:w".into()))))
        );
        assert_eq!(super::parse_proxy("127.0.0.1:7890"), Some(("127.0.0.1:7890".into(), None)));
        assert_eq!(super::parse_proxy("socks5://127.0.0.1:7890"), None);
    }
}
