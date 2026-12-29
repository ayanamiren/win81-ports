# win81-ports

把只支持 Windows 10+ 的 Rust 程序改到 **Windows 8.1 x64** 上运行的改动集。

| 目录 | 上游 | 基于版本 | 说明 |
|---|---|---|---|
| `winc/` | [DEEIX-AI/Winc](https://github.com/DEEIX-AI/Winc)（GPL-3.0） | v0.3.1030 | 代码编辑器：DPI 接口回退、无 ConPTY 时用 winpty 做内置终端、更新源改为本仓库（签名 appcast + WinHTTP）、MinGW 构建嵌入图标 |
| `codex/` | [openai/codex](https://github.com/openai/codex)（Apache-2.0） | rust-v0.177.3 | Codex CLI：8.1 控制台兼容（ANSI→控制台 API 转换）、Win10 专属函数的 8.1 替代实现、ConPTY→管道回退 |

每个目录里：

- `src/`：相对上游改动过或新增的文件，路径与上游仓库一致，直接覆盖到上游对应版本即可
- `*.patch`：同样的改动，git diff 格式（`git apply` 使用）
- `UPSTREAM.txt`：对应的上游提交
- `build*.sh`：在 Linux 上用 MinGW-w64 交叉编译 `x86_64-win7-windows-gnu` 的脚本
- `README.md`：使用说明（中文）

编译好的 exe / zip 不在仓库的文件里，作为 [Releases](https://github.com/ayanamiren/win81-ports/releases) 的附件发布。

## 发布和更新

| 程序 | 版本号 | Release 标签 | 附件 | 程序怎么发现新版本 |
|---|---|---|---|---|
| Winc | `0.3.1030-win81.N` | `winc-v0.3.1030-win81.N` | `winc-win81-x64.zip`（Win8.1）、`winc-win7-x64.zip`（Win7 / Server 2008 R2） | 读 `updates/winc/appcast-windows.xml`（Ed25519 签名），提示后打开 Releases 页手动下载 |

`N` 是在同一个上游版本上的第几次发布；上游出新版后从 1 重新数。只提示、不自动替换文件。

Winc 两个包怎么选：**Windows 8.1 用 `winc-win81-x64.zip`**；**Windows 7 / Windows Server 2008 R2 用 `winc-win7-x64.zip`**——它是 8.1 版原包加一层兼容 DLL（源码在 `winc/win7-shim/`），DLL 必须和 `winc.exe` 同目录，WinRT 功能（PDF 预览/通知类）降级不可用。win7 包不进 appcast，更新提示不要点更新（会换回 8.1 版丢兼容层），新版手动下载 win7 包覆盖。

- Windows 2000 SP4 x86：`winc-win2000-x86.zip`（i686 + 兼容层 shim，见 `winc/win2000-shim/`；需 SSE2，手动更新）

发布 Winc 新版的步骤：

1. 改 `winc/src/crates/winc-version/src/lib.rs` 里的 `WIN81_BUILD`，编译、打 zip
2. 在 `updates/winc/notes/zh-cn.md`、`en.md` 最前面加一段 `## 0.3.1030-win81.N · 日期`
3. 新建 Release `winc-v0.3.1030-win81.N`，上传 zip（上传后不要再改 zip，签名对应文件内容）
4. `updates/tools/make-appcast.sh <私钥> winc-win81-x64.zip 0.3.1030-win81.N updates/winc/appcast-windows.xml`，提交 appcast

签名私钥不在仓库里；程序里的公钥是 `qhqo14rX7m95fFwZc7RzUTFFFPuqlYdPxBNxPpFfAzA=`。

## 编译要点

- Rust 1.78 起官方 Windows 目标要求 Win10，这里用 Tier-3 目标 `x86_64-win7-windows-gnu`，需 `-Z build-std` 从源码编标准库
- MinGW-w64 GCC，`_WIN32_WINNT=0x0603`
- 编完用 `audit.sh` 一类的方法核对导入表，确认没有 Win10 才有的系统函数

Codex 在一台真实 Win8.1 x64 上测过；Winc 目前只在 Wine 里测过，不保证所有功能都可用。
