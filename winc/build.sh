#!/bin/bash
# Cross-build Winc for Windows 8.1 (x86_64-win7-windows-gnu), reusing the Codex win81 toolchain.
cd ~/workspace/winc-win81/src
export RUSTUP_HOME=~/workspace/codex-win81/rustup CARGO_HOME=~/workspace/winc-win81/cargo
export PATH=~/workspace/codex-win81/cargo/bin:$PATH
export RUSTUP_TOOLCHAIN=1.99.1 RUSTC_BOOTSTRAP=1
T=x86_64-win7-windows-gnu
export CC_x86_64_win7_windows_gnu=x86_64-w64-mingw32-gcc-posix
export CXX_x86_64_win7_windows_gnu=x86_64-w64-mingw32-g++-posix
export AR_x86_64_win7_windows_gnu=x86_64-w64-mingw32-ar
export CARGO_TARGET_X86_64_WIN7_WINDOWS_GNU_LINKER=x86_64-w64-mingw32-gcc-posix
export CFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603"
export CXXFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603"
export CARGO_BUILD_JOBS=${JOBS:-2}
export CARGO_TARGET_DIR=~/workspace/winc-win81/target
start=$(date +%s)
STUBS=""
[ -f ~/workspace/winc-win81/win81_stubs.o ] && STUBS="-Z pre-link-arg=$HOME/workspace/winc-win81/win81_stubs.o"
rc=0
for spec in "winc:winc" "winc-pty:winc-pty"; do
  p=${spec%%:*}; b=${spec##*:}
  cargo rustc -p $p --bin $b --release --target $T -Z build-std=std,panic_abort "$@" -- $STUBS || { rc=$?; break; }
done
echo "EXIT=$rc ELAPSED=$(( $(date +%s)-start ))s"
