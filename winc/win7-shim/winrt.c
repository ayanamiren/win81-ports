#include <windows.h>
/* WinRT activation is unavailable on Win7/2008R2: fail cleanly so
   callers degrade (e.g. PDF preview / notifications) instead of
   the process failing to load. */
__declspec(dllexport) HRESULT WINAPI RoGetActivationFactory(void *classId, const void *iid, void **factory)
{
    (void)classId; (void)iid;
    if (factory) *factory = NULL;
    return (HRESULT)0x80040154; /* REGDB_E_CLASSNOTREG */
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p){(void)h;(void)r;(void)p;return TRUE;}
