# Zero Terminal · Windows 8.1 64 位移植版

原项目：<https://github.com/zjl1985/zero-terminal>（Rust + CPUI 写的本地终端 / SSH 客户端，官方只支持 Windows 10 1809 及以上）
本版基于上游提交 `c2e5d487`（2026-12-07，版本 0.0.1），编译目标 `x86_64-win7-windows-gnu`，可在 Windows 8.1 64 位上运行。
这一版的版本号：**0.0.1-win81.1**（Release 标签 `zeroterm-v0.0.1-win81.1`）。发布地址：https://github.com/ayanamiren/win81-ports/releases

## 怎么用

1. 把压缩包解压到一个新文件夹，比如 `D:\zeroterm`
2. 双击 `zero-terminal.exe`
3. 在“New session”下面点 **PowerShell** 或 **Command Prompt** 打开本地终端；在 Host 里填 `用户@主机` 或 `~/.ssh/config` 里的别名，点 Connect 连接 SSH

`zero-terminal.exe`、`winpty.dll`、`winpty-agent.exe` 三个文件必须放在同一个文件夹里，缺了后两个，8.1 上打不开终端。

## 为 8.1 做的改动

- **终端后端**：原版只用 Win10 的 ConPTY，在 8.1 上一打开终端就会崩溃。现在启动终端前先检查系统有没有 ConPTY，没有就自动改用旁边的 winpty（官方 0.4.3 x64 版，MIT 许可）。Win10/11 上行为不变。想在 Win10 上也强制用 winpty，可以设置环境变量 `ZERO_TERMINAL_WINPTY=1`
- **本地 shell**：新增 **Command Prompt**（cmd）。PowerShell 会优先找 PowerShell 7，没有就用 8.1 自带的 Windows PowerShell 5.1。装了 Git for Windows 时还会出现 Git Bash
- **SSH**：8.1 没有自带 OpenSSH。现在会依次找 PATH 里的 `ssh.exe`、`C:\Windows\System32\OpenSSH\ssh.exe`、Git for Windows 自带的 `usr\bin\ssh.exe`。都找不到时会提示“找不到 ssh.exe，请安装 Git for Windows 2.55.x”
- **程序图标**：交叉编译时用 MinGW 的 windres 把图标打进 exe
- **检查更新（新加）**：原版没有更新功能。现在启动约 5 秒后在后台查一次 GitHub 仓库 ayanamiren/win81-ports 的 Releases，找标签以 `zeroterm-v` 开头、版本比当前新的发布；有的话标题栏右边出现 **Update 新版本号** 按钮，点一下用浏览器打开那个发布的下载页，手动下载解压覆盖。**不会自动下载或替换文件**；没网、GitHub 打不开时什么也不显示。联网用系统自带的 WinHTTP（8.1 没有 curl），代理按系统（IE）代理设置；也认 `https_proxy` 环境变量（支持 `http://用户:密码@主机:端口`）。不想检查可以设置环境变量 `ZERO_TERMINAL_NO_UPDATE_CHECK=1`
- **版本号约定**：`上游版本-win81.第几次`，例如 `0.0.1-win81.1`、`0.0.1-win81.2`；上游出新版后从 `-win81.1` 重新数

源码改动见 `source\zeroterm-win81.patch`（9 个文件，对上游提交 `c2e5d487` 的补丁）。

## 系统函数检查

exe 导入的 427 个系统函数（新增的是 WinHTTP 和打开浏览器用的 `ShellExecuteW`，8.1 都有）已对照 MinGW 头文件逐个核对：在 Windows 8.1（`_WIN32_WINNT=0x0603`）下都有声明，没有 Win10 专属的。Win10 才有的函数（`GetDpiForWindow`、`SetProcessDpiAwarenessContext`、`AdjustWindowRectExForDpi`、`CreatePseudoConsole` 等）都只在运行时查找，找不到就用老办法。

## 和官方版的区别 / 局限

- 需要 Git for Windows **2.55.x** 才能用 SSH 和远程文件（SFTP）。2.56 开始不支持 8.1 了
- 终端走 winpty：它是读取隐藏控制台的画面再转换出来的，颜色、vim 这类全屏程序、中文宽字符偶尔会显示不太对；鼠标操作不会传进终端里的程序
- 8.1 没有 Win10/11 的圆角、Snap 布局等窗口效果
- 界面字体用系统的 Segoe UI 和 Consolas（8.1 自带），中文用微软雅黑
- 原项目是 0.0.1 的早期版本，本身功能还不多
- 不要用官方版覆盖，官方版在 8.1 上打不开

## 排查

- 点 PowerShell / Command Prompt 后报“找不到 winpty.dll 和 winpty-agent.exe”：确认这两个文件和 exe 在同一个文件夹
- 报“winpty: cannot start winpty-agent.exe”：可能被杀毒软件拦了，把这个文件夹加入白名单
- SSH 报找不到 ssh.exe：安装 Git for Windows 2.55.x，或者把装好的 `ssh.exe` 所在文件夹加进 PATH

## 许可

上游仓库目前**还没有发布许可证**（截至提交 `c2e5d487`）。本仓库暂按 MIT 对待这部分移植改动，等上游正式发布开源协议后再按上游协议调整。winpty 按 MIT 许可（见 `winpty-LICENSE.txt`）。

## 测试情况

- 2026-12-14 加上检查更新后重新编译：系统函数重新核对，没有 Win10 才有的；Wine 里启动后确实经 WinHTTP 通过代理连到 api.github.com（这台测试机的网络会替换 HTTPS 证书，Wine 不认，所以请求按设计静默失败，界面不受影响）。**仓库还没有 zeroterm 的 Release，「Update」按钮要等发布第二版后才可能出现，还没实测**
- 只在 Linux 的 Wine 里测过：窗口正常显示；强制使用 winpty 打开 Command Prompt，能输入命令、显示输出，输入 `exit` 后会话显示 Ended，winpty 进程正常退出；没有 ssh.exe 时会显示上面的中文提示
- **还没在真正的 Windows 8.1 上跑过**，PowerShell、Git Bash、真实 SSH 连接和 SFTP 文件浏览都没测
