# win81-ports

把只支持 Windows 10+ 的 Rust 程序改到 **Windows 8.1 x64** 上运行的改动集。

| 目录 | 上游 | 基于版本 | 说明 |
|---|---|---|---|
| `winc/` | [DEEIX-AI/Winc](https://github.com/DEEIX-AI/Winc)（GPL-3.0） | v0.2.991 | 代码编辑器：DPI 接口回退、无 ConPTY 时用 winpty 做内置终端、更新地址留空、MinGW 构建嵌入图标 |
| `zeroterm/` | [zjl1985/zero-terminal](https://github.com/zjl1985/zero-terminal)（上游暂未发布许可证，暂按 MIT 对待，待上游发布后调整） | c2e5d487（v0.0.1） | 终端 / SSH 客户端：无 ConPTY 时用 winpty、增加 cmd、自动找 Git 自带的 ssh.exe、MinGW 构建嵌入图标 |
| `codex/` | [openai/codex](https://github.com/openai/codex)（Apache-2.0） | rust-v0.177.3 | Codex CLI：8.1 控制台兼容（ANSI→控制台 API 转换）、Win10 专属函数的 8.1 替代实现、ConPTY→管道回退 |

每个目录里：

- `src/`：相对上游改动过或新增的文件，路径与上游仓库一致，直接覆盖到上游对应版本即可
- `*.patch`：同样的改动，git diff 格式（`git apply` 使用）
- `UPSTREAM.txt`：对应的上游提交
- `build*.sh`：在 Linux 上用 MinGW-w64 交叉编译 `x86_64-win7-windows-gnu` 的脚本
- `README.md`：使用说明（中文）

编译好的 exe / zip 不在仓库里（体积大，且是二进制）。

## 编译要点

- Rust 1.78 起官方 Windows 目标要求 Win10，这里用 Tier-3 目标 `x86_64-win7-windows-gnu`，需 `-Z build-std` 从源码编标准库
- MinGW-w64 GCC，`_WIN32_WINNT=0x0603`
- 编完用 `audit.sh` 一类的方法核对导入表，确认没有 Win10 才有的系统函数

两个程序都只在 Wine 和一台真实 Win8.1 x64 上测过，不保证所有功能都可用。
