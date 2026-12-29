# win81-ports

把只支持 Windows 10+ 的 Rust 程序改到旧版 Windows 上运行的改动集。目前是代码编辑器 Winc，支持 **Windows 8.1 x64**、**Windows 7 / Server 2008 R2 x64** 和 **Windows 2000 SP4 x86**。

| 目录 | 上游 | 基于版本 | 说明 |
| --- | --- | --- | --- |
| `winc/` | [DEEIX-AI/Winc](https://github.com/DEEIX-AI/Winc)（GPL-3.0） | v0.4.0 | 代码编辑器：DPI 接口回退、无 ConPTY 时用 winpty 做内置终端、更新源改为本仓库（签名 appcast + WinHTTP）、MinGW 构建嵌入图标；Win7 和 Win2000 另有兼容层 shim |

Codex CLI 的 Win8.1 版不在本仓库，在 [ayanamiren/codex](https://github.com/ayanamiren/codex)（fork 自 openai/codex，当前 rust-v0.180.0-win81.1）。

`winc/` 目录里：

- `src/`：相对上游改动过或新增的文件，路径与上游仓库一致，直接覆盖到上游对应版本即可
- `*.patch`：同样的改动，git diff 格式（`git apply` 使用）
- `UPSTREAM.txt`：对应的上游提交
- `build*.sh`：在 Linux 上用 MinGW-w64 交叉编译的脚本
- `win7-shim/`、`win2000-shim/`：Win7 / Server 2008 R2 与 Win2000 兼容层的源码
- `README.md`：使用说明（中文）

编译好的 exe / zip 不在仓库的文件里，作为 [Releases](https://github.com/ayanamiren/win81-ports/releases) 的附件发布。

## 发布和更新

| 程序 | 版本号 | Release 标签 | 附件 | 程序怎么发现新版本 |
| --- | --- | --- | --- | --- |
| Winc | `0.4.0-win81.N` | `winc-v0.4.0-win81.N` | `winc-win81-x64.zip`（Win8.1）、`winc-win7-x64.zip`（Win7 / Server 2008 R2）、`winc-win2000-x86.zip`（Win2000 SP4） | Win8.1 包读 `updates/winc/appcast-windows.xml`（Ed25519 签名），提示后打开 Releases 页手动下载；win7 和 Win2000 包手动更新 |

`N` 是在同一个上游版本上的第几次发布；上游出新版后从 1 重新数。只提示、不自动替换文件。

三个包怎么选：

- **Windows 8.1** 用 `winc-win81-x64.zip`。
- **Windows 7 / Windows Server 2008 R2** 用 `winc-win7-x64.zip`——它是 8.1 版原包加一层兼容 DLL（源码在 `winc/win7-shim/`），DLL 必须和 `winc.exe` 同目录，WinRT 功能（PDF 预览/通知类）降级不可用。win7 包不进 appcast，更新提示不要点更新（会换回 8.1 版丢兼容层），新版手动下载 win7 包覆盖。
- **Windows 2000 SP4 x86** 用 `winc-win2000-x86.zip`——i686 构建加兼容层 shim（源码在 `winc/win2000-shim/`），需 SSE2。Win2000 没有 TLS 1.2，更新、插件市场和 LSP 基本不可用，编辑器本体和终端可用。手动更新，更新提示不要点。

发布 Winc 新版的步骤：

1. 改 `winc/src/crates/winc-version/src/lib.rs` 里的 `WIN81_BUILD`，编译、打 zip
2. 在 `updates/winc/notes/zh-cn.md`、`en.md` 最前面加一段新版本的说明
3. 新建 Release，上传三个 zip（上传后不要再改 zip，签名对应文件内容）
4. 用 `updates/tools/make-appcast.sh` 给 Win8.1 包生成签名 appcast，提交 `updates/winc/appcast-windows.xml`

签名私钥不在仓库里；程序里的公钥是 `qhqo14rX7m95fFwZc7RzUTFFFPuqlYdPxBNxPpFfAzA=`。

## 编译要点

- Rust 1.78 起官方 Windows 目标要求 Win10，这里用 Tier-3 目标 `x86_64-win7-windows-gnu`（Win2000 包用 i686 对应目标），需 `-Z build-std` 从源码编标准库
- MinGW-w64 GCC，`_WIN32_WINNT=0x0603`
- 编完用 `audit.sh` 一类的方法核对导入表，确认没有目标系统没有的函数

## 测试情况

- Windows 8.1 x64：真实机器上跑过（0.2.991 起）；0.4.0-win81.2 的更新提示和插件待实机确认
- Windows Server 2008 R2：真实机器上能正常使用
- Windows 2000 SP4：在 QEMU 模拟里验证过启动、编辑、保存和终端；真机未测，奔腾 III 级别机器因缺 SSE2/mfence 跑不了
- Windows XP / Server 2003：原理上 Win2000 包应可运行（缺的 API 只会更少），未实测
