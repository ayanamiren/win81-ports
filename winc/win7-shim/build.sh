#!/bin/sh
# Build the Win7/2008R2 shim DLLs with MinGW-w64. Output in out/.
set -e
cd "$(dirname "$0")"
CC=${CC:-x86_64-w64-mingw32-gcc}
mkdir -p out
$CC -shared -O2 -o out/api-ms-win-core-path-l1-1-0.dll path.c
$CC -shared -O2 -o out/api-ms-win-core-winrt-l1-1-0.dll winrt.c
$CC -shared -O2 -o out/combase.dll combase.c combase.def -lole32
$CC -shared -O2 -o out/winc-win7-shim.dll shim.c
ls -l out/
