#include <windows.h>
#include <string.h>
/* PathCchStripPrefix (Win8+) reimplemented for Win7/2008R2.
   Removes "\\?\" prefix in place: \\?\C:\ -> C:\ , \\?\UNC\a -> \\a */
__declspec(dllexport) HRESULT WINAPI PathCchStripPrefix(WCHAR *path, SIZE_T size)
{
    if (!path || !size || size > 0x8000) return E_INVALIDARG;
    if (!_wcsnicmp(path, L"\\\\?\\UNC\\", 8)) {
        if (size < wcslen(path + 8) + 3) return E_INVALIDARG;
        memmove(path + 2, path + 8, (wcslen(path + 8) + 1) * sizeof(WCHAR));
        return S_OK;
    }
    if (!wcsncmp(path, L"\\\\?\\", 4) && iswalpha(path[4]) && path[5] == L':') {
        if (size < wcslen(path + 4) + 1) return E_INVALIDARG;
        memmove(path, path + 4, (wcslen(path + 4) + 1) * sizeof(WCHAR));
        return S_OK;
    }
    return S_FALSE;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p){(void)h;(void)r;(void)p;return TRUE;}
