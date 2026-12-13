//! Windows 8.1 (and other systems without ConPTY) terminal backend: winpty.
//!
//! ConPTY (`CreatePseudoConsole`) only exists from Windows 10 1809. On older systems
//! `portable-pty` panics on first use, so before opening a terminal we check whether
//! kernel32 exports it. If not, or if `ZERO_TERMINAL_WINPTY=1` is set, the terminal runs
//! through winpty instead: `winpty.dll` + `winpty-agent.exe` placed next to the exe and
//! loaded at runtime. The agent runs the shell in a hidden console and translates its
//! screen to VT sequences, sent through named pipes that we open as plain files.

use std::ffi::{OsStr, c_void};
use std::fs::{File, OpenOptions};
use std::io::{self, ErrorKind, Read, Write};
use std::os::windows::ffi::OsStrExt;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{RecvTimeoutError, channel, sync_channel};
use std::sync::{Arc, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

use anyhow::{Context, Result, anyhow};
use portable_pty::{CommandBuilder, PtySize};

use super::pty::Pty;

type Handle = *mut c_void;
type Err = *mut c_void;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetModuleHandleW(name: *const u16) -> Handle;
    fn GetProcAddress(module: Handle, name: *const u8) -> *mut c_void;
    fn LoadLibraryExW(path: *const u16, file: Handle, flags: u32) -> Handle;
    fn WaitForSingleObject(handle: Handle, millis: u32) -> u32;
    fn TerminateProcess(handle: Handle, code: u32) -> i32;
    fn CloseHandle(handle: Handle) -> i32;
}

const LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR: u32 = 0x0000_0100;
const LOAD_LIBRARY_SEARCH_SYSTEM32: u32 = 0x0000_0800;
const LOAD_WITH_ALTERED_SEARCH_PATH: u32 = 0x0000_0008;
const WAIT_OBJECT_0: u32 = 0;
const WINPTY_MOUSE_MODE_NONE: i32 = 0;
const WINPTY_SPAWN_FLAG_AUTO_SHUTDOWN: u64 = 1;

type ConfigNew = unsafe extern "C" fn(u64, *mut Err) -> *mut c_void;
type ConfigFree = unsafe extern "C" fn(*mut c_void);
type ConfigSetSize = unsafe extern "C" fn(*mut c_void, i32, i32);
type ConfigSetMouse = unsafe extern "C" fn(*mut c_void, i32);
type Open = unsafe extern "C" fn(*const c_void, *mut Err) -> *mut c_void;
type Name = unsafe extern "C" fn(*mut c_void) -> *const u16;
type SpawnConfigNew = unsafe extern "C" fn(
    u64,
    *const u16,
    *const u16,
    *const u16,
    *const u16,
    *mut Err,
) -> *mut c_void;
type Spawn =
    unsafe extern "C" fn(*mut c_void, *const c_void, *mut Handle, *mut Handle, *mut u32, *mut Err) -> i32;
type SetSize = unsafe extern "C" fn(*mut c_void, i32, i32, *mut Err) -> i32;
type Free = unsafe extern "C" fn(*mut c_void);
type ErrorMsg = unsafe extern "C" fn(Err) -> *const u16;
type ErrorFree = unsafe extern "C" fn(Err);

struct Lib {
    config_new: ConfigNew,
    config_free: ConfigFree,
    config_set_initial_size: ConfigSetSize,
    config_set_mouse_mode: ConfigSetMouse,
    open: Open,
    conin_name: Name,
    conout_name: Name,
    spawn_config_new: SpawnConfigNew,
    spawn_config_free: ConfigFree,
    spawn: Spawn,
    set_size: SetSize,
    free: Free,
    error_msg: ErrorMsg,
    error_free: ErrorFree,
}

// SAFETY: only function pointers; winpty functions may be called from any thread.
unsafe impl Send for Lib {}
// SAFETY: as above.
unsafe impl Sync for Lib {}

/// Whether the terminal must use winpty: forced by `ZERO_TERMINAL_WINPTY=1`, or the system
/// has no ConPTY (kernel32 lacks `CreatePseudoConsole`).
pub(super) fn wanted() -> bool {
    if std::env::var_os("ZERO_TERMINAL_WINPTY").is_some_and(|value| value == "1") {
        return true;
    }
    !has_conpty()
}

fn has_conpty() -> bool {
    static HAS: OnceLock<bool> = OnceLock::new();
    *HAS.get_or_init(|| {
        let name = wide(OsStr::new("kernel32.dll"));
        // SAFETY: NUL-terminated names; kernel32 is always loaded.
        unsafe {
            let module = GetModuleHandleW(name.as_ptr());
            !module.is_null() && !GetProcAddress(module, c"CreatePseudoConsole".as_ptr().cast()).is_null()
        }
    })
}

fn lib() -> Result<&'static Lib> {
    static LIB: OnceLock<Option<Lib>> = OnceLock::new();
    LIB.get_or_init(load).as_ref().ok_or_else(|| {
        anyhow!(
            "This Windows version has no ConPTY, and winpty.dll / winpty-agent.exe were not found next to zero-terminal.exe. \
             此系统没有 ConPTY，且 zero-terminal.exe 旁边找不到 winpty.dll 和 winpty-agent.exe。"
        )
    })
}

#[allow(clippy::missing_transmute_annotations)]
fn load() -> Option<Lib> {
    let exe = std::env::current_exe().ok()?;
    let dir = exe.parent()?;
    let library = dir.join("winpty.dll");
    if !library.is_file() || !dir.join("winpty-agent.exe").is_file() {
        return None;
    }
    let path = wide(library.as_os_str());
    // SAFETY: full NUL-terminated path; the module is never freed.
    let mut module = unsafe {
        LoadLibraryExW(
            path.as_ptr(),
            std::ptr::null_mut(),
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32,
        )
    };
    if module.is_null() {
        // Windows 8.1 without KB2533623 doesn't know the SEARCH flags.
        // SAFETY: as above.
        module = unsafe { LoadLibraryExW(path.as_ptr(), std::ptr::null_mut(), LOAD_WITH_ALTERED_SEARCH_PATH) };
    }
    if module.is_null() {
        return None;
    }
    macro_rules! get {
        ($name:literal) => {{
            // SAFETY: valid module, NUL-terminated name; signatures from winpty 0.4 `winpty.h`.
            let address = unsafe { GetProcAddress(module, $name.as_ptr().cast()) };
            if address.is_null() {
                return None;
            }
            // SAFETY: as above.
            unsafe { std::mem::transmute(address) }
        }};
    }
    Some(Lib {
        config_new: get!(c"winpty_config_new"),
        config_free: get!(c"winpty_config_free"),
        config_set_initial_size: get!(c"winpty_config_set_initial_size"),
        config_set_mouse_mode: get!(c"winpty_config_set_mouse_mode"),
        open: get!(c"winpty_open"),
        conin_name: get!(c"winpty_conin_name"),
        conout_name: get!(c"winpty_conout_name"),
        spawn_config_new: get!(c"winpty_spawn_config_new"),
        spawn_config_free: get!(c"winpty_spawn_config_free"),
        spawn: get!(c"winpty_spawn"),
        set_size: get!(c"winpty_set_size"),
        free: get!(c"winpty_free"),
        error_msg: get!(c"winpty_error_msg"),
        error_free: get!(c"winpty_error_free"),
    })
}

/// A raw handle or pointer that moves between threads.
#[derive(Clone, Copy)]
struct Raw(*mut c_void);
// SAFETY: winpty handles and process handles may be used from any thread.
unsafe impl Send for Raw {}

impl Lib {
    unsafe fn error(&self, err: Err, what: &str) -> anyhow::Error {
        if err.is_null() {
            return anyhow!("winpty: {what}");
        }
        // SAFETY: `err` came from winpty and is freed once here.
        let message = unsafe {
            let text = from_wide((self.error_msg)(err));
            (self.error_free)(err);
            text
        };
        anyhow!("winpty: {what}: {message}")
    }
}

/// Opens a winpty terminal running `command`, with the same channels as the ConPTY backend.
pub(super) fn spawn(command: CommandBuilder, size: PtySize, wake: impl Fn() + Send + 'static) -> Result<Pty> {
    let lib = lib()?;
    let argv = command.get_argv();
    let program = argv.first().cloned().unwrap_or_default();
    let line = command_line(argv);
    let cwd = command.get_cwd().map(|cwd| wide(cwd));
    let env = environment_block(&command);
    let cols = i32::from(size.cols).max(1);
    let rows = i32::from(size.rows).max(1);

    // SAFETY: calls follow winpty.h; every object is freed on each error path.
    let (wp, input, mut output, process) = unsafe {
        let mut err: Err = std::ptr::null_mut();
        let config = (lib.config_new)(0, &mut err);
        if config.is_null() {
            return Err(lib.error(err, "config"));
        }
        (lib.config_set_initial_size)(config, cols, rows);
        (lib.config_set_mouse_mode)(config, WINPTY_MOUSE_MODE_NONE);
        let mut err: Err = std::ptr::null_mut();
        let wp = (lib.open)(config, &mut err);
        (lib.config_free)(config);
        if wp.is_null() {
            return Err(lib.error(err, "cannot start winpty-agent.exe"));
        }
        let opened = (|| -> io::Result<(File, File)> {
            let conin = from_wide((lib.conin_name)(wp));
            let conout = from_wide((lib.conout_name)(wp));
            let input = OpenOptions::new().write(true).open(&conin)?;
            let output = OpenOptions::new().read(true).open(&conout)?;
            Ok((input, output))
        })();
        let (input, output) = match opened {
            Ok(pair) => pair,
            Err(error) => {
                (lib.free)(wp);
                return Err(error).context("Open winpty pipes");
            }
        };
        let mut err: Err = std::ptr::null_mut();
        let spawn_config = (lib.spawn_config_new)(
            WINPTY_SPAWN_FLAG_AUTO_SHUTDOWN,
            std::ptr::null(),
            line.as_ptr(),
            cwd.as_ref().map_or(std::ptr::null(), |cwd| cwd.as_ptr()),
            env.as_ptr(),
            &mut err,
        );
        if spawn_config.is_null() {
            (lib.free)(wp);
            return Err(lib.error(err, "spawn config"));
        }
        let mut process: Handle = std::ptr::null_mut();
        let mut create_error = 0u32;
        let mut err: Err = std::ptr::null_mut();
        let ok = (lib.spawn)(
            wp,
            spawn_config,
            &mut process,
            std::ptr::null_mut(),
            &mut create_error,
            &mut err,
        );
        (lib.spawn_config_free)(spawn_config);
        if ok == 0 || process.is_null() {
            (lib.free)(wp);
            if create_error != 0 {
                if !err.is_null() {
                    (lib.error_free)(err);
                }
                return Err(io::Error::from_raw_os_error(create_error as i32))
                    .with_context(|| {
                        let name = program.to_string_lossy();
                        if create_error == 2 && name == "ssh" {
                            "ssh.exe not found. Install Git for Windows 2.55.x (it includes ssh.exe). \
                             找不到 ssh.exe：Windows 8.1 没有自带 OpenSSH，请安装 Git for Windows 2.55.x。"
                                .to_owned()
                        } else {
                            format!("Start process {name}")
                        }
                    });
            }
            return Err(lib.error(err, "Start process"));
        }
        (Raw(wp), input, output, Raw(process))
    };

    let reader_done = Arc::new(AtomicBool::new(false));
    let (output_tx, output_rx) = sync_channel(32);
    {
        let reader_done = reader_done.clone();
        thread::spawn(move || {
            let mut buffer = [0; 8192];
            loop {
                match output.read(&mut buffer) {
                    Ok(0) => break,
                    Ok(count) => {
                        if output_tx.send(buffer[..count].to_vec()).is_err() {
                            break;
                        }
                        wake();
                    }
                    Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                    Err(_) => break,
                }
            }
            reader_done.store(true, Ordering::SeqCst);
            drop(output_tx);
            wake();
        });
    }

    let (input_tx, input_rx) = sync_channel::<Vec<u8>>(32);
    thread::spawn(move || {
        let mut input = input;
        for bytes in input_rx {
            if input.write_all(&bytes).and_then(|()| input.flush()).is_err() {
                break;
            }
        }
    });

    let (resize, resize_rx) = channel::<PtySize>();
    let keep_input_open = input_tx.clone();
    thread::spawn(move || {
        let (wp, process) = (wp, process);
        loop {
            // SAFETY: the process handle stays open until the end of this thread.
            if unsafe { WaitForSingleObject(process.0, 0) } == WAIT_OBJECT_0 {
                break;
            }
            match resize_rx.recv_timeout(Duration::from_millis(50)) {
                Ok(size) => {
                    let latest = resize_rx.try_iter().last().unwrap_or(size);
                    // SAFETY: `wp` is valid until freed below.
                    unsafe {
                        (lib.set_size)(
                            wp.0,
                            i32::from(latest.cols).max(1),
                            i32::from(latest.rows).max(1),
                            std::ptr::null_mut(),
                        );
                    }
                }
                Err(RecvTimeoutError::Timeout) => {}
                Err(RecvTimeoutError::Disconnected) => {
                    // SAFETY: valid process handle.
                    unsafe {
                        TerminateProcess(process.0, 1);
                        WaitForSingleObject(process.0, 2000);
                    }
                    break;
                }
            }
        }
        // Let the agent flush the last output before shutting it down.
        let deadline = Instant::now() + Duration::from_secs(2);
        while !reader_done.load(Ordering::SeqCst) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(20));
        }
        // SAFETY: freed exactly once; no other thread uses these afterwards.
        unsafe {
            (lib.free)(wp.0);
            CloseHandle(process.0);
        }
        drop(keep_input_open);
    });

    Ok(Pty {
        resize,
        input: input_tx,
        output: output_rx,
    })
}

fn wide(text: &OsStr) -> Vec<u16> {
    text.encode_wide().chain([0]).collect()
}

/// Builds a Windows command line, quoting like `CommandLineToArgvW` expects.
fn command_line(argv: &[std::ffi::OsString]) -> Vec<u16> {
    let mut line: Vec<u16> = Vec::new();
    for (index, arg) in argv.iter().enumerate() {
        if index > 0 {
            line.push(u16::from(b' '));
        }
        let arg: Vec<u16> = arg.encode_wide().collect();
        let needs_quotes = arg.is_empty()
            || arg
                .iter()
                .any(|&c| c == u16::from(b' ') || c == u16::from(b'\t') || c == u16::from(b'"'));
        if !needs_quotes {
            line.extend_from_slice(&arg);
            continue;
        }
        line.push(u16::from(b'"'));
        let mut backslashes = 0;
        for &c in &arg {
            if c == u16::from(b'\\') {
                backslashes += 1;
            } else if c == u16::from(b'"') {
                line.extend(std::iter::repeat_n(u16::from(b'\\'), backslashes * 2 + 1));
                line.push(c);
                backslashes = 0;
            } else {
                line.extend(std::iter::repeat_n(u16::from(b'\\'), backslashes));
                line.push(c);
                backslashes = 0;
            }
        }
        line.extend(std::iter::repeat_n(u16::from(b'\\'), backslashes * 2));
        line.push(u16::from(b'"'));
    }
    line.push(0);
    line
}

/// The full environment as a `KEY=VALUE\0...\0\0` block.
fn environment_block(command: &CommandBuilder) -> Vec<u16> {
    let mut block: Vec<u16> = Vec::new();
    let mut pairs: Vec<(String, String)> = command
        .iter_full_env_as_str()
        .map(|(key, value)| (key.to_owned(), value.to_owned()))
        .collect();
    pairs.sort_by_key(|(key, _)| key.to_uppercase());
    for (key, value) in pairs {
        block.extend(OsStr::new(&format!("{key}={value}")).encode_wide());
        block.push(0);
    }
    if block.is_empty() {
        block.push(0);
    }
    block.push(0);
    block
}

unsafe fn from_wide(ptr: *const u16) -> String {
    if ptr.is_null() {
        return String::new();
    }
    let mut len = 0;
    // SAFETY: caller guarantees NUL termination.
    while unsafe { *ptr.add(len) } != 0 {
        len += 1;
    }
    // SAFETY: `len` elements were just read.
    String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(ptr, len) })
}
