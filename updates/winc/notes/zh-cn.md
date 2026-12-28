## 0.4.0-win81.2 · 2026-12-28

Windows 7 / Server 2008 R2 包：官方 code 插件现在能跑（新增 synch shim 补 `WaitOnAddress`/`WakeByAddress*`，shim 另补 `GetSystemTimePreciseAsFileTime`/`ProcessPrng`；只在 Windows 8 之前的系统上给插件进程 PATH 加 shim 目录并改指向导入，插件更新后自动重打）。pdfium 插件预计仍失败（`pdfium.dll` 子系统标 10.0），语言服务器外部程序在 2008 R2 上仍不在覆盖范围。Windows 8.1 版功能与 win81.1 无变化。

## 0.4.0-win81.1 · 2026-12-28

同步官方 Winc v0.4.0。

- 语言服务器/调试适配器拆成官方 per-language 插件，升级前用过某种语言服务的自动从插件市场安装；插件下载仅限 HTTPS 并核对 SHA-256，8.1 上走系统 WinHTTP。插件预编译程序由官方按 Win10 构建，个别可能在 8.1 上跑不起来，那时只是该语言没有 LSP，编辑器不受影响。
- 代码插件系统、插件市场直装。
- 用户体验改进计划：这一版没有编译上报端点，不上报；设置里也有开关。
- Markdown 远程图片临时文件符号链接问题（上游 #2767）已由上游修复，另保留符号链接缓存目录拒绝。
- 更新仍只检查本仓库签名 appcast，提示后打开 Releases 页手动下载，不自动替换。
