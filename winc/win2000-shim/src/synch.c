/* Forwarder DLL: std (win7 target) only uses WaitOnAddress if a module
   named api-ms-win-core-synch-l1-2-0 is already loaded; the patcher
   force-imports this DLL so it is. Exports forward to w2kshim.dll so
   there is a single WaitOnAddress registry. */
#define _WIN32_WINNT 0x0500
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst; (void)reason; (void)reserved;
    return TRUE;
}
