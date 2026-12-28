#!/bin/sh
# Build the Win7/2008R2 shim DLLs with MinGW-w64. Output in out/.
set -e
cd "$(dirname "$0")"
CC=${CC:-x86_64-w64-mingw32-gcc}
mkdir -p out
$CC -shared -O2 -s -D_WIN32_WINNT=0x0601 -o out/api-ms-win-core-path-l1-1-0.dll src/path.c
$CC -shared -O2 -s -D_WIN32_WINNT=0x0601 -o out/api-ms-win-core-winrt-l1-1-0.dll src/winrt.c
$CC -shared -O2 -s -D_WIN32_WINNT=0x0601 -o out/api-ms-win-core-synch-l1-2-0.dll src/synch.c
$CC -shared -O2 -s -D_WIN32_WINNT=0x0601 -o out/combase.dll src/combase.c src/combase.def -lole32
$CC -shared -O2 -s -D_WIN32_WINNT=0x0601 -o out/winc-win7-shim.dll src/shim.c
ls -l out/
