Winc for Windows 2000（0.4.0-win81.2 的 Win2000 包）
====================================================

这是把 Winc 0.4.0 本体移植到 Windows 2000 SP4（x86）的构建，
与 win81 包、win7 包同属 0.4.0-win81.2 发布。所有文件必须
放在同一个目录里，不要拆开：

  winc.exe            编辑器本体（i686，链接期导入 w2kshim）
  winc-pty.exe        终端辅助进程
  winpty.dll          winpty 0.4.3 i686 重编（Win2000 兼容改动）
  winpty-agent.exe    winpty 代理进程
  w2kshim.dll         Win2000 兼容层（SRWLock/ConditionVariable/
                      Fls/InitOnce 等 std 地基 + 应用层降级实现）
  dwmapi.dll 等 8 个  同名转发 DLL（Win2000 上不存在的系统 DLL，
                      只导出 Winc 实际用到的函数，转发到 w2kshim）

用法：解压到任意目录（建议纯英文路径），双击 winc.exe。
要求：Windows 2000 SP4（winhttp 需要 SP3+），且 CPU 需支持
SSE2（奔腾 4 / Athlon 64 级别起；奔腾 III 跑不了，Rust 标准库
用了 mfence 等指令）。不要把这些 DLL 拷进 System32，也不要
覆盖系统文件；它们只对同目录的 winc 生效，shim DLL 必须与
winc.exe 放在同一目录。

预期能用的：编辑器本体（打开/编辑/保存/语法高亮/搜索）、
winpty 终端、自绘标题栏和设置页开关。
预期不能用/降级的（Win2000 无 TLS 1.2 等先天限制）：
  - 更新检查、插件市场、HTTPS 相关功能基本不可用
    （应干净报错/超时，不崩编辑器）
  - LSP / code 插件基本不可用
  - 凭据存储（Cred*）、拖出文件、触摸、DPI 缩放、毛玻璃关闭

更新：Win2000 包不在更新源（appcast）里，手动更新——新包
从 GitHub Releases 手动下载。不要接受应用内更新提示，
否则会下到 Windows 8.1 版替换掉兼容层，Win2000 上打不开。

说明：本包在 QEMU 虚拟机（Windows 2000 Professional SP4，
core2duo CPU 模拟）里测过启动/编辑/保存/终端/标题栏/开关，
不等于真机验证。崩溃时请保留 Dr. Watson 日志
（drwtsn32.log）和错误框截图。

源码：shim 源码与 Winc 本体改动补丁在仓库
ayanamiren/win81-ports 的 winc/win2000-shim/ 目录。
