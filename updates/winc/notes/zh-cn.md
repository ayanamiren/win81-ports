## 0.3.1030-win81.2 · 2026-12-26

安全修复版，上游版本仍是 v0.3.1030。修复上游 issue #2767：Markdown 预览下载远程图片时，原来写到临时目录下可预测的 `winc-markdown-images/<hash>.png`，下载中的 `.part<pid>` 临时文件用 `curl -o` 写，会跟随别人预先种下的符号链接覆盖文件（CVSS 6.0，利用前提是共享临时目录里有另一个本地用户能种链接，Windows 每用户独立的 `%TEMP%` 下风险很低）。

- 修复：临时文件改用随机名 + `create_new` 新建（不跟随符号链接），下载内容经管道写进已打开的句柄，不再让 curl 按可预测路径写文件；缓存目录若是符号链接直接拒绝。
- Windows 7 / Server 2008 R2 兼容包同步重打，仍手动更新，不要接受应用内更新提示。
- 其余与 0.3.1030-win81.1 相同。

## 0.3.1030-win81.1 · 2026-12-24

同步官方 Winc v0.3.1030（2026-12-21 稳定版），跳过中间的 0.3.539、0.3.601、0.3.798、0.3.978。带来上游这几版的新功能，包括插件系统、项目内用 `.winc/config.json` 指定语言服务器、Problems 面板、调试配置自动生成等。

- Windows 8.1 兼容改动全部保留：`GetDpiForWindow` 运行时查找并退回 `GetDpiForMonitor`；没有 ConPTY 时内置终端改用随附的 winpty 0.4.3；系统没有 `curl` 时改用 WinHTTP 联网；程序图标和版本信息。
- 更新仍只检查本仓库签名的 `updates/winc/appcast-windows.xml`，发现新版本时提示并打开 GitHub Releases 页手动下载，不自动替换文件，也不会装官方 Win10 版。
- 远端主机服务进程（winc-server）本仓库仍不提供。

## 0.2.991-win81.1 · 2026-12-14

Winc v0.2.991 的 Windows 8.1 x64 便携版第一次通过本仓库发布。

- 在 Windows 8.1 上启动：`GetDpiForWindow` 改为运行时查找，缺少时退回 `GetDpiForMonitor`。
- 内置终端：没有 ConPTY 时自动改用随附的 winpty 0.4.3。
- 更新：检查本仓库 `updates/winc/appcast-windows.xml`（签名核对）；发现新版本时提示，并打开 GitHub Releases 下载页手动下载，不自动替换文件。
- 系统没有 `curl` 时（Windows 8.1）改用系统自带的 WinHTTP 联网。
- 程序图标和版本信息。
