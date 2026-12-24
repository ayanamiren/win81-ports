#include <windows.h>
#include <stdio.h>
int main(){
  HMODULE p=LoadLibraryW(L"api-ms-win-core-path-l1-1-0.dll");
  HRESULT (WINAPI *strip)(WCHAR*,SIZE_T)=(void*)GetProcAddress(p,"PathCchStripPrefix");
  WCHAR buf[]=L"\\\\?\\C:\\foo\\bar"; HRESULT hr=strip(buf,64);
  printf("strip hr=%lx path=%ls\n",hr,buf);
  WCHAR buf2[]=L"\\\\?\\UNC\\srv\\share\\x"; hr=strip(buf2,64);
  printf("unc hr=%lx path=%ls\n",hr,buf2);
  HMODULE s=LoadLibraryW(L"winc-win7-shim.dll");
  BOOL (WINAPI *setinfo)(HANDLE,ULONG,void*,DWORD)=(void*)GetProcAddress(s,"SetFileInformationByHandle");
  HANDLE f=CreateFileW(L"shimtest.tmp",GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL);
  struct{ LARGE_INTEGER c,a,w,ch; DWORD attr; } basic; memset(&basic,0,sizeof(basic));
  basic.w.QuadPart=132223104000000000LL; /* 2020-01-01 */
  BOOL ok=setinfo(f,0,&basic,sizeof(basic));
  printf("setfileinfo ok=%d err=%lu\n",ok,GetLastError());
  CloseHandle(f);
  HMODULE c=LoadLibraryW(L"combase.dll");
  HRESULT (WINAPI *inc)(void**)=(void*)GetProcAddress(c,"CoIncrementMTAUsage");
  void* cookie=NULL; hr=inc(&cookie);
  printf("combase inc hr=%lx cookie=%p\n",hr,cookie);
  HMODULE r=LoadLibraryW(L"api-ms-win-core-winrt-l1-1-0.dll");
  HRESULT (WINAPI *ro)(void*,void*,void**)=(void*)GetProcAddress(r,"RoGetActivationFactory");
  void* fac=(void*)1; hr=ro(NULL,NULL,&fac);
  printf("ro hr=%lx fac=%p\n",hr,fac);
  return 0;
}
