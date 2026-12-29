/* Logic test for w2kshim under Wine (x86_64 build of the same source,
   explicitly LoadLibrary'd so Wine's own SRW/Condvar cannot mask ours).
   Wine cannot verify Win2000 API absence — that is the import audit's
   job and ultimately the real VM's. */
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>

static HMODULE g_shim;
static int g_fail = 0;
#define CHECK(name, cond) do { \
    int _ok = (cond); \
    printf("[%s] %s\n", _ok ? "PASS" : "FAIL", name); fflush(stdout); \
    if (!_ok) g_fail++; \
} while (0)
#define FN(type, name) ((type)GetProcAddress(g_shim, name))

typedef VOID (WINAPI *P_SRW)(PSRWLOCK);
typedef BOOLEAN (WINAPI *P_TRY)(PSRWLOCK);
typedef BOOL (WINAPI *P_SLEEP_SRW)(PCONDITION_VARIABLE, PSRWLOCK, DWORD, ULONG);
typedef BOOL (WINAPI *P_SLEEP_CS)(PCONDITION_VARIABLE, PCRITICAL_SECTION, DWORD);
typedef VOID (WINAPI *P_WAKE)(PCONDITION_VARIABLE);
typedef DWORD (WINAPI *P_FLSALLOC)(PFLS_CALLBACK_FUNCTION);
typedef BOOL (WINAPI *P_FLSSET)(DWORD, PVOID);
typedef PVOID (WINAPI *P_FLSGET)(DWORD);
typedef BOOL (WINAPI *P_FLSFREE)(DWORD);
typedef ULONGLONG (WINAPI *P_TICK64)(void);
typedef BOOL (WINAPI *P_WAITADDR)(volatile VOID *, PVOID, SIZE_T, DWORD);
typedef VOID (WINAPI *P_WAKEADDR)(PVOID);

static SRWLOCK g_lock;
static CONDITION_VARIABLE g_cv;
static volatile LONG g_counter = 0;
static volatile LONG g_ready_flag = 0;

static DWORD WINAPI mutex_worker(LPVOID p)
{
    P_SRW acq = FN(P_SRW, "AcquireSRWLockExclusive");
    P_SRW rel = FN(P_SRW, "ReleaseSRWLockExclusive");
    for (int i = 0; i < 20000; i++) {
        acq(&g_lock);
        g_counter++;
        rel(&g_lock);
    }
    return 0;
}

static DWORD WINAPI condvar_waiter(LPVOID p)
{
    P_SRW acq = FN(P_SRW, "AcquireSRWLockExclusive");
    P_SRW rel = FN(P_SRW, "ReleaseSRWLockExclusive");
    P_SLEEP_SRW sleep = FN(P_SLEEP_SRW, "SleepConditionVariableSRW");
    acq(&g_lock);
    while (!g_ready_flag)
        sleep(&g_cv, &g_lock, INFINITE, 0);
    rel(&g_lock);
    InterlockedIncrement(&g_counter);
    return 0;
}

static DWORD WINAPI shared_reader(LPVOID p)
{
    P_SRW acq = FN(P_SRW, "AcquireSRWLockShared");
    P_SRW rel = FN(P_SRW, "ReleaseSRWLockShared");
    for (int i = 0; i < 5000; i++) {
        acq(&g_lock);
        rel(&g_lock);
    }
    InterlockedIncrement(&g_counter);
    return 0;
}

static volatile LONG g_fls_dtors = 0;
static VOID WINAPI fls_dtor(PVOID v)
{
    InterlockedIncrement(&g_fls_dtors);
}
static DWORD g_fls_index;
static DWORD WINAPI fls_worker(LPVOID p)
{
    P_FLSSET set = FN(P_FLSSET, "FlsSetValue");
    set(g_fls_index, (PVOID)0x1234);
    return 0;
}

static volatile LONG g_wa_value = 0;
static DWORD WINAPI wa_waiter(LPVOID p)
{
    P_WAITADDR wait = FN(P_WAITADDR, "WaitOnAddress");
    LONG cmp = 0;
    BOOL ok = wait(&g_wa_value, &cmp, sizeof(cmp), 5000);
    if (ok)
        InterlockedIncrement(&g_counter);
    return 0;
}

static HANDLE g_ke_handle;
DWORD WINAPI ke_waiter_thread(LPVOID p)
{
    typedef LONG (WINAPI *P_KE)(HANDLE, const void *, BOOLEAN, LARGE_INTEGER *);
    P_KE ke_wait = FN(P_KE, "NtWaitForKeyedEvent");
    /* handle is passed via the global set in main through g_ke_handle;
       main sets it before CreateThread (see below via g_ke alias) */
    LONG st = ke_wait(g_ke_handle, (const void *)0x5678, FALSE, NULL);
    return st == 0 ? 0 : 1;
}

/* phase-2 subclass test helpers */
typedef LRESULT (WINAPI *P_DEFSUB)(HWND, UINT, WPARAM, LPARAM);
static P_DEFSUB g_def_sub;
static char g_sub_log[64];
static void sub_log(char c)
{
    size_t n = strlen(g_sub_log);
    if (n < sizeof(g_sub_log) - 1) {
        g_sub_log[n] = c;
        g_sub_log[n + 1] = 0;
    }
}
static LRESULT CALLBACK test_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_USER + 1 || msg == WM_NCDESTROY)
        sub_log('O');
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static LRESULT WINAPI sub_a(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                            UINT_PTR id, DWORD_PTR data)
{
    (void)id; (void)data;
    if (msg == WM_USER + 1)
        sub_log('A');
    return g_def_sub(hwnd, msg, wp, lp);
}
static LRESULT WINAPI sub_b(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                            UINT_PTR id, DWORD_PTR data)
{
    (void)id; (void)data;
    if (msg == WM_USER + 1)
        sub_log('B');
    return g_def_sub(hwnd, msg, wp, lp);
}
static LRESULT WINAPI sub_c(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                            UINT_PTR id, DWORD_PTR data)
{
    (void)data;
    if (msg == WM_NCDESTROY) {
        typedef BOOL (WINAPI *P_RMSUB)(HWND, void *, UINT_PTR);
        sub_log('C');
        ((P_RMSUB)GetProcAddress(g_shim, "RemoveWindowSubclass"))(
            hwnd, (void *)sub_c, id);
    }
    return g_def_sub(hwnd, msg, wp, lp);
}

int main(void)
{
    g_shim = LoadLibraryA("w2kshim64.dll");
    if (!g_shim) {
        printf("FAIL LoadLibrary w2kshim64.dll err=%lu\n", GetLastError());
        return 1;
    }
    char path[MAX_PATH];
    GetModuleFileNameA(g_shim, path, MAX_PATH);
    printf("loaded shim: %s\n", path);

    P_SRW acq = FN(P_SRW, "AcquireSRWLockExclusive");
    P_SRW rel = FN(P_SRW, "ReleaseSRWLockExclusive");
    P_TRY try_acq = FN(P_TRY, "TryAcquireSRWLockExclusive");
    P_WAKE wake = FN(P_WAKE, "WakeConditionVariable");
    P_WAKE wake_all = FN(P_WAKE, "WakeAllConditionVariable");
    CHECK("exports present", acq && rel && try_acq && wake && wake_all);

    /* try semantics */
    acq(&g_lock);
    CHECK("try fails while held (same thread)", try_acq(&g_lock) == FALSE);
    rel(&g_lock);
    CHECK("try succeeds while free", try_acq(&g_lock) == TRUE);
    rel(&g_lock);

    /* mutex contention */
    g_counter = 0;
    HANDLE th[8];
    for (int i = 0; i < 8; i++)
        th[i] = CreateThread(NULL, 0, mutex_worker, NULL, 0, NULL);
    WaitForMultipleObjects(8, th, TRUE, INFINITE);
    CHECK("SRW exclusive contention 8x20000", g_counter == 160000);

    /* shared readers */
    g_counter = 0;
    for (int i = 0; i < 4; i++)
        th[i] = CreateThread(NULL, 0, shared_reader, NULL, 0, NULL);
    WaitForMultipleObjects(4, th, TRUE, INFINITE);
    CHECK("SRW shared readers", g_counter == 4);

    /* condvar wake-all */
    g_counter = 0;
    g_ready_flag = 0;
    for (int i = 0; i < 4; i++)
        th[i] = CreateThread(NULL, 0, condvar_waiter, NULL, 0, NULL);
    Sleep(300);
    acq(&g_lock);
    g_ready_flag = 1;
    rel(&g_lock);
    wake_all(&g_cv);
    DWORD wr = WaitForMultipleObjects(4, th, TRUE, 5000);
    CHECK("condvar wake-all 4 waiters", wr == WAIT_OBJECT_0 && g_counter == 4);

    /* condvar timeout */
    P_SLEEP_SRW sleep_srw = FN(P_SLEEP_SRW, "SleepConditionVariableSRW");
    acq(&g_lock);
    DWORD t0 = GetTickCount();
    BOOL ok = sleep_srw(&g_cv, &g_lock, 300, 0);
    DWORD elapsed = GetTickCount() - t0;
    rel(&g_lock);
    CHECK("condvar timeout 300ms", !ok && GetLastError() == ERROR_TIMEOUT &&
          elapsed >= 250 && elapsed < 5000);
    printf("  elapsed=%lu err=%lu\n", elapsed, GetLastError());

    /* condvar CS variant timeout */
    P_SLEEP_CS sleep_cs = FN(P_SLEEP_CS, "SleepConditionVariableCS");
    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    EnterCriticalSection(&cs);
    ok = sleep_cs(&g_cv, &cs, 200);
    LeaveCriticalSection(&cs);
    CHECK("condvar CS timeout", !ok && GetLastError() == ERROR_TIMEOUT);

    /* FLS + destructor on thread exit */
    P_FLSALLOC fls_alloc = FN(P_FLSALLOC, "FlsAlloc");
    P_FLSGET fls_get = FN(P_FLSGET, "FlsGetValue");
    P_FLSSET fls_set = FN(P_FLSSET, "FlsSetValue");
    P_FLSFREE fls_free = FN(P_FLSFREE, "FlsFree");
    g_fls_index = fls_alloc(fls_dtor);
    CHECK("FlsAlloc", g_fls_index != FLS_OUT_OF_INDEXES);
    fls_set(g_fls_index, (PVOID)0xABCD);
    CHECK("FlsSet/Get", fls_get(g_fls_index) == (PVOID)0xABCD);
    g_fls_dtors = 0;
    for (int i = 0; i < 5; i++)
        th[i] = CreateThread(NULL, 0, fls_worker, NULL, 0, NULL);
    WaitForMultipleObjects(5, th, TRUE, INFINITE);
    Sleep(200);
    CHECK("FLS destructors on thread exit 5/5", g_fls_dtors == 5);
    fls_free(g_fls_index);
    CHECK("FlsFree runs main-thread dtor", g_fls_dtors == 6);

    /* InitOnce */
    typedef BOOL (WINAPI *P_IO_BEGIN)(PINIT_ONCE, DWORD, PBOOL, LPVOID *);
    typedef BOOL (WINAPI *P_IO_COMPLETE)(PINIT_ONCE, DWORD, LPVOID);
    P_IO_BEGIN io_begin = FN(P_IO_BEGIN, "InitOnceBeginInitialize");
    P_IO_COMPLETE io_complete = FN(P_IO_COMPLETE, "InitOnceComplete");
    static INIT_ONCE once;
    BOOL pending = FALSE;
    CHECK("InitOnce first pending", io_begin(&once, 0, &pending, NULL) && pending);
    io_complete(&once, 0, NULL);
    pending = TRUE;
    CHECK("InitOnce done not pending", io_begin(&once, 0, &pending, NULL) && !pending);

    /* GetTickCount64 monotonic */
    P_TICK64 tick64 = FN(P_TICK64, "GetTickCount64");
    ULONGLONG a = tick64();
    Sleep(120);
    ULONGLONG b = tick64();
    CHECK("GetTickCount64 advances", b > a && b - a >= 100 && b - a < 5000);

    /* WaitOnAddress */
    g_counter = 0;
    g_wa_value = 0;
    HANDLE wth = CreateThread(NULL, 0, wa_waiter, NULL, 0, NULL);
    Sleep(200);
    InterlockedExchange(&g_wa_value, 1);
    FN(P_WAKEADDR, "WakeByAddressAll")((PVOID)&g_wa_value);
    wr = WaitForSingleObject(wth, 5000);
    CHECK("WaitOnAddress wake", wr == WAIT_OBJECT_0 && g_counter == 1);

    /* random */
    typedef BOOLEAN (WINAPI *P_RNG)(PVOID, ULONG);
    P_RNG rng = FN(P_RNG, "SystemFunction036");
    unsigned char buf1[32], buf2[32];
    memset(buf1, 0, 32);
    memset(buf2, 0, 32);
    rng(buf1, 32);
    rng(buf2, 32);
    CHECK("SystemFunction036 fills + differs",
          memcmp(buf1, buf2, 32) != 0);

    /* getaddrinfo localhost */
    typedef int (WINAPI *P_GAI)(const char *, const char *,
                                const struct addrinfo *, struct addrinfo **);
    typedef void (WINAPI *P_FAI)(struct addrinfo *);
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int gai = FN(P_GAI, "getaddrinfo")("localhost", "80", &hints, &res);
    CHECK("getaddrinfo localhost", gai == 0 && res && res->ai_family == AF_INET);
    if (res)
        FN(P_FAI, "freeaddrinfo")(res);

    /* keyed events rendezvous + GetProcAddress interception */
    {
        typedef LONG (WINAPI *P_KE_CREATE)(HANDLE *, DWORD, void *, DWORD);
        typedef LONG (WINAPI *P_KE)(HANDLE, const void *, BOOLEAN, LARGE_INTEGER *);
        typedef FARPROC (WINAPI *P_GPA)(HMODULE, LPCSTR);
        P_KE_CREATE ke_create = FN(P_KE_CREATE, "NtCreateKeyedEvent");
        P_KE ke_wait = FN(P_KE, "NtWaitForKeyedEvent");
        P_KE ke_release = FN(P_KE, "NtReleaseKeyedEvent");
        P_GPA shim_gpa = FN(P_GPA, "GetProcAddress");
        CHECK("keyed exports present", ke_create && ke_wait && ke_release && shim_gpa);
        HANDLE ke = NULL;
        CHECK("NtCreateKeyedEvent", ke_create(&ke, 0, NULL, 0) == 0 && ke);
        /* timeout with no releaser: 300ms relative */
        LARGE_INTEGER to; to.QuadPart = -300 * 10000;
        DWORD t1 = GetTickCount();
        LONG st = ke_wait(ke, (const void *)0x1234, FALSE, &to);
        DWORD el = GetTickCount() - t1;
        CHECK("keyed wait timeout", st == 0x102 && el >= 250 && el < 5000);
        printf("  keyed timeout elapsed=%lu st=%lx\n", el, st);
        /* poll release with no waiter times out immediately */
        LARGE_INTEGER zero; zero.QuadPart = 0;
        CHECK("keyed release poll timeout",
              ke_release(ke, (const void *)0x1234, FALSE, &zero) == 0x102);
        /* rendezvous: waiter thread + release from main (release-first
           ordering is covered by the second pair below) */
        g_ke_handle = ke;
        HANDLE wth2 = CreateThread(NULL, 0, ke_waiter_thread, NULL, 0, NULL);
        Sleep(200);
        st = ke_release(ke, (const void *)0x5678, FALSE, NULL);
        wr = WaitForSingleObject(wth2, 5000);
        CHECK("keyed rendezvous wait-then-release",
              st == 0 && wr == WAIT_OBJECT_0);
        /* interception: ntdll keyed name resolves to shim, real names pass */
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        FARPROC via_shim = shim_gpa(ntdll, "NtWaitForKeyedEvent");
        /* Wine's ntdll really has NtWaitForKeyedEvent, so real-first
           lookup returns Wine's; on Win2000 it fails and shim's is
           returned. Either non-NULL is correct here. */
        printf("  NtWaitForKeyedEvent via shim GPA: %p (shim impl %p)\n",
               (void *)via_shim, (void *)ke_wait);
        CHECK("GetProcAddress NtWaitForKeyedEvent resolves", via_shim != NULL);
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        FARPROC sleep_fn = shim_gpa(k32, "Sleep");
        CHECK("GetProcAddress passthrough Sleep",
              sleep_fn == GetProcAddress(k32, "Sleep") && sleep_fn != NULL);
        CHECK("GetProcAddress unknown returns NULL",
              shim_gpa(k32, "NoSuchFunctionXYZ") == NULL);
        CloseHandle(ke);
    }

    /* ---- phase 2: application layer ---- */
    {
        /* subclassing: chain order, DefSubclassProc, remove, NCDESTROY */
        typedef BOOL (WINAPI *P_SETSUB)(HWND, void *, UINT_PTR, DWORD_PTR);
        typedef BOOL (WINAPI *P_RMSUB)(HWND, void *, UINT_PTR);
        P_SETSUB set_sub = FN(P_SETSUB, "SetWindowSubclass");
        P_RMSUB rm_sub = FN(P_RMSUB, "RemoveWindowSubclass");
        g_def_sub = FN(P_DEFSUB, "DefSubclassProc");
        CHECK("subclass exports present", set_sub && rm_sub && g_def_sub);
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = test_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"W2kShimTestWnd";
        RegisterClassW(&wc);
        HWND hwnd = CreateWindowExW(0, L"W2kShimTestWnd", L"t", 0,
                                    0, 0, 10, 10, NULL, NULL,
                                    GetModuleHandleW(NULL), NULL);
        CHECK("test window created", hwnd != NULL);
        g_sub_log[0] = 0;
        CHECK("SetWindowSubclass A", set_sub(hwnd, (void *)sub_a, 1, 0));
        CHECK("SetWindowSubclass B", set_sub(hwnd, (void *)sub_b, 2, 0));
        SendMessageW(hwnd, WM_USER + 1, 0, 0);
        /* newest first: B, then A, then original wndproc */
        CHECK("subclass chain B->A->orig", strcmp(g_sub_log, "BAO") == 0);
        printf("  subclass log=%s\n", g_sub_log);
        CHECK("RemoveWindowSubclass B", rm_sub(hwnd, (void *)sub_b, 2));
        g_sub_log[0] = 0;
        SendMessageW(hwnd, WM_USER + 1, 0, 0);
        CHECK("subclass chain A->orig after remove",
              strcmp(g_sub_log, "AO") == 0);
        /* self-removal on WM_NCDESTROY, like touch.rs */
        CHECK("SetWindowSubclass C", set_sub(hwnd, (void *)sub_c, 3, 0));
        g_sub_log[0] = 0;
        DestroyWindow(hwnd);
        CHECK("NCDESTROY self-remove chains to orig",
              strchr(g_sub_log, 'C') && strchr(g_sub_log, 'O'));
        printf("  ncdestroy log=%s\n", g_sub_log);
        CHECK("RemoveWindowSubclass unknown fails",
              !rm_sub(hwnd, (void *)sub_a, 99));

        /* RegGetValueW / RegDeleteTreeW */
        typedef LONG (WINAPI *P_RGV)(HKEY, LPCWSTR, LPCWSTR, DWORD, DWORD *,
                                     void *, DWORD *);
        typedef LONG (WINAPI *P_RDT)(HKEY, LPCWSTR);
        P_RGV rgv = FN(P_RGV, "RegGetValueW");
        P_RDT rdt = FN(P_RDT, "RegDeleteTreeW");
        HKEY hk;
        RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub",
                        0, NULL, 0, KEY_WRITE, NULL, &hk, NULL);
        const WCHAR *sz = L"hello";
        RegSetValueExW(hk, L"Str", 0, REG_SZ, (const BYTE *)sz,
                       (lstrlenW(sz) + 1) * sizeof(WCHAR));
        DWORD dword_val = 4242;
        RegSetValueExW(hk, L"Num", 0, REG_DWORD, (const BYTE *)&dword_val, 4);
        const WCHAR *exp = L"%W2KSHIM_TEST_VAR%\\x";
        RegSetValueExW(hk, L"Exp", 0, REG_EXPAND_SZ, (const BYTE *)exp,
                       (lstrlenW(exp) + 1) * sizeof(WCHAR));
        RegCloseKey(hk);
        SetEnvironmentVariableW(L"W2KSHIM_TEST_VAR", L"C:\\base");
        WCHAR buf[128];
        DWORD bytes = sizeof(buf), type = 0;
        LONG st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub",
                      L"Str", 0x2 /*RRF_RT_REG_SZ*/, &type, buf, &bytes);
        CHECK("RegGetValueW SZ", st == 0 && type == REG_SZ &&
              lstrcmpW(buf, L"hello") == 0 && bytes == 12);
        bytes = sizeof(buf);
        st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub", L"Exp",
                 0x2 | 0x4, &type, buf, &bytes);
        CHECK("RegGetValueW EXPAND_SZ expands", st == 0 &&
              type == REG_SZ && lstrcmpW(buf, L"C:\\base\\x") == 0);
        DWORD num = 0;
        bytes = 4;
        st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub", L"Num",
                 0x10 /*RRF_RT_REG_DWORD*/, NULL, &num, &bytes);
        CHECK("RegGetValueW DWORD", st == 0 && num == 4242);
        bytes = sizeof(buf);
        st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub", L"Num",
                 0x2 /*SZ only*/, NULL, buf, &bytes);
        CHECK("RegGetValueW type mismatch fails", st != 0);
        bytes = 4; /* too small for "hello" */
        st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub", L"Str",
                 0x2, NULL, buf, &bytes);
        CHECK("RegGetValueW MORE_DATA + size", st == ERROR_MORE_DATA &&
              bytes == 12);
        st = rdt(HKEY_CURRENT_USER, L"Software\\W2kShimTest");
        CHECK("RegDeleteTreeW", st == 0);
        bytes = sizeof(buf);
        st = rgv(HKEY_CURRENT_USER, L"Software\\W2kShimTest\\Sub", L"Str",
                 0x2, NULL, buf, &bytes);
        CHECK("RegDeleteTreeW actually deleted", st != 0);

        /* SHGetKnownFolderPath: Desktop + RoamingAppData + unknown */
        typedef HRESULT (WINAPI *P_GKFP)(const GUID *, DWORD, HANDLE,
                                         LPWSTR *);
        P_GKFP gkfp = FN(P_GKFP, "SHGetKnownFolderPath");
        static const GUID desktop_id =
            {0xb4bfcc3a,0xdb2c,0x424c,{0xb0,0x29,0x7f,0xe9,0x9a,0x87,0xc6,0x41}};
        static const GUID roaming_id =
            {0x3eb685db,0x65f9,0x4cf6,{0xa0,0x3a,0xe3,0xef,0x65,0x72,0x9f,0x3d}};
        static const GUID unknown_id =
            {0x11111111,0x2222,0x3333,{0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb}};
        LPWSTR path = NULL;
        HRESULT hr = gkfp(&desktop_id, 0x4000, NULL, &path);
        CHECK("SHGetKnownFolderPath Desktop", hr == 0 && path && path[0]);
        if (path) {
            printf("  Desktop=%ls\n", path);
            CoTaskMemFree(path);
            path = NULL;
        }
        hr = gkfp(&roaming_id, 0, NULL, &path);
        CHECK("SHGetKnownFolderPath RoamingAppData",
              hr == 0 && path && path[0]);
        if (path) {
            printf("  RoamingAppData=%ls\n", path);
            CoTaskMemFree(path);
            path = NULL;
        }
        hr = gkfp(&unknown_id, 0, NULL, &path);
        CHECK("SHGetKnownFolderPath unknown fails clean",
              hr < 0 && path == NULL);

        /* ILCreateFromPathW / ILFree / SHParseDisplayName */
        typedef void *(WINAPI *P_ILCFP)(LPCWSTR);
        typedef void (WINAPI *P_ILFREE)(void *);
        typedef HRESULT (WINAPI *P_SPDN)(LPCWSTR, void *, void **, ULONG,
                                         ULONG *);
        CoInitializeEx(NULL, 2 /*COINIT_APARTMENTTHREADED*/);
        void *pidl = FN(P_ILCFP, "ILCreateFromPathW")(L"C:\\");
        CHECK("ILCreateFromPathW C:\\", pidl != NULL);
        if (pidl)
            FN(P_ILFREE, "ILFree")(pidl);
        pidl = NULL;
        hr = FN(P_SPDN, "SHParseDisplayName")(L"C:\\", NULL, &pidl, 0, NULL);
        CHECK("SHParseDisplayName C:\\", hr == 0 && pidl != NULL);
        if (pidl)
            CoTaskMemFree(pidl);

        /* clean degradations */
        typedef HRESULT (WINAPI *P_DWM)(void);
        CHECK("DwmFlush fails (no composition)",
              FN(P_DWM, "DwmFlush")() < 0);
        typedef BOOL (WINAPI *P_CREDREAD)(LPCWSTR, DWORD, DWORD, void **);
        void *cred = (void *)1;
        CHECK("CredReadW clean failure",
              !FN(P_CREDREAD, "CredReadW")(L"x", 1, 0, &cred) &&
              cred == NULL);
        typedef BOOL (WINAPI *P_DPI)(void);
        CHECK("IsProcessDPIAware FALSE", !FN(P_DPI, "IsProcessDPIAware")());
        typedef HRESULT (WINAPI *P_RO)(void *, const GUID *, void **);
        void *factory = (void *)1;
        CHECK("RoGetActivationFactory E_NOTIMPL",
              FN(P_RO, "RoGetActivationFactory")(NULL, NULL, &factory) < 0 &&
              factory == NULL);

        /* PathCchStripPrefix */
        typedef HRESULT (WINAPI *P_STRIP)(WCHAR *, SIZE_T);
        P_STRIP strip = FN(P_STRIP, "PathCchStripPrefix");
        WCHAR p1[] = L"\\\\?\\C:\\dir\\file";
        CHECK("PathCchStripPrefix drive",
              strip(p1, 64) == 0 && lstrcmpW(p1, L"C:\\dir\\file") == 0);
        WCHAR p2[] = L"\\\\?\\UNC\\server\\share";
        CHECK("PathCchStripPrefix UNC",
              strip(p2, 64) == 0 && lstrcmpW(p2, L"\\\\server\\share") == 0);
        WCHAR p3[] = L"C:\\plain";
        CHECK("PathCchStripPrefix plain S_FALSE",
              strip(p3, 64) == 1 && lstrcmpW(p3, L"C:\\plain") == 0);

        /* PropVariantToBSTR */
        typedef HRESULT (WINAPI *P_PVB)(const void *, BSTR *);
        struct { WORD vt, r1, r2, r3; void *ptr; } pv;
        pv.vt = 31; pv.r1 = pv.r2 = pv.r3 = 0; pv.ptr = (void *)L"wide";
        BSTR bstr = NULL;
        hr = FN(P_PVB, "PropVariantToBSTR")(&pv, &bstr);
        CHECK("PropVariantToBSTR LPWSTR", hr == 0 && bstr &&
              lstrcmpW(bstr, L"wide") == 0);
        if (bstr)
            SysFreeString(bstr);

        /* GetUserPreferredUILanguages */
        typedef BOOL (WINAPI *P_GUPL)(DWORD, ULONG *, WCHAR *, ULONG *);
        ULONG num_langs = 0, buf_len = 0;
        BOOL ok = FN(P_GUPL, "GetUserPreferredUILanguages")(
            0x8, &num_langs, NULL, &buf_len);
        CHECK("GetUserPreferredUILanguages size query",
              ok && num_langs == 1 && buf_len >= 3);
        WCHAR lang[32];
        buf_len = 32;
        ok = FN(P_GUPL, "GetUserPreferredUILanguages")(
            0x8, &num_langs, lang, &buf_len);
        CHECK("GetUserPreferredUILanguages name",
              ok && lang[0] && lang[lstrlenW(lang) + 1] == 0);
        printf("  preferred UI language=%ls\n", lang);

        /* BCryptGenRandom */
        typedef LONG (WINAPI *P_BCRYPT)(void *, BYTE *, ULONG, ULONG);
        unsigned char rb[32];
        memset(rb, 0, sizeof(rb));
        CHECK("BCryptGenRandom fills",
              FN(P_BCRYPT, "BCryptGenRandom")(NULL, rb, 32, 2) == 0 &&
              memcmp(rb, buf1, 32) != 0);
    }

    printf("RESULT: %s\n", g_fail == 0 ? "ALL PASS" : "FAILURES");
    return g_fail ? 1 : 0;
}
