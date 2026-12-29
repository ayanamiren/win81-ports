# Winc（Windows 8.1 64 位自编版）

Winc 是一个 Rust 写的代码编辑器。官方版只支持 Windows 10 1809 及以上，这一版是用官方源码重新编译的，可以在 **Windows 8.1 64 位** 上运行。

- 源码版本：Winc **v0.4.0**（github.com/DEEIX-AI/Winc，GPL-3.0 许可）
- 这一版的版本号：**0.4.0-win81.2**（「关于」页显示这个；Release 标签 `winc-v0.4.0-win81.2`）
- 发布和更新：https://github.com/ayanamiren/win81-ports
- 编译目标：`x86_64-win7-windows-gnu`（Rust 1.99.1，标准库从源码编译，MinGW-w64）
- 这是便携版：设置、最近打开的文件夹、未保存内容的备份都存在旁边的 `data` 文件夹里，不写进用户目录

## 选哪个包

| 系统 | 包 |
|---|---|
| Windows 8.1 x64 | `winc-win81-x64.zip` |
| Windows 7 / Server 2008 R2 x64 | `winc-win7-x64.zip`（8.1 版 + 兼容 DLL，DLL 必须和 `winc.exe` 放在一起；手动更新，不要接受应用内更新提示） |
| Windows 2000 SP4 x86（需 SSE2 级 CPU，奔腾 III 不行） | `winc-win2000-x86.zip`（i686 版 + Win2000 兼容层 shim，DLL 必须和 `winc.exe` 同目录；更新/插件市场/LSP 基本不可用，手动更新，不要接受应用内更新提示。说明见包内 `README-2000.txt`，shim 源码在 `win2000-shim/`） |

## 怎么用

1. 把整个文件夹解压到任意位置，比如 `D:\winc`
2. 双击 `winc.exe`
3. 想在命令行里打开某个文件或文件夹：`D:\winc\winc.exe 文件或文件夹路径`（也可以把 `bin` 文件夹加进 PATH，然后用 `winc 路径`）

**文件夹里的文件都要放在一起**，尤其是 `winc-pty.exe`、`winpty.dll`、`winpty-agent.exe`，少了终端就用不了。

## 为 8.1 改了什么

| 原来（只在 Win10 上有） | 现在（8.1 上的做法） |
|---|---|
| `GetDpiForWindow`（Win10 1607 起才有，静态导入会导致 8.1 上直接打不开） | 运行时查找；没有就用 8.1 的 `GetDpiForMonitor`（按窗口所在显示器取 DPI），再没有就用 `GetDeviceCaps` |
| 程序图标只在 MSVC 编译时嵌入（我们用的 MinGW 编译会跳过，`winc.exe` 没有图标） | 改成 MinGW 编译时也用 windres 把官方图标（`winc.ico`）和版本信息嵌进 `winc.exe`，资源管理器、任务栏、窗口都能显示 Winc 图标，属性里能看到版本 0.4.0 |
| 联网（检查更新、读更新日志）靠系统的 `curl`，8.1 没有自带 | 没有 `curl` 时改用系统自带的 **WinHTTP**（8.1 支持 TLS 1.2）；代理按系统（IE）代理设置自动选，Winc 设置里填了 HTTP 代理就用它（支持 `http://用户:密码@主机:端口`） |
| 内置终端靠 ConPTY（Win10 1809 起才有），8.1 上会提示"终端需要 Windows 10 1809" | 没有 ConPTY 时自动改用 **winpty**（`winpty.dll` + `winpty-agent.exe`，MIT 许可，官方 0.4.3 版，只依赖系统 DLL）。Win10 上照旧用 ConPTY |

其他部分没改：窗口用 winit（本身支持 Win7 起），画面用 CPU 渲染加 GDI 显示，不需要显卡驱动或 DirectX。

已逐个核对 `winc.exe`、`winc-pty.exe`、`winpty.dll`、`winpty-agent.exe` 用到的全部系统函数，对照 Windows 8.1 的函数清单，没有 Win10 才有的函数。

## 少了什么 / 跟官方版的差别

- **WSL 相关功能**：8.1 没有 WSL，用不了；没带 `winc-watch`
- **更新**：官方的更新地址已全部换成 GitHub 仓库 ayanamiren/win81-ports（见下面「更新」）。千万别去装官方的更新包，官方版在 8.1 上打不开
- **Git**：Winc 调用系统里的 `git` 命令。8.1 上请装 **Git for Windows 2.55.x**（2.56 起不支持 8.1），装完确认 `git` 在 PATH 里
- **SSH 远程**：同样依赖系统里的 `ssh`。8.1 没有自带，可以用 Git for Windows 带的 ssh（把它的 `usr\bin` 加进 PATH）
- **终端（winpty）**：用起来和 Win10 差不多，但 winpty 是"读控制台屏幕再转换"的方式：颜色、全屏程序（比如 vim）偶尔会有显示小问题，中文宽字符偶尔对不齐
- **Windows 10/11 才有的窗口效果**（比如 Win11 圆角）：8.1 上不生效，窗口外观会更朴素一些
- **字体**：用系统自带的 Consolas（代码）、Segoe UI（界面）、微软雅黑（中文）。8.1 都有
- **语言服务器/调试适配器（0.4.0 起）**：官方把内置的拆成了 per-language 插件，升级前用过某种语言服务的会自动从插件市场安装对应插件（下载走 WinHTTP 回退、带 SHA256 校验）。插件里的预编译程序由官方按 Win10 构建，个别可能在 8.1 上跑不起来；跑不起来时只是该语言没有 LSP，编辑器本身不受影响，PATH 里自己装的语言服务器照常可用
- **用户体验改进计划（遥测）**：官方构建会编译进上报端点；这一版没有编译端点，不上报。设置里也有开关

## 更新（GitHub 仓库 ayanamiren/win81-ports）

- **检查**：启动约 5 秒后、之后每 24 小时检查一次（设置里可关），读取仓库里的 `updates/winc/appcast-windows.xml`（经 raw.githubusercontent.com）。appcast 带 Ed25519 签名，签名对不上就当没有更新，别人没法伪造
- **发现新版本时**：状态栏和「软件更新」页提示新版本号，点一下打开 GitHub Releases 下载页 https://github.com/ayanamiren/win81-ports/releases ，**手动下载 zip、解压覆盖**（`data` 文件夹保留就不会丢设置）。便携版不会自己替换文件——这是 Winc 原本对便携版的设计，没有改成半自动
- **更新日志**：「关于」页的「更新日志」从仓库 `updates/winc/notes/zh-cn.md` 读取
- **版本号**：`上游版本-win81.第几次`，例如 `0.3.1030-win81.1`、`0.3.1030-win81.2`；上游出新版后从 `-win81.1` 重新数。Release 标签加前缀 `winc-v`
- **远端主机服务进程**（winc-server）：仓库不提供，远端功能会照常提示这个构建没有服务进程
- 地址都在源码 `crates/winc-app/src/update_source.rs` 一个文件里；改成空字符串就关闭对应功能（也可以在编译时用 `WINC_UPDATE_CHANNELS`、`WINC_UPDATE_PUBLIC_KEY`、`WINC_UPDATE_NOTES`、`WINC_UPDATE_DOWNLOADS`、`WINC_UPDATE_NOTES_PAGE` 覆盖）

「关于」页里的官网、GitHub、Telegram、赞助这几个链接跟更新无关，保留原样。

## 排查

- 终端打不开：确认 `winpty.dll`、`winpty-agent.exe` 和 `winc-pty.exe` 在同一个文件夹
- 设置环境变量 `WINC_WINPTY=1` 可以在 Win10 上也强制用 winpty（排查用）
- 删掉 `data` 文件夹，设置就改存到用户目录（`%APPDATA%\winc`、`%LOCALAPPDATA%\winc`）

## 源码

按 GPL-3.0 的要求，修改过的源码以补丁形式放在 `source\winc-win81.patch`，对应官方 v0.4.0 标签。winpty 的许可证见 `winpty-LICENSE.txt`。

## 测试情况

- 2026-12-28 同步官方 v0.4.0 后重新编译：系统函数逐个核对（`winc.exe` 425 个、`winc-pty.exe` 132 个、`winpty.dll` 127 个、`winpty-agent.exe` 156 个，共 840 个），没有 Win10 才有的；`winc.exe` 里是本仓库的更新地址和公钥，找不到官方更新地址；Wine 里窗口正常打开（首次启动的设置页，含插件开关）。真实 Windows 8.1 上待用户确认这一版
- 上一版 0.2.991-win81.1 已在真实 Windows 8.1 上确认可用
