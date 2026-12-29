#!/bin/bash
# Build Winc Win2000 phase-2 package.
#
# Route (2026-12-29): link-time redirection. The earlier
# patch_imports.py route added one import descriptor per redirected
# function (winc.exe: 108 descriptors) and the Win2000 loader
# rejected it as "not a valid Win32 application" (39-descriptor
# winc-pty.exe loaded). Now winc/winc-pty link against a dlltool
# import library for w2kshim.dll (gen_import_libs.py) placed before
# the system libraries, so all redirected functions share a single
# w2kshim descriptor; the synch forwarder is force-imported the same
# way. Residual raw-dylib descriptors (windows/windows-sys crates)
# are retargeted in place by retarget_imports.py. winpty keeps the
# single-function patch (only _setjmp3; descriptors stay in single
# digits). Result: winc.exe 32 descriptors, winc-pty.exe 7.
#
# Outputs: out/ intermediates, ../phase2/ package directory and
# ~/workspace/your_files/winc-win2000-phase2.zip. Not published.
set -e
cd "$(dirname "$0")"
ROOT=~/workspace/winc-win81
export PATH=$ROOT/mingw-root/usr/bin:$PATH
GCC=i686-w64-mingw32-gcc-posix
CFLAGS="-shared -O2 -s -static-libgcc -D_WIN32_WINNT=0x0500 -DWINVER=0x0500"
LDFLAGS="-Wl,--kill-at -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,0 -Wl,--major-os-version,5 -Wl,--minor-os-version,0"
mkdir -p out

echo "== w2kshim.dll"
$GCC $CFLAGS $LDFLAGS -o out/w2kshim.dll src/w2kshim.c src/w2kshim.def \
  -lws2_32 -ladvapi32 -luser32 -lshell32 -lole32 -loleaut32

echo "== forwarder DLLs"
$GCC $CFLAGS $LDFLAGS -o out/api-ms-win-core-synch-l1-2-0.dll src/synch.c src/synch.def
for dll in dwmapi combase propsys uxtheme bcrypt \
           api-ms-win-core-path-l1-1-0 api-ms-win-core-winrt-l1-1-0; do
  $GCC $CFLAGS $LDFLAGS -o "out/$dll.dll" src/fwd.c "src/$dll.def"
done

echo "== import libraries (w2kshim + synch)"
python3 gen_import_libs.py out

echo "== relink winc.exe / winc-pty.exe (i686, shim import libs first)"
(
  cd $ROOT/src-0400
  export RUSTUP_HOME=$ROOT/../codex-win81/rustup CARGO_HOME=$ROOT/cargo
  export PATH=$ROOT/../codex-win81/cargo/bin:$PATH
  export RUSTUP_TOOLCHAIN=1.99.1 RUSTC_BOOTSTRAP=1
  T=i686-win7-windows-gnu
  export CC_i686_win7_windows_gnu=i686-w64-mingw32-gcc-posix
  export CXX_i686_win7_windows_gnu=i686-w64-mingw32-g++-posix
  export AR_i686_win7_windows_gnu=i686-w64-mingw32-ar
  export CARGO_TARGET_I686_WIN7_WINDOWS_GNU_LINKER=i686-w64-mingw32-gcc-posix
  export CFLAGS_i686_win7_windows_gnu="-D_WIN32_WINNT=0x0601 -DWINVER=0x0601"
  export CXXFLAGS_i686_win7_windows_gnu="-D_WIN32_WINNT=0x0601 -DWINVER=0x0601"
  export WINDRES=i686-w64-mingw32-windres
  export CARGO_BUILD_JOBS=${JOBS:-2}
  export CARGO_TARGET_DIR=$ROOT/win2000/target-i686
  SHIM=$ROOT/win2000/shim/out
  # pre-link-arg puts the archives before the object files;
  # --whole-archive forces every import object in, so the symbols
  # are already defined when system import libraries are searched.
  PRE="-Z pre-link-arg=-Wl,--whole-archive -Z pre-link-arg=$SHIM/libw2kshim.a -Z pre-link-arg=$SHIM/libw2ksynch.a -Z pre-link-arg=-Wl,--no-whole-archive"
  for spec in "winc:winc" "winc-pty:winc-pty"; do
    p=${spec%%:*}; b=${spec##*:}
    # winc-app alone with codegen-units=1 OOMs rustc in this VM
    # (6 GiB cgroup); splitting it keeps peak memory in bounds.
    cargo rustc -p $p --bin $b --release --target $T \
      --config 'profile.release.package.winc-app.codegen-units=8' \
      -Z build-std=std,panic_abort -- $PRE
  done
)
REL=../target-i686/i686-win7-windows-gnu/release
python3 retarget_imports.py $REL/winc.exe out/winc.exe out/w2kshim.dll
python3 retarget_imports.py $REL/winc-pty.exe out/winc-pty.exe out/w2kshim.dll

echo "== winpty (_setjmp3/_strtoi64 patch + synch force-import)"
python3 patch_imports.py ../phase2-winpty/winpty.dll out/winpty.dll \
  _setjmp3 _strtoi64 _strtoui64 _wcstoi64 _wcstoui64
python3 patch_imports.py ../phase2-winpty/winpty-agent.exe \
  out/winpty-agent.exe _setjmp3 _strtoi64 _strtoui64 _wcstoi64 _wcstoui64

echo "== audit"
python3 audit.py out/winc.exe out/winc-pty.exe out/winpty.dll \
  out/winpty-agent.exe out/w2kshim.dll \
  out/api-ms-win-core-synch-l1-2-0.dll out/dwmapi.dll out/combase.dll \
  out/propsys.dll out/uxtheme.dll out/bcrypt.dll \
  out/api-ms-win-core-path-l1-1-0.dll out/api-ms-win-core-winrt-l1-1-0.dll

echo "== package ../phase2/ + zip"
mkdir -p ../phase2
cp out/winc.exe out/winc-pty.exe out/winpty.dll out/winpty-agent.exe \
   out/w2kshim.dll out/api-ms-win-core-synch-l1-2-0.dll out/dwmapi.dll \
   out/combase.dll out/propsys.dll out/uxtheme.dll out/bcrypt.dll \
   out/api-ms-win-core-path-l1-1-0.dll \
   out/api-ms-win-core-winrt-l1-1-0.dll ../phase2/
cp README-phase2.txt ../phase2/README.txt
rm -f ~/workspace/your_files/winc-win2000-phase2.zip
(cd ../phase2 && zip -q -X ~/workspace/your_files/winc-win2000-phase2.zip \
  README.txt winc.exe winc-pty.exe winpty.dll winpty-agent.exe \
  w2kshim.dll api-ms-win-core-synch-l1-2-0.dll dwmapi.dll combase.dll \
  propsys.dll uxtheme.dll bcrypt.dll api-ms-win-core-path-l1-1-0.dll \
  api-ms-win-core-winrt-l1-1-0.dll)
ls -l ../phase2/ ~/workspace/your_files/winc-win2000-phase2.zip
sha256sum ../phase2/winc.exe ../phase2/winc-pty.exe ../phase2/w2kshim.dll \
  ~/workspace/your_files/winc-win2000-phase2.zip
