//! Win8.1 build smoke test: spawn cmd through the pty backend (set WINC_WINPTY=1 to force winpty).
#![allow(unsafe_code, dead_code)]
#[cfg(windows)]
#[path = "../src/helper/conpty.rs"]
mod conpty;

#[cfg(windows)]
fn main() {
    use std::time::{Duration, Instant};
    let env: Vec<(Vec<u8>, Vec<u8>)> = std::env::vars().map(|(k, v)| (k.into_bytes(), v.into_bytes())).collect();
    let args: Vec<Vec<u8>> = vec![b"/q".to_vec()];
    let cwd = std::env::current_dir().unwrap().to_string_lossy().into_owned();
    let cmd = conpty::Command {
        program: b"cmd.exe",
        argv0: b"cmd.exe",
        args: &args,
        cwd: cwd.as_bytes(),
        env: &env,
        size: winc_pty::protocol::Size { cols: 80, rows: 24, width: 640, height: 384 },
    };
    let pty = match conpty::Pty::spawn(&cmd) {
        Ok(p) => p,
        Err(e) => { println!("SPAWN ERROR: {e}"); std::process::exit(2) }
    };
    pty.resize(winc_pty::protocol::Size { cols: 100, rows: 30, width: 800, height: 480 });
    let start = Instant::now();
    std::thread::sleep(Duration::from_secs(3));
    let _ = pty.write(b"echo hi-from-pty\r");
    std::thread::sleep(Duration::from_secs(2));
    let _ = pty.write(b"cd\r");
    std::thread::sleep(Duration::from_secs(2));
    let _ = pty.write(b"exit 7\r");
    let mut out = Vec::new();
    let mut buf = [0u8; 4096];
    loop {
        match pty.read(&mut buf) {
            Ok(0) => {}
            Ok(n) => out.extend_from_slice(&buf[..n]),
            Err(_) => {}
        }
        if let Some(code) = pty.try_wait() {
            while let Ok(n) = pty.read(&mut buf) { if n == 0 { break } out.extend_from_slice(&buf[..n]) }
            println!("EXIT CODE: {code}");
            break;
        }
        if start.elapsed() > Duration::from_secs(30) { println!("TIMEOUT"); break }
        conpty::wait(Some(Duration::from_millis(100)));
    }
    println!("OUTPUT ({} bytes): {:?}", out.len(), String::from_utf8_lossy(&out));
}
#[cfg(not(windows))]
fn main() {}
