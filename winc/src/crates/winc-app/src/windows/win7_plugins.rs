//! Windows 7 / Server 2008 R2 上运行官方 code 插件的兼容层（win81 移植版）。
//!
//! 官方插件二进制按 Windows 8 基线构建，静态导入了 2008 R2 没有的函数：
//! `api-ms-win-core-synch-l1-2-0` 的 `WaitOnAddress` 一组（Rust 标准库的
//! parking lot）、kernel32 的 `SetFileInformationByHandle` 与
//! `GetSystemTimePreciseAsFileTime`（Windows 7 客户端还缺
//! `bcryptprimitives!ProcessPrng`）。缺任何一个，加载器都拒绝启动插件。
//!
//! win7 兼容包在 `winc.exe` 旁边带着实现这些函数的 shim DLL
//! （`api-ms-win-core-synch-l1-2-0.dll`、`combase.dll`、`winc-win7-shim.dll`）。
//! 插件进程的 DLL 搜索路径不含父进程目录，所以启动插件前把程序目录加到
//! 子进程 `PATH` 最前面（系统目录里没有同名 DLL 时加载器会继续找 `PATH`）；
//! kernel32 里的函数无法用同名 DLL 冒充，改为把插件 exe 导入表里这几处
//! 改指向 `winc-win7-shim.dll`（只改导入表，不改代码逻辑，与 win7 包对
//! `winc.exe` 本身的做法相同）。插件更新后文件被替换，下次启动会重新打。
//!
//! 只在系统缺少 `SetFileInformationByHandle`（即 Windows 8 之前）且程序
//! 目录带着 shim 时生效；Windows 8.1 及以后完全不走这条路。
//! 环境变量 `WINC_WIN7_PLUGIN_SHIM=1` 可强制开启，供在 Wine 等
//! kernel32 函数齐全的环境里验证这条路径。

use std::path::Path;
use std::process::Command;

/// 插件 exe 中改指向 shim 的导入：(原 DLL, 函数名)。
const REDIRECTS: [(&str, &str); 3] = [
    ("kernel32.dll", "SetFileInformationByHandle"),
    ("kernel32.dll", "GetSystemTimePreciseAsFileTime"),
    ("bcryptprimitives.dll", "ProcessPrng"),
];

/// shim DLL 的文件名，位于 `winc.exe` 旁边。
const SHIM_DLL: &str = "winc-win7-shim.dll";

/// 系统是否缺少 Windows 8 的 `SetFileInformationByHandle`。
#[allow(unsafe_code)] // GetModuleHandleW、GetProcAddress
fn pre_windows8() -> bool {
    use windows_sys::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
    if std::env::var_os("WINC_WIN7_PLUGIN_SHIM").is_some_and(|v| v == "1") {
        return true;
    }
    let name: Vec<u16> = "kernel32.dll\0".encode_utf16().collect();
    // SAFETY: `kernel32.dll` 在每个进程中都已加载；两个名字都以 NUL 结尾，
    // 只查函数在不在。
    unsafe {
        let module = GetModuleHandleW(name.as_ptr());
        module.is_null()
            || GetProcAddress(module, c"SetFileInformationByHandle".as_ptr().cast()).is_none()
    }
}

/// 启动 code 插件前准备兼容层：`program` 是插件程序路径，`folder` 是插件
/// 目录，`command` 是已填好环境与工作目录的启动命令。
///
/// 不适用（系统够新、没带 shim、程序不在插件的 `.winc-bin` 里）时什么
/// 也不做。打补丁失败也不阻止启动：插件会像没有兼容层时一样由加载器
/// 报错，错误信息照常进入插件日志。
pub(crate) fn prepare_plugin_launch(command: &mut Command, program: &Path, folder: &Path) {
    if !pre_windows8() {
        return;
    }
    let Some(exe_dir) = std::env::current_exe()
        .ok()
        .and_then(|exe| exe.parent().map(Path::to_path_buf))
    else {
        return;
    };
    if !exe_dir.join(SHIM_DLL).is_file()
        || !exe_dir.join("api-ms-win-core-synch-l1-2-0.dll").is_file()
    {
        return;
    }
    // 只处理插件自己下载的预编译程序，不改用户 PATH 里的任意程序。
    if !program.starts_with(folder.join(".winc-bin")) {
        return;
    }
    patch_plugin_imports(program);
    // 把程序目录加到子进程 PATH 最前面，插件进程才能找到 shim DLL。
    let old_path = command
        .get_envs()
        .find(|(key, _)| key.to_string_lossy().eq_ignore_ascii_case("PATH"))
        .and_then(|(_, value)| value.map(|v| v.to_os_string()));
    let mut paths = vec![exe_dir];
    if let Some(old) = &old_path {
        paths.extend(std::env::split_paths(old));
    }
    if let Ok(joined) = std::env::join_paths(paths) {
        command.env("PATH", joined);
    }
}

/// 把插件 exe `program` 中 [`REDIRECTS`] 的导入改指向 [`SHIM_DLL`]。
/// 已打过、没有这些导入或文件结构不合预期时什么也不做。
fn patch_plugin_imports(program: &Path) {
    let Ok(bytes) = std::fs::read(program) else {
        return;
    };
    let Some(patched) = redirect_imports(&bytes) else {
        return;
    };
    // 先写临时文件再改名替换，避免写一半进程退出留下损坏的 exe。
    let temp = program.with_extension("win7patch.tmp");
    if std::fs::write(&temp, &patched).is_ok() && std::fs::rename(&temp, program).is_err() {
        let _ = std::fs::remove_file(&temp);
    }
}

/// 返回改好导入表的 PE 字节；不需要或不能改时返回 `None`。
///
/// 做法与 win7 包的 `patch_import.py` 相同并推广到多个函数：目标导入在
/// 原描述符的 ILT 里改指同描述符的第一个导入名（真实存在的导出，加载器
/// 能解析），文件末尾追加一个新节，里面放复制的全部导入描述符加每个
/// 目标函数一个 shim 描述符，其 `FirstThunk` 指向原来的 IAT 槽位。
/// 描述符按序处理，后面的 shim 描述符最终写入槽位。某描述符的导入
/// 全是目标时（如 bcryptprimitives 只导入 ProcessPrng），改为把该
/// 描述符的 DLL 名原地改成 shim 名。
fn redirect_imports(data: &[u8]) -> Option<Vec<u8>> {
    let pe = Pe::parse(data)?;
    // 收集目标导入的 IAT 槽位，并确认还没打过补丁。
    let mut targets: Vec<(&'static str, u32)> = Vec::new(); // (函数名, IAT 槽位 RVA)
    let mut ilt_fixes: Vec<usize> = Vec::new(); // 要改写的 ILT 条目文件偏移
    let mut ilt_fix_values: Vec<u64> = Vec::new();
    let mut name_fixes: Vec<usize> = Vec::new(); // 描述符 DLL 名改成 shim 的文件偏移
    let mut renamed = false;
    for desc in &pe.descriptors {
        let dll = pe.cstr_at_rva(desc.name_rva)?.to_ascii_lowercase();
        if dll == SHIM_DLL {
            return None; // 已打过补丁
        }
        let ilt_rva = if desc.original_first_thunk != 0 {
            desc.original_first_thunk
        } else {
            desc.first_thunk
        };
        // (序号, ILT 条目, 导入名；按序数导入时为 None)
        let mut entries: Vec<(u32, u64, Option<&str>)> = Vec::new();
        for index in 0..4096u32 {
            let entry = pe.read_u64_at_rva(ilt_rva.checked_add(index * 8)?)?;
            if entry == 0 {
                break;
            }
            let name = if entry >> 63 != 0 {
                None
            } else {
                Some(pe.cstr_at_rva((entry as u32).checked_add(2)?)?)
            };
            entries.push((index, entry, name));
        }
        let is_target = |name: Option<&str>| {
            name.is_some_and(|name| {
                REDIRECTS
                    .iter()
                    .any(|(want_dll, want_func)| *want_dll == dll && *want_func == name)
            })
        };
        if !entries.iter().any(|(_, _, name)| is_target(*name)) {
            continue;
        }
        // ILT 改指的“捐赠”条目：同描述符里一个非目标的真实导入名。
        let donor = entries
            .iter()
            .find(|(_, _, name)| name.is_some() && !is_target(*name))
            .map(|(_, entry, _)| *entry);
        match donor {
            Some(donor) => {
                for (index, _, name) in &entries {
                    if let Some(name) = name
                        && is_target(Some(name))
                    {
                        let func = REDIRECTS
                            .iter()
                            .find(|(_, want_func)| want_func == name)
                            .map(|(_, func)| *func)?;
                        targets.push((func, desc.first_thunk.checked_add(index * 8)?));
                        ilt_fixes.push(pe.offset_of_rva(ilt_rva.checked_add(index * 8)?)?);
                        ilt_fix_values.push(donor);
                    }
                }
            }
            None => {
                // 该描述符的导入全是目标（如 bcryptprimitives.dll 只导入
                // ProcessPrng）：把描述符的 DLL 名原地改成 shim 名，
                // 前提是 shim 名放得进原名字符串且没有按序数导入。
                if dll.len() < SHIM_DLL.len()
                    || entries.iter().any(|(_, _, name)| name.is_none())
                {
                    return None;
                }
                name_fixes.push(pe.offset_of_rva(desc.name_rva)?);
                renamed = true;
            }
        }
    }
    if targets.is_empty() && !renamed {
        return None;
    }
    // 新节头要放进现有节头之后的空隙。
    let section_headers_end = pe.section_headers_offset + pe.sections.len() * 40;
    if section_headers_end + 40 > pe.size_of_headers as usize
        || data
            .get(section_headers_end..section_headers_end + 40)
            .is_none_or(|slack| slack.iter().any(|b| *b != 0))
    {
        return None;
    }
    let sect_align = pe.section_alignment;
    let file_align = pe.file_alignment;
    let new_va = pe.size_of_image.div_ceil(sect_align) * sect_align;
    // 新节布局：描述符（原有 + 每目标一个 shim + 空终止）| ILT 与
    // hint/name 逐个排 | shim DLL 名。
    let desc_count = pe.descriptors.len() + targets.len() + 1;
    let mut content = vec![0u8; desc_count * 20];
    let old_dir_offset = pe.offset_of_rva(pe.import_dir_rva)?;
    content[..pe.descriptors.len() * 20]
        .copy_from_slice(data.get(old_dir_offset..old_dir_offset + pe.descriptors.len() * 20)?);
    let mut shim_ilts: Vec<(u32, u32)> = Vec::new(); // (ILT 相对偏移, hint/name 相对偏移)
    for (func, _) in &targets {
        if content.len() % 8 != 0 {
            content.resize(content.len() + (8 - content.len() % 8), 0);
        }
        let ilt_rel = content.len() as u32;
        content.extend_from_slice(&[0u8; 16]); // 一个条目 + 空终止
        let hn_rel = content.len() as u32;
        content.extend_from_slice(&[0u8; 2]); // hint
        content.extend_from_slice(func.as_bytes());
        content.push(0);
        shim_ilts.push((ilt_rel, hn_rel));
    }
    let dll_name_rel = content.len() as u32;
    content.extend_from_slice(SHIM_DLL.as_bytes());
    content.push(0);
    let content_size = content.len() as u32;
    for (i, ((ilt_rel, hn_rel), (_, slot_rva))) in
        shim_ilts.iter().zip(targets.iter()).enumerate()
    {
        let desc_at = (pe.descriptors.len() + i) * 20;
        write_u32(&mut content, desc_at, new_va + ilt_rel);
        write_u32(&mut content, desc_at + 12, new_va + dll_name_rel);
        write_u32(&mut content, desc_at + 16, *slot_rva);
        write_u64(&mut content, *ilt_rel as usize, u64::from(new_va + hn_rel));
    }
    let raw_size = content_size.div_ceil(file_align) * file_align;
    content.resize(raw_size as usize, 0);

    let raw_ptr = (data.len() as u32).div_ceil(file_align) * file_align;
    let mut out = data.to_vec();
    out.resize(raw_ptr as usize, 0);
    // 原 ILT 条目改指同描述符第一个导入名。
    for (offset, value) in ilt_fixes.iter().zip(ilt_fix_values.iter()) {
        write_u64(&mut out, *offset, *value);
    }
    for offset in &name_fixes {
        out[*offset..*offset + SHIM_DLL.len()].copy_from_slice(SHIM_DLL.as_bytes());
        out[*offset + SHIM_DLL.len()] = 0;
    }
    // 新节头。
    let hdr = section_headers_end;
    out[hdr..hdr + 8].copy_from_slice(b".win7imp");
    write_u32(&mut out, hdr + 8, content_size);
    write_u32(&mut out, hdr + 12, new_va);
    write_u32(&mut out, hdr + 16, raw_size);
    write_u32(&mut out, hdr + 20, raw_ptr);
    write_u32(&mut out, hdr + 36, 0xC000_0040); // INITIALIZED_DATA | READ | WRITE
    // PE 头字段。
    write_u16(
        &mut out,
        pe.coff_offset + 2,
        (pe.sections.len() + 1) as u16,
    );
    write_u32(&mut out, pe.optional_offset + 56, new_va + sect_align); // SizeOfImage
    let dd = pe.optional_offset + 112 + 8; // 导入目录项
    write_u32(&mut out, dd, new_va);
    write_u32(&mut out, dd + 4, content_size);
    write_u32(&mut out, pe.optional_offset + 64, 0); // CheckSum，用户态 exe 不校验
    out.extend_from_slice(&content);
    Some(out)
}

fn write_u16(data: &mut [u8], offset: usize, value: u16) {
    data[offset..offset + 2].copy_from_slice(&value.to_le_bytes());
}

fn write_u32(data: &mut [u8], offset: usize, value: u32) {
    data[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

fn write_u64(data: &mut [u8], offset: usize, value: u64) {
    data[offset..offset + 8].copy_from_slice(&value.to_le_bytes());
}

struct Descriptor {
    original_first_thunk: u32,
    name_rva: u32,
    first_thunk: u32,
}

struct Section {
    virtual_size: u32,
    virtual_address: u32,
    raw_size: u32,
    raw_ptr: u32,
}

/// 只读解析 PE32+ 导入表需要的字段。
struct Pe<'a> {
    data: &'a [u8],
    coff_offset: usize,
    optional_offset: usize,
    section_headers_offset: usize,
    section_alignment: u32,
    file_alignment: u32,
    size_of_image: u32,
    size_of_headers: u32,
    import_dir_rva: u32,
    sections: Vec<Section>,
    descriptors: Vec<Descriptor>,
}

impl<'a> Pe<'a> {
    fn parse(data: &'a [u8]) -> Option<Self> {
        if data.get(..2)? != b"MZ" {
            return None;
        }
        let pe_offset = read_u32(data, 0x3c)? as usize;
        if data.get(pe_offset..pe_offset + 4)? != b"PE\0\0" {
            return None;
        }
        let coff_offset = pe_offset + 4;
        let section_count = read_u16(data, coff_offset + 2)? as usize;
        let optional_size = read_u16(data, coff_offset + 16)? as usize;
        let optional_offset = coff_offset + 20;
        if read_u16(data, optional_offset)? != 0x20b {
            return None; // 只处理 PE32+（x64 插件）
        }
        let section_headers_offset = optional_offset + optional_size;
        let mut sections = Vec::new();
        for i in 0..section_count {
            let at = section_headers_offset + i * 40;
            sections.push(Section {
                virtual_size: read_u32(data, at + 8)?,
                virtual_address: read_u32(data, at + 12)?,
                raw_size: read_u32(data, at + 16)?,
                raw_ptr: read_u32(data, at + 20)?,
            });
        }
        let import_dir_rva = read_u32(data, optional_offset + 112 + 8)?;
        if import_dir_rva == 0 {
            return None;
        }
        let mut pe = Pe {
            data,
            coff_offset,
            optional_offset,
            section_headers_offset,
            section_alignment: read_u32(data, optional_offset + 32)?,
            file_alignment: read_u32(data, optional_offset + 36)?,
            size_of_image: read_u32(data, optional_offset + 56)?,
            size_of_headers: read_u32(data, optional_offset + 60)?,
            import_dir_rva,
            sections,
            descriptors: Vec::new(),
        };
        if pe.section_alignment == 0 || pe.file_alignment == 0 {
            return None;
        }
        for i in 0..512u32 {
            let at = pe.offset_of_rva(import_dir_rva.checked_add(i * 20)?)?;
            let descriptor = Descriptor {
                original_first_thunk: read_u32(data, at)?,
                name_rva: read_u32(data, at + 12)?,
                first_thunk: read_u32(data, at + 16)?,
            };
            if descriptor.original_first_thunk == 0
                && descriptor.name_rva == 0
                && descriptor.first_thunk == 0
            {
                break;
            }
            pe.descriptors.push(descriptor);
        }
        if pe.descriptors.is_empty() {
            return None;
        }
        Some(pe)
    }

    fn offset_of_rva(&self, rva: u32) -> Option<usize> {
        if rva < self.size_of_headers {
            return Some(rva as usize);
        }
        for section in &self.sections {
            let span = section.virtual_size.max(section.raw_size);
            if rva >= section.virtual_address && rva < section.virtual_address + span {
                return Some((section.raw_ptr + (rva - section.virtual_address)) as usize);
            }
        }
        None
    }

    fn read_u64_at_rva(&self, rva: u32) -> Option<u64> {
        let at = self.offset_of_rva(rva)?;
        Some(u64::from_le_bytes(
            self.data.get(at..at + 8)?.try_into().ok()?,
        ))
    }

    fn cstr_at_rva(&self, rva: u32) -> Option<&'a str> {
        let at = self.offset_of_rva(rva)?;
        let rest = self.data.get(at..)?;
        let end = rest.iter().position(|b| *b == 0)?;
        std::str::from_utf8(&rest[..end]).ok()
    }
}

fn read_u16(data: &[u8], offset: usize) -> Option<u16> {
    Some(u16::from_le_bytes(
        data.get(offset..offset + 2)?.try_into().ok()?,
    ))
}

fn read_u32(data: &[u8], offset: usize) -> Option<u32> {
    Some(u32::from_le_bytes(
        data.get(offset..offset + 4)?.try_into().ok()?,
    ))
}
