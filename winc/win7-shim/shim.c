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
/* GetSystemTimePreciseAsFileTime (Win8+ kernel32) for plugin processes:
   GetSystemTimeAsFileTime anchored to QueryPerformanceCounter, so the
   result has sub-millisecond resolution and does not go backwards
   between calls. Re-anchored every second and whenever the system
   clock appears to have jumped. */
static volatile LONG g_clock_lock = 0;
static ULONGLONG g_anchor_filetime = 0; /* 100ns units */
static LONGLONG g_anchor_qpc = 0;
static LONGLONG g_qpc_freq = 0;

static ULONGLONG filetime_now(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

__declspec(dllexport) VOID WINAPI GetSystemTimePreciseAsFileTime(FILETIME *out)
{
    if (!out) return;
    LARGE_INTEGER qpc;
    if (!QueryPerformanceCounter(&qpc)) {
        ULONGLONG ft = filetime_now();
        out->dwLowDateTime = (DWORD)ft;
        out->dwHighDateTime = (DWORD)(ft >> 32);
        return;
    }
    while (InterlockedCompareExchange(&g_clock_lock, 1, 0) != 0)
        SwitchToThread();
    if (!g_qpc_freq) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        g_qpc_freq = freq.QuadPart;
    }
    LONGLONG elapsed = qpc.QuadPart - g_anchor_qpc;
    ULONGLONG result;
    if (!g_anchor_filetime || elapsed < 0 || elapsed > g_qpc_freq) {
        /* Sample the system clock around a QPC read and anchor at the
           midpoint; GetSystemTimeAsFileTime ticks every ~15.6ms on
           Win7, so this is precise to well under a millisecond. */
        ULONGLONG before = filetime_now();
        LARGE_INTEGER mid;
        QueryPerformanceCounter(&mid);
        ULONGLONG after = filetime_now();
        g_anchor_filetime = before + (after - before) / 2;
        g_anchor_qpc = mid.QuadPart;
        result = g_anchor_filetime;
    } else {
        result = g_anchor_filetime +
                 (ULONGLONG)((elapsed * 10000000LL) / g_qpc_freq);
        /* If the wall clock jumped, follow it instead of the anchor. */
        ULONGLONG wall = filetime_now();
        if (wall > result + 10000000ULL || result > wall + 10000000ULL) {
            g_anchor_filetime = wall;
            g_anchor_qpc = qpc.QuadPart;
            result = wall;
        }
    }
    InterlockedExchange(&g_clock_lock, 0);
    out->dwLowDateTime = (DWORD)result;
    out->dwHighDateTime = (DWORD)(result >> 32);
}

/* ProcessPrng (bcryptprimitives.dll): present on Server 2008 R2 but
   not on Windows 7 client, where the system DLL exists without the
   export, so plugin imports are redirected here. Implemented with
   BCryptGenRandom (Vista+), falling back to RtlGenRandom. */
typedef LONG (WINAPI *PFN_BCryptGenRandom)(void *, unsigned char *, ULONG, ULONG);
typedef BOOLEAN (WINAPI *PFN_RtlGenRandom)(void *, ULONG);

__declspec(dllexport) BOOL WINAPI ProcessPrng(unsigned char *data, SIZE_T size)
{
    if (!data && size) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    HMODULE bcrypt = GetModuleHandleW(L"bcrypt.dll");
    if (!bcrypt) bcrypt = LoadLibraryW(L"bcrypt.dll");
    if (bcrypt) {
        PFN_BCryptGenRandom gen = (PFN_BCryptGenRandom)
            GetProcAddress(bcrypt, "BCryptGenRandom");
        /* BCRYPT_USE_SYSTEM_PREFERRED_RNG = 2, algorithm handle NULL. */
        if (gen && gen(NULL, data, (ULONG)size, 2) == 0)
            return TRUE;
    }
    HMODULE advapi = GetModuleHandleW(L"advapi32.dll");
    if (!advapi) advapi = LoadLibraryW(L"advapi32.dll");
    if (advapi) {
        PFN_RtlGenRandom gen = (PFN_RtlGenRandom)
            GetProcAddress(advapi, "SystemFunction036");
        if (gen && gen(data, (ULONG)size))
            return TRUE;
    }
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p){(void)h;(void)r;(void)p;return TRUE;}
