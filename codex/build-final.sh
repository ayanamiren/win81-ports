#!/bin/bash
cd ~/workspace/codex-win81/src/codex-rs
export RUSTUP_HOME=~/workspace/codex-win81/rustup CARGO_HOME=~/workspace/codex-win81/cargo PATH=~/workspace/codex-win81/cargo/bin:$PATH
export RUSTUP_TOOLCHAIN=1.99.1 RUSTC_BOOTSTRAP=1
T=x86_64-win7-windows-gnu
export CC_x86_64_win7_windows_gnu=x86_64-w64-mingw32-gcc-posix
export CXX_x86_64_win7_windows_gnu=x86_64-w64-mingw32-g++-posix
export AR_x86_64_win7_windows_gnu=x86_64-w64-mingw32-ar
export CARGO_TARGET_X86_64_WIN7_WINDOWS_GNU_LINKER=x86_64-w64-mingw32-gcc-posix
export CFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603 -DCURL_ENABLE_NTLM"
export CXXFLAGS_x86_64_win7_windows_gnu="-D_WIN32_WINNT=0x0603 -DWINVER=0x0603"
export CARGO_BUILD_JOBS=${JOBS:-2}
export CARGO_PROFILE_RELEASE_LTO=false CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 CARGO_PROFILE_RELEASE_DEBUG=false CARGO_PROFILE_RELEASE_STRIP=symbols
start=$(date +%s)
cargo rustc -p codex-cli --bin codex --release --target $T -Z build-std=std,panic_abort "$@" -- -Z pre-link-arg=$HOME/workspace/codex-win81/win81_stubs.o
rc=$?
echo "EXIT=$rc ELAPSED=$(( $(date +%s)-start ))s"
