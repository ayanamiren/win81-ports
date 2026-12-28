#!/usr/bin/env python3
"""Redirect Win8+ imports in an official Winc code-plugin exe to
winc-win7-shim.dll, so it can load on Windows 7 / Server 2008 R2.

Targets: kernel32!SetFileInformationByHandle,
kernel32!GetSystemTimePreciseAsFileTime, bcryptprimitives!ProcessPrng.
Only the import table changes (same technique as patch_import.py,
generalized to several functions): each target's ILT entry is pointed
at an existing import name from the same descriptor, and a new
.win7imp section carries copies of all descriptors plus one shim
descriptor per target whose FirstThunk is the original IAT slot.
Descriptors are processed in order, so the shim descriptors win.

Winc itself does this at plugin launch on pre-Windows-8 systems
(crates/winc-app/src/windows/win7_plugins.rs); this script is the
same algorithm for offline preparation/testing.

Usage: patch_plugin_imports.py <plugin.exe> [output.exe]
Idempotent: an exe that already imports from winc-win7-shim.dll is
left unchanged.
"""
import struct, sys

REDIRECTS = {
    (b"kernel32.dll", b"SetFileInformationByHandle"),
    (b"kernel32.dll", b"GetSystemTimePreciseAsFileTime"),
    (b"bcryptprimitives.dll", b"ProcessPrng"),
}
SHIM = b"winc-win7-shim.dll"


def u16(d, o): return struct.unpack_from("<H", d, o)[0]
def u32(d, o): return struct.unpack_from("<I", d, o)[0]
def u64(d, o): return struct.unpack_from("<Q", d, o)[0]


def patch(data):
    assert data[:2] == b"MZ"
    pe_off = u32(data, 0x3C)
    assert data[pe_off:pe_off + 4] == b"PE\0\0"
    coff = pe_off + 4
    nsect = u16(data, coff + 2)
    opt_size = u16(data, coff + 16)
    opt = coff + 20
    assert u16(data, opt) == 0x20B, "only PE32+ (x64)"
    sect_align = u32(data, opt + 32)
    file_align = u32(data, opt + 36)
    size_image = u32(data, opt + 56)
    size_headers = u32(data, opt + 60)
    import_rva = u32(data, opt + 112 + 8)
    assert import_rva
    sect_hdr_off = opt + opt_size
    sections = []
    for i in range(nsect):
        at = sect_hdr_off + i * 40
        sections.append((u32(data, at + 8), u32(data, at + 12),
                         u32(data, at + 16), u32(data, at + 20)))

    def off(rva):
        if rva < size_headers:
            return rva
        for vsize, vaddr, raw_size, raw_ptr in sections:
            if vaddr <= rva < vaddr + max(vsize, raw_size):
                return raw_ptr + (rva - vaddr)
        raise ValueError(f"RVA {rva:#x} not in any section")

    def cstr(rva):
        o = off(rva)
        end = data.index(b"\0", o)
        return data[o:end]

    descriptors = []
    i = 0
    while True:
        at = off(import_rva + i * 20)
        desc = (u32(data, at), u32(data, at + 12), u32(data, at + 16))
        if desc == (0, 0, 0):
            break
        descriptors.append(desc)
        i += 1

    targets = []  # (func, iat_slot_rva)
    ilt_fixes = []  # (file_offset, value)
    name_fixes = []  # file offsets of descriptor DLL names to rename to SHIM
    for oft, name_rva, ft in descriptors:
        dll = cstr(name_rva).lower()
        if dll == SHIM:
            return None  # already patched
        ilt_rva = oft or ft
        entries = []  # (idx, entry, name or None for ordinal)
        idx = 0
        while True:
            entry = u64(data, off(ilt_rva + idx * 8))
            if entry == 0:
                break
            name = None if entry >> 63 else cstr((entry & 0xFFFFFFFF) + 2)
            entries.append((idx, entry, name))
            idx += 1
        hits = [(i, n) for i, _, n in entries if (dll, n) in REDIRECTS]
        if not hits:
            continue
        donor = next((e for _, e, n in entries
                      if n is not None and (dll, n) not in REDIRECTS), None)
        if donor is None:
            # Every import of this descriptor is a target (e.g.
            # bcryptprimitives.dll imports only ProcessPrng): rename
            # the descriptor's DLL to the shim in place instead.
            # The shim name must fit the original name string.
            if len(dll) < len(SHIM) or any(n is None for _, _, n in entries):
                raise ValueError(f"cannot redirect sole-import descriptor {dll}")
            name_fixes.append(off(name_rva))
            targets.extend((n, None) for _, n in hits)
        else:
            for i, n in hits:
                targets.append((n, ft + i * 8))
                ilt_fixes.append((off(ilt_rva + i * 8), donor))
    if not targets:
        return None
    slot_targets = [(f, s) for f, s in targets if s is not None]

    hdr_end = sect_hdr_off + nsect * 40
    assert hdr_end + 40 <= size_headers, "no header slack for new section"
    assert data[hdr_end:hdr_end + 40] == b"\0" * 40, "header slack not zero"

    new_va = (size_image + sect_align - 1) // sect_align * sect_align
    desc_count = len(descriptors) + len(slot_targets) + 1
    content = bytearray(desc_count * 20)
    old_off = off(import_rva)
    content[:len(descriptors) * 20] = data[old_off:old_off + len(descriptors) * 20]
    shim_ilts = []
    for func, _ in slot_targets:
        while len(content) % 8:
            content.append(0)
        ilt_rel = len(content)
        content.extend(b"\0" * 16)
        hn_rel = len(content)
        content.extend(b"\0\0" + func + b"\0")
        shim_ilts.append((ilt_rel, hn_rel))
    dll_name_rel = len(content)
    content.extend(SHIM + b"\0")
    content_size = len(content)
    for j, ((ilt_rel, hn_rel), (_, slot)) in enumerate(zip(shim_ilts, slot_targets)):
        at = (len(descriptors) + j) * 20
        struct.pack_into("<IIIII", content, at,
                         new_va + ilt_rel, 0, 0, new_va + dll_name_rel, slot)
        struct.pack_into("<Q", content, ilt_rel, new_va + hn_rel)
    raw_size = (content_size + file_align - 1) // file_align * file_align
    content.extend(b"\0" * (raw_size - len(content)))

    raw_ptr = (len(data) + file_align - 1) // file_align * file_align
    out = bytearray(data)
    out.extend(b"\0" * (raw_ptr - len(out)))
    for offset, value in ilt_fixes:
        struct.pack_into("<Q", out, offset, value)
    for offset in name_fixes:
        out[offset:offset + len(SHIM) + 1] = SHIM + b"\0"
    out[hdr_end:hdr_end + 8] = b".win7imp"
    struct.pack_into("<IIII", out, hdr_end + 8,
                     content_size, new_va, raw_size, raw_ptr)
    struct.pack_into("<I", out, hdr_end + 36, 0xC0000040)
    struct.pack_into("<H", out, coff + 2, nsect + 1)
    struct.pack_into("<I", out, opt + 56, new_va + sect_align)
    struct.pack_into("<II", out, opt + 112 + 8, new_va, content_size)
    struct.pack_into("<I", out, opt + 64, 0)
    out.extend(content)
    return bytes(out), [t[0].decode() for t in targets]


def main():
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else src
    data = open(src, "rb").read()
    result = patch(data)
    if result is None:
        print(f"{src}: nothing to patch (already patched or no targets)")
        if dst != src:
            open(dst, "wb").write(data)
        return
    out, funcs = result
    open(dst, "wb").write(out)
    print(f"{src}: redirected {', '.join(funcs)} -> {SHIM.decode()} "
          f"({len(data)} -> {len(out)} bytes)")


if __name__ == "__main__":
    main()
