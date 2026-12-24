#!/usr/bin/env python3
"""Redirect SetFileInformationByHandle import from kernel32.dll to winc-win7-shim.dll.
Only the import table changes: original ILT entry is pointed at an existing
kernel32 name (CloseHandle), and a new import descriptor (in an appended
section) resolves the real name from the shim into the same IAT slot.
Descriptors are processed in order, so the shim descriptor (last) wins."""
import struct, sys, pefile

SRC, DST = sys.argv[1], sys.argv[2]
FUNC, SHIM = b"SetFileInformationByHandle", b"winc-win7-shim.dll"
pe = pefile.PE(SRC)
data = bytearray(open(SRC,'rb').read())

# locate target import
target = None
for entry in pe.DIRECTORY_ENTRY_IMPORT:
    if entry.dll.lower() != b'kernel32.dll': continue
    for i, imp in enumerate(entry.imports):
        if imp.name == FUNC:
            target = (entry, i, imp)
            break
assert target, "import not found"
entry, idx, imp = target
ilt_rva = entry.struct.OriginalFirstThunk
ilt_off = pe.get_offset_from_rva(ilt_rva)
iat_slot_rva = entry.struct.FirstThunk + idx*8
# point original ILT entry at first entry's hint/name (a real kernel32 export)
first_val = struct.unpack_from('<Q', data, ilt_off)[0]
struct.pack_into('<Q', data, ilt_off + idx*8, first_val)
print(f"patched ILT[{idx}] -> hint/name of first import; IAT slot RVA {iat_slot_rva:#x}")

# build new section content: descriptors + ILT + hint/name + dll name
descs = pe.DIRECTORY_ENTRY_IMPORT
old_dir_rva = pe.OPTIONAL_HEADER.DATA_DIRECTORY[1].VirtualAddress
old_dir_off = pe.get_offset_from_rva(old_dir_rva)
n = len(descs)
sect_align = pe.OPTIONAL_HEADER.SectionAlignment
file_align = pe.OPTIONAL_HEADER.FileAlignment
new_va = (pe.OPTIONAL_HEADER.SizeOfImage + sect_align - 1) // sect_align * sect_align
# layout inside new section
desc_size = (n + 2) * 20          # existing + shim + null terminator
ilt2_off_rel = desc_size
hn_off_rel = ilt2_off_rel + 16    # ILT: 1 entry + null
name_off_rel = hn_off_rel + 2 + len(FUNC) + 1
if name_off_rel % 2: name_off_rel += 1
content_size = name_off_rel + len(SHIM) + 1
raw_size = (content_size + file_align - 1) // file_align * file_align
content = bytearray(raw_size)
# copy existing descriptors verbatim
content[0:n*20] = data[old_dir_off:old_dir_off + n*20]
# shim descriptor
struct.pack_into('<IIIII', content, n*20,
                 new_va + ilt2_off_rel, 0, 0, new_va + name_off_rel, iat_slot_rva)
# ILT entry -> hint/name
struct.pack_into('<Q', content, ilt2_off_rel, new_va + hn_off_rel)
struct.pack_into('<H', content, hn_off_rel, 0)
content[hn_off_rel+2:hn_off_rel+2+len(FUNC)] = FUNC
content[name_off_rel:name_off_rel+len(SHIM)] = SHIM

# append section header (header slack checked by caller)
last = pe.sections[-1]
hdr_off = last.get_file_offset() + 40
raw_ptr = (len(data) + file_align - 1) // file_align * file_align
data.extend(b'\x00' * (raw_ptr - len(data)))
sect_hdr = struct.pack('<8sIIIIIIHHI', b'.win7imp', content_size, new_va,
                       raw_size, raw_ptr, 0, 0, 0, 0, 0xC0000040)  # INITIALIZED_DATA|READ|WRITE
data[hdr_off:hdr_off+40] = sect_hdr
data.extend(content)

# update PE header fields
def w16(off, v): struct.pack_into('<H', data, off, v)
def w32(off, v): struct.pack_into('<I', data, off, v)
w16(pe.FILE_HEADER.get_file_offset() + 2, pe.FILE_HEADER.NumberOfSections + 1)
opt = pe.OPTIONAL_HEADER.get_file_offset()
w32(opt + 56, new_va + sect_align)                    # SizeOfImage
dd = opt + 112 + 1*8                                  # import directory entry
w32(dd, new_va); w32(dd+4, content_size)
w32(opt + 64, 0)                                      # CheckSum (not enforced for user exe)
open(DST,'wb').write(data)
print(f"wrote {DST}: {len(data)} bytes, new section VA {new_va:#x}, descriptors {n}+1")
