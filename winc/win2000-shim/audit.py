#!/usr/bin/env python3
"""Import audit for the Win2000 shim packages (phase 1+2).

Checks, for each PE file given:
- machine is i386, subsystem version <= 5.0
- no import of a known post-Win2000 function from a system DLL
  (the REDIRECT set from patch_imports must resolve from w2kshim.dll)
- imported DLLs all exist on Win2000 (or are w2kshim.dll)
Prints the full import list grouped by DLL and a verdict.
"""
import struct
import sys

from patch_imports import REDIRECT, PE

# Redirected in the exe for interception, but present on Win2000 itself,
# so the shim importing them from kernel32 is fine.
WIN2000_NATIVE = {"GetProcAddress", "GetModuleHandleA", "GetModuleHandleW",
                  "CreateProcessW", "GetFullPathNameW", "NtOpenFile",
                  "NtCreateNamedPipeFile"}

# Same-named shim DLLs we ship beside the exe (phase 2); imports from
# these are fine and are cross-checked against the actual exports of
# the files sitting next to the audited PE when present.
SHIM_DLLS = {
    "w2kshim.dll",
    "api-ms-win-core-synch-l1-2-0.dll",
    "api-ms-win-core-path-l1-1-0.dll",
    "api-ms-win-core-winrt-l1-1-0.dll",
    "dwmapi.dll", "combase.dll", "propsys.dll", "uxtheme.dll",
    "bcrypt.dll",
}

WIN2000_DLLS = {
    "kernel32.dll", "advapi32.dll", "ws2_32.dll", "msvcrt.dll",
    "ntdll.dll", "user32.dll", "gdi32.dll", "shell32.dll", "ole32.dll",
    "oleaut32.dll", "userenv.dll", "rpcrt4.dll", "secur32.dll",
    "winmm.dll", "version.dll", "comctl32.dll", "comdlg32.dll",
    "imm32.dll", "psapi.dll", "shlwapi.dll",
    "winhttp.dll",  # Win2000 SP3+ (5.1); no TLS 1.2, features degrade
} | SHIM_DLLS


def imports(path):
    data = open(path, "rb").read()
    pe = PE(data)
    machine = struct.unpack_from("<H", data, pe.pe_off + 4)[0]
    subsys_major, subsys_minor = struct.unpack_from("<HH", data, pe.opt + 48)
    imp_rva = struct.unpack_from("<I", data, pe.opt + 96 + 8)[0]
    result = {}
    descriptors = 0
    if imp_rva:
        off = pe.rva2off(imp_rva)
        while True:
            ilt, _ts, _fwd, name_rva, iat = struct.unpack_from("<IIIII", data, off)
            if ilt == 0 and name_rva == 0 and iat == 0:
                break
            descriptors += 1
            dll = pe.cstr(pe.rva2off(name_rva)).decode().lower()
            names = result.setdefault(dll, [])
            ilt_off = pe.rva2off(ilt or iat)
            i = 0
            while True:
                val = struct.unpack_from("<I", data, ilt_off + i * 4)[0]
                if val == 0:
                    break
                if val & 0x80000000:
                    names.append(f"ordinal#{val & 0xFFFF}")
                else:
                    names.append(pe.cstr(pe.rva2off(val) + 2).decode())
                i += 1
            off += 20
    delay_rva = struct.unpack_from("<I", data, pe.opt + 96 + 13 * 8)[0]
    return machine, (subsys_major, subsys_minor), result, delay_rva, descriptors


def exports(path):
    """Exported names of a PE, or None if it has no export directory."""
    import os
    if not os.path.exists(path):
        return None
    data = open(path, "rb").read()
    pe = PE(data)
    exp_rva = struct.unpack_from("<I", data, pe.opt + 96)[0]
    if not exp_rva:
        return set()
    off = pe.rva2off(exp_rva)
    n_names = struct.unpack_from("<I", data, off + 24)[0]
    names_rva = struct.unpack_from("<I", data, off + 32)[0]
    result = set()
    for i in range(n_names):
        name_rva = struct.unpack_from(
            "<I", data, pe.rva2off(names_rva) + i * 4)[0]
        result.add(pe.cstr(pe.rva2off(name_rva)).decode())
    return result


def main():
    ok = True
    for path in sys.argv[1:]:
        machine, subsys, imps, delay_rva, descriptors = imports(path)
        total = sum(len(v) for v in imps.values())
        # Descriptor count matters: the Win2000 loader rejected the
        # 108-descriptor patched winc.exe as "not a valid Win32
        # application" while the 39-descriptor winc-pty.exe loaded.
        print(f"\n{path}: machine={machine:#x} subsystem={subsys[0]}.{subsys[1]} "
              f"imports={total} from {len(imps)} DLLs, "
              f"{descriptors} import descriptors")
        if machine != 0x14C:
            print("  !! not i386")
            ok = False
        if subsys > (5, 0):
            print("  !! subsystem newer than 5.0")
            ok = False
        if delay_rva:
            print("  !! delay-import directory present (not audited)")
            ok = False
        for dll in sorted(imps):
            names = imps[dll]
            print(f"  {dll}: {len(names)}")
            if dll not in WIN2000_DLLS:
                print(f"  !! DLL not on Win2000: {dll}")
                ok = False
            if dll not in SHIM_DLLS:
                bad = [n for n in names if n in REDIRECT - WIN2000_NATIVE]
                for n in bad:
                    print(f"  !! post-Win2000 import {dll}!{n} not redirected")
                    ok = False
                # winc/winc-pty must get even the Win2000-native
                # intercepted functions (GetProcAddress & co.) from
                # w2kshim, or the keyed-event/synch interception is
                # bypassed for those call sites.
                import os
                if os.path.basename(path).lower() in ("winc.exe", "winc-pty.exe"):
                    for n in names:
                        if n in REDIRECT & WIN2000_NATIVE:
                            print(f"  !! intercepted import {dll}!{n} "
                                  f"not from w2kshim.dll")
                            ok = False
            if dll in SHIM_DLLS:
                # Cross-check against the shim file beside this PE.
                import os
                shim_path = os.path.join(os.path.dirname(path), dll)
                exp = exports(shim_path)
                if exp is None:
                    print(f"  ?? {dll} not beside {path}; exports unchecked")
                else:
                    missing = [n for n in names
                               if not n.startswith("ordinal#")
                               and n not in exp]
                    for n in missing:
                        print(f"  !! {dll} does not export {n}")
                        ok = False
    print("\nAUDIT:", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
