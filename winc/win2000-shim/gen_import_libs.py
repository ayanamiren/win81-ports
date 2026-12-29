#!/usr/bin/env python3
"""Generate link-time import libraries for w2kshim.dll / synch forwarder.

Why: patch_imports.py adds one import descriptor per redirected
function (winc.exe: 32 original + 75 slots + synch = 108). The
Win2000 loader rejects that PE ("not a valid Win32 application"),
while winc-pty.exe with 39 descriptors loads. Linking against an
import library for w2kshim.dll placed before the system libraries
makes the linker emit a single w2kshim descriptor instead.

The table below is the union of REDIRECT functions actually imported
by the i686 winc.exe (70 unique; 75 patch slots incl. 5 duplicates)
and winc-pty.exe (32), i.e. 73 unique names. Decorations are the
MinGW stdcall forms taken from the system import libraries
(libkernel32/libadvapi32/libcomctl32/libshell32/libuser32/
libws2_32/libntdll); _setjmp3 is cdecl. dlltool --kill-at makes the
import names undecorated, matching w2kshim.dll's exports, while the
archive symbols keep the _Name@N / __imp__Name@N forms that Rust
std, windows-sys and the MinGW CRT reference.

The synch trio gets its own import library for
api-ms-win-core-synch-l1-2-0.dll so the forwarder DLL is force-loaded
(std only uses WaitOnAddress if that module is already loaded).

Usage: gen_import_libs.py <outdir>   (dlltool from $DLLTOOL or PATH)
"""
import os
import subprocess
import sys

# name -> decorated def entry (stdcall @bytes; _setjmp3 is cdecl)
W2KSHIM = {
    "AcquireSRWLockExclusive": "AcquireSRWLockExclusive@4",
    "AddVectoredExceptionHandler": "AddVectoredExceptionHandler@8",
    "AttachConsole": "AttachConsole@4",
    "CancelIoEx": "CancelIoEx@8",
    "CancelSynchronousIo": "CancelSynchronousIo@4",
    "CloseTouchInputHandle": "CloseTouchInputHandle@4",
    "CompareStringOrdinal": "CompareStringOrdinal@20",
    "CreateProcessW": "CreateProcessW@40",
    "CreateSymbolicLinkW": "CreateSymbolicLinkW@12",
    "CreateWaitableTimerExW": "CreateWaitableTimerExW@16",
    "CredDeleteW": "CredDeleteW@12",
    "CredEnumerateW": "CredEnumerateW@16",
    "CredFree": "CredFree@4",
    "CredReadW": "CredReadW@16",
    "CredWriteW": "CredWriteW@8",
    "DefSubclassProc": "DefSubclassProc@16",
    "DeleteProcThreadAttributeList": "DeleteProcThreadAttributeList@4",
    "FlsAlloc": "FlsAlloc@4",
    "FlsFree": "FlsFree@4",
    "FlsSetValue": "FlsSetValue@8",
    "GetFileInformationByHandleEx": "GetFileInformationByHandleEx@16",
    "GetFinalPathNameByHandleW": "GetFinalPathNameByHandleW@16",
    "GetFullPathNameW": "GetFullPathNameW@16",
    "GetModuleHandleA": "GetModuleHandleA@4",
    "GetModuleHandleExW": "GetModuleHandleExW@12",
    "GetModuleHandleW": "GetModuleHandleW@4",
    "GetNamedPipeClientProcessId": "GetNamedPipeClientProcessId@8",
    "GetNamedPipeServerProcessId": "GetNamedPipeServerProcessId@8",
    "GetProcAddress": "GetProcAddress@8",
    "GetProcessId": "GetProcessId@4",
    "GetRawInputData": "GetRawInputData@20",
    "GetTickCount64": "GetTickCount64@0",
    "GetTouchInputInfo": "GetTouchInputInfo@16",
    "GetUserPreferredUILanguages": "GetUserPreferredUILanguages@16",
    "ILCreateFromPathW": "ILCreateFromPathW@4",
    "ILFree": "ILFree@4",
    "InitOnceBeginInitialize": "InitOnceBeginInitialize@16",
    "InitOnceComplete": "InitOnceComplete@12",
    "InitializeProcThreadAttributeList": "InitializeProcThreadAttributeList@16",
    "IsProcessDPIAware": "IsProcessDPIAware@0",
    "IsThreadAFiber": "IsThreadAFiber@0",
    "NtCreateNamedPipeFile": "NtCreateNamedPipeFile@56",
    "NtOpenFile": "NtOpenFile@24",
    "RegDeleteTreeW": "RegDeleteTreeW@8",
    "RegGetValueW": "RegGetValueW@28",
    "RegisterRawInputDevices": "RegisterRawInputDevices@12",
    "RegisterTouchWindow": "RegisterTouchWindow@8",
    "ReleaseSRWLockExclusive": "ReleaseSRWLockExclusive@4",
    "RemoveVectoredExceptionHandler": "RemoveVectoredExceptionHandler@4",
    "RemoveWindowSubclass": "RemoveWindowSubclass@12",
    "RtlCaptureContext": "RtlCaptureContext@4",
    "SHCreateItemFromParsingName": "SHCreateItemFromParsingName@16",
    "SHCreateShellItemArrayFromDataObject": "SHCreateShellItemArrayFromDataObject@12",
    "SHCreateShellItemArrayFromIDLists": "SHCreateShellItemArrayFromIDLists@12",
    "SHDoDragDrop": "SHDoDragDrop@20",
    "SHGetKnownFolderPath": "SHGetKnownFolderPath@16",
    "SHOpenFolderAndSelectItems": "SHOpenFolderAndSelectItems@16",
    "SHParseDisplayName": "SHParseDisplayName@20",
    "SetCurrentProcessExplicitAppUserModelID": "SetCurrentProcessExplicitAppUserModelID@4",
    "SetFileInformationByHandle": "SetFileInformationByHandle@16",
    "SetThreadStackGuarantee": "SetThreadStackGuarantee@4",
    "SetWindowDisplayAffinity": "SetWindowDisplayAffinity@8",
    "SetWindowSubclass": "SetWindowSubclass@16",
    "SleepConditionVariableSRW": "SleepConditionVariableSRW@16",
    "SystemFunction036": "SystemFunction036@8",
    "SystemTimeToTzSpecificLocalTime": "SystemTimeToTzSpecificLocalTime@12",
    "TryAcquireSRWLockExclusive": "TryAcquireSRWLockExclusive@4",
    "UpdateProcThreadAttribute": "UpdateProcThreadAttribute@28",
    "WakeAllConditionVariable": "WakeAllConditionVariable@4",
    "WakeConditionVariable": "WakeConditionVariable@4",
    "_setjmp3": "_setjmp3",
    "freeaddrinfo": "freeaddrinfo@4",
    "getaddrinfo": "getaddrinfo@16",
}

SYNCH = {
    "WaitOnAddress": "WaitOnAddress@12",
    "WakeByAddressSingle": "WakeByAddressSingle@4",
    "WakeByAddressAll": "WakeByAddressAll@4",
}


def make(outdir, dll, table, def_name, lib_name):
    def_path = os.path.join(outdir, def_name)
    with open(def_path, "w") as f:
        f.write(f"LIBRARY {dll}\nEXPORTS\n")
        for name in sorted(table):
            f.write(f"    {table[name]}\n")
    dlltool = os.environ.get("DLLTOOL", "i686-w64-mingw32-dlltool")
    lib_path = os.path.join(outdir, lib_name)
    subprocess.run(
        [dlltool, "-d", def_path, "-l", lib_path, "-D", dll, "--kill-at"],
        check=True,
    )
    print(f"{lib_path}: {len(table)} imports from {dll}")
    return lib_path


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "out"
    os.makedirs(outdir, exist_ok=True)
    # Cross-check the table against the patcher's REDIRECT set.
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from patch_imports import REDIRECT

    extra = set(W2KSHIM) - REDIRECT
    assert not extra, f"not in REDIRECT: {extra}"
    make(outdir, "w2kshim.dll", W2KSHIM,
         "w2kshim-import.def", "libw2kshim.a")
    make(outdir, "api-ms-win-core-synch-l1-2-0.dll", SYNCH,
         "synch-import.def", "libw2ksynch.a")


if __name__ == "__main__":
    main()
