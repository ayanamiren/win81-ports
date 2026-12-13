# Winc（Windows 8.1 64 位自编版）

Winc 是一个 Rust 写的代码编辑器。官方版只支持 Windows 10 1809 及以上，这一版是用官方源码重新编译的，可以在 **Windows 8.1 64 位** 上运行。

- 源码版本：Winc **v0.2.991**（github.com/DEEIX-AI/Winc，GPL-3.0 许可）
- 编译目标：`x86_64-win7-windows-gnu`（Rust 1.99.1，标准库从源码编译，MinGW-w64）
- 这是便携版：设置、最近打开的文件夹、未保存内容的备份都存在旁边的 `data` 文件夹里，不写进用户目录

## 怎么用

1. 把整个文件夹解压到任意位置，比如 `D:\winc`
2. 双击 `winc.exe`
3. 想在命令行里打开某个文件或文件夹：`D:\winc\winc.exe 文件或文件夹路径`（也可以把 `bin` 文件夹加进 PATH，然后用 `winc 路径`）

**文件夹里的文件都要放在一起**，尤其是 `winc-pty.exe`、`winpty.dll`、`winpty-agent.exe`，少了终端就用不了。

## 为 8.1 改了什么

| 原来（只在 Win10 上有） | 现在（8.1 上的做法） |
|---|---|
| `GetDpiForWindow`（Win10 1607 起才有，静态导入会导致 8.1 上直接打不开） | 运行时查找；没有就用 8.1 的 `GetDpiForMonitor`（按窗口所在显示器取 DPI），再没有就用 `GetDeviceCaps` |
| 程序图标只在 MSVC 编译时嵌入（我们用的 MinGW 编译会跳过，`winc.exe` 没有图标） | 改成 MinGW 编译时也用 windres 把官方图标（`winc.ico`）和版本信息嵌进 `winc.exe`，资源管理器、任务栏、窗口都能显示 Winc 图标，属性里能看到版本 0.2.991 |
| 内置终端靠 ConPTY（Win10 1809 起才有），8.1 上会提示"终端需要 Windows 10 1809" | 没有 ConPTY 时自动改用 **winpty**（`winpty.dll` + `winpty-agent.exe`，MIT 许可，官方 0.4.3 版，只依赖系统 DLL）。Win10 上照旧用 ConPTY |

其他部分没改：窗口用 winit（本身支持 Win7 起），画面用 CPU 渲染加 GDI 显示，不需要显卡驱动或 DirectX。

已逐个核对 `winc.exe`、`winc-pty.exe`、`winpty.dll`、`winpty-agent.exe` 用到的全部系统函数，对照 Windows 8.1 的函数清单，没有 Win10 才有的函数。

## 少了什么 / 跟官方版的差别

- **WSL 相关功能**：8.1 没有 WSL，用不了；没带 `winc-watch`
- **自动更新 / 更新地址**：官方的更新地址已全部去掉，暂时留空（见下面「更新地址」）。不会检查更新、不会读取更新日志、不会打开官方下载页。千万别去装官方的更新包，官方版在 8.1 上打不开
- **Git**：Winc 调用系统里的 `git` 命令。8.1 上请装 **Git for Windows 2.55.x**（2.56 起不支持 8.1），装完确认 `git` 在 PATH 里
- **SSH 远程**：同样依赖系统里的 `ssh`。8.1 没有自带，可以用 Git for Windows 带的 ssh（把它的 `usr\bin` 加进 PATH）
- **终端（winpty）**：用起来和 Win10 差不多，但 winpty 是"读控制台屏幕再转换"的方式：颜色、全屏程序（比如 vim）偶尔会有显示小问题，中文宽字符偶尔对不齐
- **Windows 10/11 才有的窗口效果**（比如 Win11 圆角）：8.1 上不生效，窗口外观会更朴素一些
- **字体**：用系统自带的 Consolas（代码）、Segoe UI（界面）、微软雅黑（中文）。8.1 都有

## 更新地址（暂时留空）

所有和更新有关的地址都集中在源码的一个文件里：`crates/winc-app/src/update_source.rs`，目前都是空的：

- `UPDATE_BASE`：发布站点根地址。更新日志从 `{UPDATE_BASE}/releases/notes/zh-cn.md` 读取，下载页是 `{UPDATE_BASE}/zh-cn/downloads`
- `UPDATE_CHANNELS`：更新通道（写法 `stable=https://你的地址/releases/stable/`），远端主机的服务进程也从这里下载
- `UPDATE_PUBLIC_KEY`：验证更新包签名用的公钥。通道和公钥都填了才会检查更新

留空时：「关于」页不显示「更新日志」，「软件更新」显示应用内更新不可用；点相关入口只在状态栏提示「此版本未设置更新地址」，不会发出任何网络请求。以后有自己的地址，填进去重新编译即可（也可以在编译时用环境变量 `WINC_UPDATE_BASE`、`WINC_UPDATE_CHANNELS`、`WINC_UPDATE_PUBLIC_KEY` 覆盖）。

「关于」页里的官网、GitHub、Telegram、赞助这几个链接跟更新无关，保留原样。

## 排查

- 终端打不开：确认 `winpty.dll`、`winpty-agent.exe` 和 `winc-pty.exe` 在同一个文件夹
- 设置环境变量 `WINC_WINPTY=1` 可以在 Win10 上也强制用 winpty（排查用）
- 删掉 `data` 文件夹，设置就改存到用户目录（`%APPDATA%\winc`、`%LOCALAPPDATA%\winc`）

## 源码

按 GPL-3.0 的要求，修改过的源码以补丁形式放在 `source\winc-win81.patch`，对应官方 v0.2.991 标签。winpty 的许可证见 `winpty-LICENSE.txt`。

## 测试情况

- 2026-12-14 补上程序图标后重新编译：`winc.exe` 里已有图标（4 种尺寸，图标组编号 1）和版本信息；系统函数重新核对，仍然没有 Win10 才有的；Wine 里窗口正常打开。文件类型图标（.rs、.py 等文件在资源管理器里的图标）官方只由安装包注册，便携版本来就没有，这里也不加

- 2026-12-14 去掉更新地址后重新编译：Wine 里能打开文件，「关于」页正常显示，「更新日志」一项已隐藏，点「软件更新」不崩溃；`winc.exe` 里已经找不到官方更新日志和下载页地址；系统函数重新核对，仍然没有 Win10 才有的

- 在 Linux 上用 Wine 跑过：窗口能打开，代码能正常显示和语法高亮，打字、鼠标、设置页面都正常
- 终端后端单独测过（Wine 里强制用 winpty）：能启动 cmd、输入命令、看到输出、改尺寸、拿到退出码
- **还没在真的 Windows 8.1 上跑过**。Wine 能跑不代表 8.1 一定能跑
