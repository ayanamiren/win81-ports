#include <windows.h>
#include <stdio.h>
#include <string.h>
/* Semantic tests for the synch shim + extended winc-win7-shim exports.
   Loads both DLLs by explicit path so Wine's builtin synch API set
   cannot mask the shim under test, and prints the loaded module
   paths as proof. */
typedef BOOL (WINAPI *PFN_Wait)(volatile VOID *, PVOID, SIZE_T, DWORD);
typedef VOID (WINAPI *PFN_Wake)(PVOID);
static PFN_Wait pWait;
static PFN_Wake pWakeSingle, pWakeAll;
static int failures = 0;
#define CHECK(cond, name) do { \
    printf("%s %s\n", (cond) ? "PASS" : "FAIL", name); \
    if (!(cond)) failures++; \
} while (0)

static volatile LONG g_value = 0;
static volatile LONG g_woken = 0;
static DWORD WINAPI waiter_thread(LPVOID arg)
{
    LONG compare = 0;
    BOOL ok = pWait((volatile VOID *)&g_value, &compare, 4, 10000);
    if (ok)
        InterlockedIncrement(&g_woken);
    (void)arg;
    return ok ? 0 : 1;
}

static volatile BYTE g_byte = 7;
static DWORD WINAPI byte_waiter(LPVOID arg)
{
    BYTE compare = 7;
    BOOL ok = pWait((volatile VOID *)&g_byte, &compare, 1, 10000);
    (void)arg;
    return ok ? 0 : 1;
}

int main(void)
{
    HMODULE synch = LoadLibraryW(L".\\api-ms-win-core-synch-l1-2-0.dll");
    if (!synch) { printf("FAIL load synch err=%lu\n", GetLastError()); return 1; }
    WCHAR path[MAX_PATH];
    GetModuleFileNameW(synch, path, MAX_PATH);
    printf("synch module: %ls\n", path);
    pWait = (PFN_Wait)GetProcAddress(synch, "WaitOnAddress");
    pWakeSingle = (PFN_Wake)GetProcAddress(synch, "WakeByAddressSingle");
    pWakeAll = (PFN_Wake)GetProcAddress(synch, "WakeByAddressAll");
    CHECK(pWait && pWakeSingle && pWakeAll, "exports present");

    /* value already differs: returns TRUE immediately */
    {
        volatile LONG v = 5; LONG c = 0;
        DWORD t = GetTickCount();
        CHECK(pWait((volatile VOID *)&v, &c, 4, 5000) == TRUE &&
              GetTickCount() - t < 1000, "changed value returns at once");
    }
    /* timeout: FALSE + ERROR_TIMEOUT, roughly on time */
    {
        volatile LONG v = 0; LONG c = 0;
        DWORD t = GetTickCount();
        BOOL ok = pWait((volatile VOID *)&v, &c, 4, 300);
        DWORD dt = GetTickCount() - t;
        CHECK(ok == FALSE && GetLastError() == ERROR_TIMEOUT &&
              dt >= 250 && dt < 3000, "timeout");
        printf("  timeout dt=%lu ms\n", dt);
    }
    /* zero timeout polls */
    {
        volatile LONG v = 0; LONG c = 0;
        CHECK(pWait((volatile VOID *)&v, &c, 4, 0) == FALSE &&
              GetLastError() == ERROR_TIMEOUT, "zero timeout poll");
    }
    /* invalid size */
    {
        volatile LONG v = 0; LONG c = 0;
        CHECK(pWait((volatile VOID *)&v, &c, 3, 0) == FALSE &&
              GetLastError() == ERROR_INVALID_PARAMETER, "invalid size");
    }
    /* WakeSingle wakes exactly one of four waiters */
    {
        HANDLE th[4];
        g_value = 0; g_woken = 0;
        for (int i = 0; i < 4; i++)
            th[i] = CreateThread(NULL, 0, waiter_thread, NULL, 0, NULL);
        Sleep(300);
        pWakeSingle((PVOID)&g_value);
        Sleep(300);
        CHECK(g_woken == 1, "WakeSingle wakes one");
        /* WakeAll wakes the rest even though the value is unchanged */
        pWakeAll((PVOID)&g_value);
        WaitForMultipleObjects(4, th, TRUE, 5000);
        CHECK(g_woken == 4, "WakeAll wakes rest");
        for (int i = 0; i < 4; i++) CloseHandle(th[i]);
    }
    /* wake with no waiters must not block or crash */
    {
        volatile LONG v = 0;
        pWakeSingle((PVOID)&v);
        pWakeAll((PVOID)&v);
        CHECK(TRUE, "wake with no waiters");
    }
    /* 1-byte address size, woken after the value changes */
    {
        HANDLE th = CreateThread(NULL, 0, byte_waiter, NULL, 0, NULL);
        Sleep(200);
        g_byte = 8;
        pWakeSingle((PVOID)&g_byte);
        DWORD r = WaitForSingleObject(th, 5000);
        DWORD code = 99; GetExitCodeThread(th, &code);
        CHECK(r == WAIT_OBJECT_0 && code == 0, "1-byte wait/wake");
        CloseHandle(th);
    }
    /* 8-byte address size */
    {
        static volatile ULONGLONG v = 42;
        ULONGLONG c = 41;
        CHECK(pWait((volatile VOID *)&v, &c, 8, 0) == TRUE, "8-byte compare");
    }

    /* Extended winc-win7-shim exports */
    HMODULE shim = LoadLibraryW(L"winc-win7-shim.dll");
    if (!shim) { printf("FAIL load shim err=%lu\n", GetLastError()); return 1; }
    GetModuleFileNameW(shim, path, MAX_PATH);
    printf("shim module: %ls\n", path);
    typedef VOID (WINAPI *PFN_Precise)(FILETIME *);
    typedef BOOL (WINAPI *PFN_Prng)(unsigned char *, SIZE_T);
    PFN_Precise precise = (PFN_Precise)GetProcAddress(shim, "GetSystemTimePreciseAsFileTime");
    PFN_Prng prng = (PFN_Prng)GetProcAddress(shim, "ProcessPrng");
    CHECK(precise && prng, "shim exports present");
    if (precise) {
        FILETIME a, b, wall;
        precise(&a);
        Sleep(50);
        precise(&b);
        GetSystemTimeAsFileTime(&wall);
        ULONGLONG av = ((ULONGLONG)a.dwHighDateTime << 32) | a.dwLowDateTime;
        ULONGLONG bv = ((ULONGLONG)b.dwHighDateTime << 32) | b.dwLowDateTime;
        ULONGLONG wv = ((ULONGLONG)wall.dwHighDateTime << 32) | wall.dwLowDateTime;
        printf("  precise delta=%llu (100ns), vs wall=%lld\n",
               bv - av, (long long)(bv - wv));
        CHECK(bv > av && bv - av > 200000 && bv - av < 2000000,
              "precise time advances ~50ms");
        CHECK(bv + 10000000 > wv && wv + 10000000 > bv,
              "precise time near wall clock");
    }
    if (prng) {
        unsigned char buf1[32], buf2[32];
        memset(buf1, 0, sizeof(buf1));
        memset(buf2, 0, sizeof(buf2));
        BOOL ok = prng(buf1, sizeof(buf1)) && prng(buf2, sizeof(buf2));
        int nonzero = 0;
        for (int i = 0; i < 32; i++) nonzero |= buf1[i];
        CHECK(ok && nonzero && memcmp(buf1, buf2, 32) != 0,
              "ProcessPrng fills differing random bytes");
    }

    printf(failures ? "RESULT FAIL %d\n" : "RESULT OK\n", failures);
    return failures ? 1 : 0;
}
