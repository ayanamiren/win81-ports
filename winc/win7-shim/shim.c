#include <windows.h>
/* SetFileInformationByHandle (Win8+) via NtSetInformationFile (present since NT/Win7).
   Import-table redirect target: winc-win7-shim.dll */
typedef struct { union { LONG Status; void *Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;
typedef LONG (NTAPI *PFN_NtSetInformationFile)(HANDLE, IO_STATUS_BLOCK*, void*, ULONG, ULONG);
typedef ULONG (NTAPI *PFN_RtlNtStatusToDosError)(LONG);
__declspec(dllexport) BOOL WINAPI SetFileInformationByHandle(HANDLE h, FILE_INFO_BY_HANDLE_CLASS infoClass, void *info, DWORD size)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NtSetInformationFile nt = (PFN_NtSetInformationFile)GetProcAddress(ntdll, "NtSetInformationFile");
    PFN_RtlNtStatusToDosError conv = (PFN_RtlNtStatusToDosError)GetProcAddress(ntdll, "RtlNtStatusToDosError");
    if (!nt) { SetLastError(ERROR_PROC_NOT_FOUND); return FALSE; }
    /* FILE_INFO_BY_HANDLE_CLASS values mostly match FILE_INFORMATION_CLASS,
       except: FileRenameInfo(3)->FileRenameInformation(10),
       FileDispositionInfo(4)->FileDispositionInformation(13),
       FileAllocationInfo(5)->FileAllocationInformation(19),
       FileEndOfFileInfo(6)->FileEndOfFileInformation(20),
       FileIoPriorityHintInfo(7)->FileIoPriorityHintInformation(43),
       FileRemoteProtocolInfo(8)->FileRemoteProtocolInformation(52) */
    static const ULONG map[] = {4,5,6,10,13,19,20,43,52}; /* classes >=9 are query-only / unsupported here */
    ULONG ntClass = infoClass;
    if (infoClass >= sizeof(map)/sizeof(map[0])) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    ntClass = map[infoClass];
    IO_STATUS_BLOCK iosb; iosb.Status = 0; iosb.Information = 0;
    LONG status = nt(h, &iosb, info, size, ntClass);
    if (status < 0) {
        SetLastError(conv ? conv(status) : ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p){(void)h;(void)r;(void)p;return TRUE;}
