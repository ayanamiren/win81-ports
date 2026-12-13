## 0.2.991-win81.1 · 2026-12-14

Winc v0.2.991 的 Windows 8.1 x64 便携版第一次通过本仓库发布。

- 在 Windows 8.1 上启动：`GetDpiForWindow` 改为运行时查找，缺少时退回 `GetDpiForMonitor`。
- 内置终端：没有 ConPTY 时自动改用随附的 winpty 0.4.3。
- 更新：检查本仓库 `updates/winc/appcast-windows.xml`（签名核对）；发现新版本时提示，并打开 GitHub Releases 下载页手动下载，不自动替换文件。
- 系统没有 `curl` 时（Windows 8.1）改用系统自带的 WinHTTP 联网。
- 程序图标和版本信息。
