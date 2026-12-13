//! Windows 8.1 等没有 ConPTY 的系统上的伪终端：winpty（`winpty.dll` + `winpty-agent.exe`）。
//!
//! 只在系统没有 `CreatePseudoConsole`（Windows 10 1809 以前）时使用，或者环境变量
//! `WINC_WINPTY=1` 强制使用。两个文件放在 `winc-pty.exe` 旁边，运行时加载；没有时返回
//! `Unsupported`，行为与原来相同。
//!
//! winpty 在一个隐藏的控制台里运行 shell，由代理进程把控制台的内容翻译成 VT 序列写进命名管道；
//! 输入同样经命名管道送给代理。这里把两个命名管道打开成普通的文件，交给与 ConPTY 相同的读写线程。

use std::ffi::c_void;
use std::fs::{File, OpenOptions};
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::{FromRawHandle, OwnedHandle};
use std::sync::OnceLock;

use windows_sys::Win32::Foundation::HANDLE;
use windows_sys::Win32::System::LibraryLoader::{
    GetProcAddress, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW,
};

type Err = *mut c_void;
type ConfigNew = unsafe extern "C" fn(u64, *mut Err) -> *mut c_void;
type ConfigFree = unsafe extern "C" fn(*mut c_void);
type ConfigSetSize = unsafe extern "C" fn(*mut c_void, i32, i32);
type ConfigSetMouse = unsafe extern "C" fn(*mut c_void, i32);
type Open = unsafe extern "C" fn(*const c_void, *mut Err) -> *mut c_void;
type Name = unsafe extern "C" fn(*mut c_void) -> *const u16;
type SpawnConfigNew =
    unsafe extern "C" fn(u64, *const u16, *const u16, *const u16, *const u16, *mut Err) -> *mut c_void;
type Spawn = unsafe extern "C" fn(
    *mut c_void,
    *const c_void,
    *mut HANDLE,
    *mut HANDLE,
    *mut u32,
    *mut Err,
) -> i32;
type SetSize = unsafe extern "C" fn(*mut c_void, i32, i32, *mut Err) -> i32;
type Free = unsafe extern "C" fn(*mut c_void);
type ErrorMsg = unsafe extern "C" fn(Err) -> *const u16;
type ErrorFree = unsafe extern "C" fn(Err);

const WINPTY_MOUSE_MODE_NONE: i32 = 0;
const WINPTY_SPAWN_FLAG_AUTO_SHUTDOWN: u64 = 1;

/// `winpty.dll` 里用到的函数。
pub(super) struct Lib {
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

// SAFETY: 只有函数指针，函数本身可以在任何线程调用。
unsafe impl Send for Lib {}
// SAFETY: 同上。
unsafe impl Sync for Lib {}

/// 是否强制使用 winpty（用于在 Windows 10 上排查）。
pub(super) fn forced() -> bool {
    std::env::var_os("WINC_WINPTY").is_some_and(|value| value == "1")
}

/// 加载 `winc-pty` 旁边的 `winpty.dll`；没有它或 `winpty-agent.exe` 时返回 `None`。
pub(super) fn lib() -> Option<&'static Lib> {
    static LIB: OnceLock<Option<Lib>> = OnceLock::new();
    LIB.get_or_init(load).as_ref()
}

#[allow(clippy::missing_transmute_annotations)]
fn load() -> Option<Lib> {
    let exe = std::env::current_exe().ok()?;
    let dir = exe.parent()?;
    let library = dir.join("winpty.dll");
    if !library.is_file() || !dir.join("winpty-agent.exe").is_file() {
        return None;
    }
    let path: Vec<u16> = library.as_os_str().encode_wide().chain([0]).collect();
    // SAFETY: 完整路径、以 NUL 结尾；只在库所在目录和系统目录里找依赖。模块不释放。
    let module = unsafe {
        LoadLibraryExW(
            path.as_ptr(),
            std::ptr::null_mut(),
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32,
        )
    };
    if module.is_null() {
        return None;
    }
    macro_rules! get {
        ($name:literal) => {
            // SAFETY: 模块有效，名字以 NUL 结尾；签名见 winpty 0.4 的 `winpty.h`。
            unsafe { std::mem::transmute(GetProcAddress(module, $name.as_ptr().cast())?) }
        };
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

/// 新建好的 winpty 终端。
pub(super) struct Spawned {
    /// winpty 句柄（`winpty_t*`），以整数保存，与 `HPCON` 放在同一个位置。
    pub(super) handle: isize,
    pub(super) input: File,
    pub(super) output: File,
    pub(super) process: OwnedHandle,
}

impl Lib {
    /// 取 winpty 的错误信息并释放它。
    unsafe fn error(&self, err: Err, what: &str) -> io::Error {
        if err.is_null() {
            return io::Error::other(format!("winpty: {what}"));
        }
        // SAFETY: `err` 由 winpty 返回、尚未释放；消息在释放前有效。
        let message = unsafe {
            let msg = (self.error_msg)(err);
            let text = if msg.is_null() { String::new() } else { from_wide(msg) };
            (self.error_free)(err);
            text
        };
        io::Error::other(format!("winpty: {what}: {message}"))
    }

    /// 建终端并在其中启动进程。`line`、`cwd`、`env` 都是以 NUL 结尾的 UTF-16。
    pub(super) fn spawn(
        &self,
        cols: i32,
        rows: i32,
        line: &[u16],
        cwd: &[u16],
        env: &[u16],
    ) -> io::Result<Spawned> {
        // SAFETY: 按 `winpty.h` 的约定调用；出错时各对象都释放。
        unsafe {
            let mut err: Err = std::ptr::null_mut();
            let config = (self.config_new)(0, &mut err);
            if config.is_null() {
                return Err(self.error(err, "config"));
            }
            (self.config_set_initial_size)(config, cols.max(1), rows.max(1));
            (self.config_set_mouse_mode)(config, WINPTY_MOUSE_MODE_NONE);
            let mut err: Err = std::ptr::null_mut();
            let wp = (self.open)(config, &mut err);
            (self.config_free)(config);
            if wp.is_null() {
                return Err(self.error(err, "无法启动 winpty-agent"));
            }
            let opened = (|| -> io::Result<(File, File)> {
                let conin = from_wide((self.conin_name)(wp));
                let conout = from_wide((self.conout_name)(wp));
                let input = OpenOptions::new().write(true).open(&conin)?;
                let output = OpenOptions::new().read(true).open(&conout)?;
                Ok((input, output))
            })();
            let (input, output) = match opened {
                Ok(pair) => pair,
                Err(error) => {
                    (self.free)(wp);
                    return Err(error);
                }
            };
            let mut err: Err = std::ptr::null_mut();
            let spawn_config = (self.spawn_config_new)(
                WINPTY_SPAWN_FLAG_AUTO_SHUTDOWN,
                std::ptr::null(),
                line.as_ptr(),
                cwd.as_ptr(),
                env.as_ptr(),
                &mut err,
            );
            if spawn_config.is_null() {
                (self.free)(wp);
                return Err(self.error(err, "spawn config"));
            }
            let mut process: HANDLE = std::ptr::null_mut();
            let mut create_error = 0u32;
            let mut err: Err = std::ptr::null_mut();
            let ok = (self.spawn)(
                wp,
                spawn_config,
                &mut process,
                std::ptr::null_mut(),
                &mut create_error,
                &mut err,
            );
            (self.spawn_config_free)(spawn_config);
            if ok == 0 || process.is_null() {
                (self.free)(wp);
                if create_error != 0 {
                    if !err.is_null() {
                        (self.error_free)(err);
                    }
                    return Err(io::Error::from_raw_os_error(create_error as i32));
                }
                return Err(self.error(err, "无法启动进程"));
            }
            Ok(Spawned {
                handle: wp as isize,
                input,
                output,
                process: OwnedHandle::from_raw_handle(process),
            })
        }
    }

    /// 改尺寸。
    ///
    /// # Safety
    ///
    /// `handle` 必须是 [`Self::spawn`] 返回、尚未释放的句柄。
    pub(super) unsafe fn resize(&self, handle: isize, cols: i32, rows: i32) {
        // SAFETY: 调用方保证句柄有效；不要错误对象。
        unsafe { (self.set_size)(handle as *mut c_void, cols.max(1), rows.max(1), std::ptr::null_mut()) };
    }

    /// 释放终端：代理进程退出，连着控制台的进程随之收到关闭通知，输出管道关闭。
    ///
    /// # Safety
    ///
    /// `handle` 必须是 [`Self::spawn`] 返回、尚未释放的句柄，之后不再使用。
    pub(super) unsafe fn close(&self, handle: isize) {
        // SAFETY: 调用方保证。
        unsafe { (self.free)(handle as *mut c_void) };
    }
}

/// 把以 NUL 结尾的 UTF-16 字符串转成 `String`。
unsafe fn from_wide(ptr: *const u16) -> String {
    if ptr.is_null() {
        return String::new();
    }
    let mut len = 0;
    // SAFETY: 调用方保证以 NUL 结尾。
    while unsafe { *ptr.add(len) } != 0 {
        len += 1;
    }
    // SAFETY: 上面数过的 `len` 个元素都可读。
    String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(ptr, len) })
}
