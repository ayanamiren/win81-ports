#!/usr/bin/env python3
"""Redirect selected imports of a 32-bit PE to w2kshim.dll.

kernel32/advapi32/ws2_32/msvcrt are KnownDLLs or system DLLs a same-named
file beside the exe cannot intercept, so the import table is patched:
each target function's original ILT entry is pointed at another real
export of the same DLL (so the loader still resolves it), and a new
import descriptor per function (in an appended section, processed last)
resolves the real name from w2kshim.dll into the same IAT slot.
Only the import table changes; no code bytes are touched.

Usage: patch_imports.py <in.exe> <out.exe> [func ...]
With no funcs, redirects every name in REDIRECT that the exe imports.
"""
import struct
import sys

SHIM = b"w2kshim.dll"
REDIRECT = {
    # kernel32 std foundation
    "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive",
    "TryAcquireSRWLockExclusive", "AcquireSRWLockShared",
    "ReleaseSRWLockShared", "TryAcquireSRWLockShared", "InitializeSRWLock",
    "SleepConditionVariableSRW", "SleepConditionVariableCS",
    "WakeConditionVariable", "WakeAllConditionVariable",
    "InitializeConditionVariable",
    "WaitOnAddress", "WakeByAddressSingle", "WakeByAddressAll",
    "FlsAlloc", "FlsFree", "FlsGetValue", "FlsSetValue",
    "InitOnceBeginInitialize", "InitOnceComplete", "InitOnceExecuteOnce",
    "InitOnceInitialize",
    "GetTickCount64", "GetSystemTimePreciseAsFileTime",
    "AddVectoredExceptionHandler", "RemoveVectoredExceptionHandler",
    "GetModuleHandleExW", "GetProcessId", "IsThreadAFiber",
    "SetThreadStackGuarantee", "RtlCaptureContext",
    "CompareStringOrdinal", "CreateSymbolicLinkW", "CreateWaitableTimerExW",
    "SetFileInformationByHandle", "GetFileInformationByHandleEx",
    "GetFinalPathNameByHandleW",
    "InitializeProcThreadAttributeList", "UpdateProcThreadAttribute",
    "DeleteProcThreadAttributeList",
    "CancelIoEx", "CancelSynchronousIo", "AttachConsole",
    "GetNamedPipeClientProcessId", "GetNamedPipeServerProcessId",
    "SystemTimeToTzSpecificLocalTime",
    # dynamic-load interception (keyed events / synch api-ms)
    "GetProcAddress", "GetModuleHandleA", "GetModuleHandleW",
    "CreateProcessW", "GetFullPathNameW",
    "NtOpenFile", "NtCreateNamedPipeFile",
    # advapi32 / bcryptprimitives
    "SystemFunction036", "ProcessPrng",
    # ws2_32
    "getaddrinfo", "freeaddrinfo",
    # msvcrt (XP+)
    "_setjmp3", "_strtoi64", "_strtoui64", "_wcstoi64", "_wcstoui64",
    # ---- phase 2: application layer ----
    # advapi32 (XP+/Vista)
    "CredDeleteW", "CredEnumerateW", "CredFree", "CredReadW", "CredWriteW",
    "RegDeleteTreeW", "RegGetValueW",
    # comctl32 subclassing (XP+, comctl32 6.0; Win2000 has 5.81)
    "DefSubclassProc", "RemoveWindowSubclass", "SetWindowSubclass",
    # kernel32 (Vista)
    "GetUserPreferredUILanguages",
    # shell32 (XP+/Vista; ILCreateFromPathW is not in shell32 5.0 and
    # SHParseDisplayName/ILFree are redirected too so the shell
    # version does not matter)
    "ILCreateFromPathW", "ILFree", "SHCreateItemFromParsingName",
    "SHCreateShellItemArrayFromDataObject",
    "SHCreateShellItemArrayFromIDLists", "SHDoDragDrop",
    "SHGetKnownFolderPath", "SHOpenFolderAndSelectItems",
    "SHParseDisplayName", "SetCurrentProcessExplicitAppUserModelID",
    # user32 (XP raw input, Vista DPI, Win7 touch/affinity)
    "CloseTouchInputHandle", "GetRawInputData", "GetTouchInputInfo",
    "IsProcessDPIAware", "RegisterRawInputDevices", "RegisterTouchWindow",
    "SetWindowDisplayAffinity",
}

# When every import from a DLL is redirected (comctl32: only the three
# subclass functions), the original ILT entries need a placeholder that
# is a real Win2000 export of that DLL even though the exe does not
# import it. The shim descriptor processed later overwrites the slot.
FALLBACK_PLACEHOLDER = {
    "comctl32.dll": "InitCommonControls",
    # winc.exe has a second ntdll descriptor importing only the two
    # intercepted Nt* functions.
    "ntdll.dll": "RtlNtStatusToDosError",
    # winc-pty's advapi32 descriptor imports only SystemFunction036.
    "advapi32.dll": "RegCloseKey",
    "kernel32.dll": "CloseHandle",
    "user32.dll": "DefWindowProcW",
    "shell32.dll": "DragFinish",
    "ws2_32.dll": "WSAStartup",
    "msvcrt.dll": "malloc",
}


class PE:
    def __init__(self, data):
        self.data = data
        assert data[:2] == b"MZ"
        self.pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        assert data[self.pe_off:self.pe_off + 4] == b"PE\0\0"
        self.nsect = struct.unpack_from("<H", data, self.pe_off + 6)[0]
        self.opt_size = struct.unpack_from("<H", data, self.pe_off + 20)[0]
        self.opt = self.pe_off + 24
        magic = struct.unpack_from("<H", data, self.opt)[0]
        assert magic == 0x10B, "only PE32 supported"
        self.sect_off = self.opt + self.opt_size
        self.sections = []
        for i in range(self.nsect):
            off = self.sect_off + i * 40
            vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", data, off + 8)
            self.sections.append((va, max(vsize, rawsize), rawptr, rawsize))

    def rva2off(self, rva):
        for va, size, rawptr, rawsize in self.sections:
            if va <= rva < va + size:
                return rawptr + (rva - va)
        raise ValueError(f"RVA {rva:#x} not in any section")

    def cstr(self, off):
        end = self.data.index(b"\0", off)
        return bytes(self.data[off:end])


def main():
    src, dst = sys.argv[1], sys.argv[2]
    wanted = set(sys.argv[3:]) or REDIRECT
    data = bytearray(open(src, "rb").read())
    pe = PE(data)

    imp_rva, imp_size = struct.unpack_from("<II", data, pe.opt + 96 + 8)
    assert imp_rva, "no import directory"
    # Bound imports would bypass name resolution; drop the directory.
    bound_rva = struct.unpack_from("<I", data, pe.opt + 96 + 11 * 8)[0]

    descs = []
    off = pe.rva2off(imp_rva)
    while True:
        ilt, _ts, _fwd, name_rva, iat = struct.unpack_from("<IIIII", data, off)
        if ilt == 0 and name_rva == 0 and iat == 0:
            break
        dll = pe.cstr(pe.rva2off(name_rva)).decode()
        descs.append({"ilt": ilt or iat, "iat": iat, "dll": dll, "off": off})
        off += 20

    targets = []  # (func_name, iat_slot_rva)
    fallback_patches = []  # (ilt_entry_file_offset, placeholder_name)
    for d in descs:
        ilt_off = pe.rva2off(d["ilt"])
        # Placeholder must be a real export of this DLL that is NOT itself
        # redirected (the first import alphabetically often is a target).
        first_val = None
        j = 0
        while True:
            v = struct.unpack_from("<I", data, ilt_off + j * 4)[0]
            if v == 0:
                break
            if not (v & 0x80000000):
                nm = pe.cstr(pe.rva2off(v) + 2).decode()
                if nm not in wanted:
                    first_val = v
                    break
            j += 1
        if first_val is None:
            # Every import redirected (comctl32): use a known Win2000
            # export of the DLL as placeholder; its hint/name goes in
            # the appended section, so record the ILT slots to fix up
            # once the section layout is known.
            placeholder = FALLBACK_PLACEHOLDER.get(d["dll"].lower())
            assert placeholder, f"no placeholder import in {d['dll']}"
        i = 0
        while True:
            val = struct.unpack_from("<I", data, ilt_off + i * 4)[0]
            if val == 0:
                break
            if not (val & 0x80000000):
                name = pe.cstr(pe.rva2off(val) + 2).decode()
                if name in wanted:
                    # Point original ILT at a real export so the loader
                    # resolves something real; shim descriptor (later)
                    # overwrites the IAT slot with our function.
                    if first_val is not None:
                        struct.pack_into("<I", data, ilt_off + i * 4, first_val)
                    else:
                        fallback_patches.append((ilt_off + i * 4, placeholder))
                    targets.append((name, d["iat"] + i * 4, d["dll"]))
            i += 1

    if not targets:
        print("no target imports found; copying unchanged")
        open(dst, "wb").write(data)
        return

    sect_align = struct.unpack_from("<I", data, pe.opt + 32)[0]
    file_align = struct.unpack_from("<I", data, pe.opt + 36)[0]
    size_of_image = struct.unpack_from("<I", data, pe.opt + 56)[0]
    new_va = (size_of_image + sect_align - 1) // sect_align * sect_align

    # Forced import of the synch forwarder DLL: std (win7 target) only
    # uses WaitOnAddress if api-ms-win-core-synch-l1-2-0 is already
    # loaded when its CRT initializer runs, else it falls back to NT
    # keyed events (absent on Win2000). Importing it here (into scratch
    # IAT slots in the new section) guarantees it is loaded first.
    synch_funcs = ["WaitOnAddress", "WakeByAddressSingle", "WakeByAddressAll"]
    synch_dll = b"api-ms-win-core-synch-l1-2-0.dll"

    n_old, n_new = len(descs), len(targets)
    desc_size = (n_old + n_new + 2) * 20  # + synch descriptor + terminator
    # Layout: descriptors | per-target ILT (2 dwords each) | synch ILT |
    # synch IAT (scratch) | hint/names | dll names
    ilt_rel = desc_size
    synch_ilt_rel = ilt_rel + n_new * 8
    synch_iat_rel = synch_ilt_rel + (len(synch_funcs) + 1) * 4
    hn_rel = synch_iat_rel + (len(synch_funcs) + 1) * 4
    hn_offsets = []
    cur = hn_rel
    for name, _slot, _dll in targets:
        hn_offsets.append(cur)
        cur += 2 + len(name) + 1
        if cur % 2:
            cur += 1
    synch_hn_offsets = []
    for name in synch_funcs:
        synch_hn_offsets.append(cur)
        cur += 2 + len(name) + 1
        if cur % 2:
            cur += 1
    fallback_hn = {}
    for _off, placeholder in fallback_patches:
        if placeholder not in fallback_hn:
            fallback_hn[placeholder] = cur
            cur += 2 + len(placeholder) + 1
            if cur % 2:
                cur += 1
    name_rel = cur
    synch_name_rel = name_rel + len(SHIM) + 1
    content_size = synch_name_rel + len(synch_dll) + 1
    raw_size = (content_size + file_align - 1) // file_align * file_align
    content = bytearray(raw_size)

    old_dir_off = pe.rva2off(imp_rva)
    content[0:n_old * 20] = data[old_dir_off:old_dir_off + n_old * 20]
    for j, (name, slot, _dll) in enumerate(targets):
        struct.pack_into("<IIIII", content, (n_old + j) * 20,
                         new_va + ilt_rel + j * 8, 0, 0,
                         new_va + name_rel, slot)
        struct.pack_into("<I", content, ilt_rel + j * 8, new_va + hn_offsets[j])
        struct.pack_into("<H", content, hn_offsets[j], 0)
        content[hn_offsets[j] + 2:hn_offsets[j] + 2 + len(name)] = name.encode()
    content[name_rel:name_rel + len(SHIM)] = SHIM
    # Synch forwarder descriptor (processed after the shim ones; order
    # among them does not matter, slots are disjoint).
    struct.pack_into("<IIIII", content, (n_old + n_new) * 20,
                     new_va + synch_ilt_rel, 0, 0,
                     new_va + synch_name_rel, new_va + synch_iat_rel)
    for j, name in enumerate(synch_funcs):
        struct.pack_into("<I", content, synch_ilt_rel + j * 4,
                         new_va + synch_hn_offsets[j])
        struct.pack_into("<H", content, synch_hn_offsets[j], 0)
        content[synch_hn_offsets[j] + 2:
                synch_hn_offsets[j] + 2 + len(name)] = name.encode()
    content[synch_name_rel:synch_name_rel + len(synch_dll)] = synch_dll
    for placeholder, hn in fallback_hn.items():
        struct.pack_into("<H", content, hn, 0)
        content[hn + 2:hn + 2 + len(placeholder)] = placeholder.encode()
    for ilt_entry_off, placeholder in fallback_patches:
        struct.pack_into("<I", data, ilt_entry_off,
                         new_va + fallback_hn[placeholder])

    # Append section header (needs slack after the last header).
    hdr_off = pe.sect_off + pe.nsect * 40
    assert data[hdr_off:hdr_off + 40] == b"\0" * 40, "no header slack for new section"
    raw_ptr = (len(data) + file_align - 1) // file_align * file_align
    data.extend(b"\0" * (raw_ptr - len(data)))
    sect_hdr = struct.pack("<8sIIIIIIHHI", b".w2kimp", content_size, new_va,
                           raw_size, raw_ptr, 0, 0, 0, 0, 0xC0000040)
    data[hdr_off:hdr_off + 40] = sect_hdr
    data.extend(content)

    struct.pack_into("<H", data, pe.pe_off + 6, pe.nsect + 1)
    struct.pack_into("<I", data, pe.opt + 56, new_va + sect_align)  # SizeOfImage
    struct.pack_into("<II", data, pe.opt + 96 + 8, new_va, content_size)
    if bound_rva:
        struct.pack_into("<II", data, pe.opt + 96 + 11 * 8, 0, 0)
    struct.pack_into("<I", data, pe.opt + 64, 0)  # CheckSum

    open(dst, "wb").write(data)
    for name, slot, dll in targets:
        print(f"redirect {dll}!{name} -> w2kshim.dll (IAT {slot:#x})")
    print(f"wrote {dst}: {len(data)} bytes, {n_new} redirects, "
          f"new section VA {new_va:#x}" + (", bound imports dropped" if bound_rva else ""))


if __name__ == "__main__":
    main()
