#!/bin/bash
# Build Winc Win2000 phase-1: shim DLL + Rust verification exe, patch
# imports, audit, package zip. Run from anywhere.
set -e
cd "$(dirname "$0")"
ROOT=~/workspace/winc-win81
export PATH=$ROOT/mingw-root/usr/bin:$HOME/workspace/codex-win81/cargo/bin:$PATH
export RUSTUP_HOME=$HOME/workspace/codex-win81/rustup CARGO_HOME=$ROOT/cargo
export RUSTUP_TOOLCHAIN=1.99.1 RUSTC_BOOTSTRAP=1
GCC=i686-w64-mingw32-gcc-posix
mkdir -p out

echo "== shim DLL"
$GCC -shared -O2 -s -static-libgcc -D_WIN32_WINNT=0x0500 -DWINVER=0x0500 \
  -Wl,--kill-at -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,0 \
  -Wl,--major-os-version,5 -Wl,--minor-os-version,0 \
  -o out/w2kshim.dll src/w2kshim.c src/w2kshim.def -lws2_32 -ladvapi32 -luser32 -lshell32 -lole32 -loleaut32

echo "== synch forwarder DLL (api-ms-win-core-synch-l1-2-0)"
$GCC -shared -O2 -s -static-libgcc -D_WIN32_WINNT=0x0500 -DWINVER=0x0500 \
  -Wl,--kill-at -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,0 \
  -Wl,--major-os-version,5 -Wl,--minor-os-version,0 \
  -o out/api-ms-win-core-synch-l1-2-0.dll src/synch.c src/synch.def

echo "== verification exe (i686)"
cd ../verify
export CC_i686_win7_windows_gnu=$GCC
export CARGO_TARGET_I686_WIN7_WINDOWS_GNU_LINKER=$GCC
cargo build --release --target i686-win7-windows-gnu -Z build-std=std,panic_abort
cd ../shim
cp ../verify/target/i686-win7-windows-gnu/release/winc2000-verify.exe out/winc2000-verify-unpatched.exe

echo "== patch imports"
python3 patch_imports.py out/winc2000-verify-unpatched.exe out/winc2000-verify.exe

echo "== audit"
python3 audit.py out/winc2000-verify.exe out/w2kshim.dll out/api-ms-win-core-synch-l1-2-0.dll

echo "== package"
cp README.txt out/ 2>/dev/null || true
mkdir -p ~/workspace/your_files
cd out && rm -f ~/workspace/your_files/winc-win2000-phase1.zip && \
  zip -j ~/workspace/your_files/winc-win2000-phase1.zip \
    winc2000-verify.exe w2kshim.dll api-ms-win-core-synch-l1-2-0.dll README.txt
ls -l ~/workspace/your_files/winc-win2000-phase1.zip
sha256sum ~/workspace/your_files/winc-win2000-phase1.zip
