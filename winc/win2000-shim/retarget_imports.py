#!/usr/bin/env python3
"""Retarget residual raw-dylib import descriptors to w2kshim.dll.

Linking against libw2kshim.a (gen_import_libs.py) redirects every
symbol resolved through a normal import library, but the `windows`
/ `windows-sys` crates also emit raw-dylib imports: self-contained
import descriptors baked into the rlib that bypass symbol resolution
entirely. In winc.exe those are one shell32 descriptor (8 redirected
functions + DragQueryFileW) and one kernel32 descriptor (4 redirected
+ 18 native functions).

For each such descriptor this rewrites the DLL name in place to
"w2kshim.dll" (no longer than "shell32.dll"/"kernel32.dll", and each
descriptor has its own name string). The redirected functions resolve
to the shim implementations; the native functions resolve to forwarder
exports in w2kshim.def (e.g. CloseHandle=kernel32.CloseHandle).
Descriptor count is unchanged -- unlike patch_imports.py, which adds
one descriptor per function and pushed winc.exe to 108 descriptors,
which the Win2000 loader rejects.

Usage: retarget_imports.py <in.exe> <out.exe> <w2kshim.dll>
Fails if a descriptor needing retarget imports anything w2kshim.dll
does not export, so a new raw-dylib function cannot slip through.
"""
import struct
import sys

from audit import exports
from patch_imports import PE, REDIRECT

SHIM = b"w2kshim.dll"
# Descriptors that legitimately import REDIRECT names already.
SHIM_DLLS = {"w2kshim.dll", "api-ms-win-core-synch-l1-2-0.dll"}


def main():
    src, dst, shim_path = sys.argv[1], sys.argv[2], sys.argv[3]
    shim_exports = exports(shim_path)
    assert shim_exports, f"no exports read from {shim_path}"
    data = bytearray(open(src, "rb").read())
    pe = PE(data)
    imp_rva = struct.unpack_from("<I", data, pe.opt + 96 + 8)[0]
    assert imp_rva, "no import directory"
    off = pe.rva2off(imp_rva)
    retargeted = 0
    while True:
        ilt, _ts, _fwd, name_rva, iat = struct.unpack_from("<IIIII", data, off)
        if ilt == 0 and name_rva == 0 and iat == 0:
            break
        name_off = pe.rva2off(name_rva)
        dll = pe.cstr(name_off).decode()
        names = []
        ilt_off = pe.rva2off(ilt or iat)
        i = 0
        while True:
            val = struct.unpack_from("<I", data, ilt_off + i * 4)[0]
            if val == 0:
                break
            assert not val & 0x80000000, f"{dll}: ordinal import, cannot retarget"
            names.append(pe.cstr(pe.rva2off(val) + 2).decode())
            i += 1
        if dll.lower() not in SHIM_DLLS and any(n in REDIRECT for n in names):
            missing = [n for n in names if n not in shim_exports]
            assert not missing, (
                f"{dll} descriptor imports not exported by w2kshim.dll: "
                f"{missing} (add forwarders to src/w2kshim.def)")
            assert len(SHIM) <= len(dll), f"{dll} name too short to retarget"
            data[name_off:name_off + len(dll) + 1] = (
                SHIM + b"\0" * (len(dll) + 1 - len(SHIM)))
            print(f"retarget {dll} descriptor ({len(names)} imports, "
                  f"{sum(n in REDIRECT for n in names)} redirected) "
                  f"-> w2kshim.dll")
            retargeted += 1
        off += 20
    struct.pack_into("<I", data, pe.opt + 64, 0)  # CheckSum
    open(dst, "wb").write(data)
    print(f"wrote {dst}: {retargeted} descriptor(s) retargeted")


if __name__ == "__main__":
    main()
