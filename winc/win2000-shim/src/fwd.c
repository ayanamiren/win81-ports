/* Generic DllMain for same-named forwarder shim DLLs (dwmapi, combase,
   propsys, uxtheme, bcrypt, api-ms-win-core-path/winrt). All exports
   are .def forwarders to w2kshim.dll (or ole32 for combase's two
   functions Win2000's ole32 already has), so there is one
   implementation. --kill-at keeps export names undecorated. */
#define _WIN32_WINNT 0x0500
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst; (void)reason; (void)reserved;
    return TRUE;
}
