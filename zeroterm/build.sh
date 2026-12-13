#!/bin/bash
# Cross-build Zero Terminal for Windows 8.1 (x86_64-win7-windows-gnu), reusing the Codex win81 toolchain.
cd ~/workspace/zeroterm-win81/src
export RUSTUP_HOME=~/workspace/codex-win81/rustup CARGO_HOME=~/workspace/zeroterm-win81/cargo
export PATH=~/workspace/codex-win81/cargo/bin:$PATH
export RUSTUP_TOOLCHAIN=1.99.1 RUSTC_BOOTSTRAP=1
T=x86_64-win7-windows-gnu
export CC_x86_64_win7_windows_gnu=x86_64-w64-mingw32-gcc-posix
export CXX_x86_64_win7_windows_gnu=x86_64-w64-mingw32-g++-posix
export AR_x86_64_win7_windows_gnu=x86_64-w64-mingw32-ar
export CARGO_TARGET_X86_64_WIN7_WINDOWS_GNU_LINKER=x86_64-w64-mingw32-gcc-posix
export CFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603"
export CXXFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603"
export RC_x86_64_win7_windows_gnu=x86_64-w64-mingw32-windres
export CARGO_BUILD_JOBS=${JOBS:-1}
export CARGO_TARGET_DIR=~/workspace/zeroterm-win81/target
export CARGO_PROFILE_RELEASE_STRIP=symbols
start=$(date +%s)
cargo build --release --locked --target $T -Z build-std=std,panic_abort "$@"
rc=$?
echo "EXIT=$rc ELAPSED=$(( $(date +%s)-start ))s"
