#include <windows.h>
#include <objbase.h>
/* combase.dll (Win8+) shim for Win7/2008R2: forward to ole32.
   CoIncrementMTAUsage does not exist in Win7 ole32 (added Win8):
   keep the MTA alive with a leaked CoInitializeEx(MULTITHREADED). */
typedef HRESULT (WINAPI *PFN_CoIncrementMTAUsage)(void**);
static volatile LONG g_mta_held = 0;
__declspec(dllexport) HRESULT WINAPI CoIncrementMTAUsage(void* *cookie)
{
    HMODULE ole = GetModuleHandleW(L"ole32.dll");
    if (!ole) ole = LoadLibraryW(L"ole32.dll");
    if (ole) {
        PFN_CoIncrementMTAUsage real = (PFN_CoIncrementMTAUsage)GetProcAddress(ole, "CoIncrementMTAUsage");
        if (real) return real(cookie);
    }
    if (InterlockedCompareExchange(&g_mta_held, 1, 0) == 0) {
        HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) { g_mta_held = 0; return hr; }
    }
    if (cookie) *cookie = (void*)(ULONG_PTR)1;
    return S_OK;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p){(void)h;(void)r;(void)p;return TRUE;}
