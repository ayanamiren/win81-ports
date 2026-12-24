# Winc Win7 / Server 2008 R2 兼容层

让 8.1 版 Winc（`winc-win81-x64.zip`）在 Windows 7 / Windows Server 2008 R2（6.1）上运行的兼容层。Release 附件 `winc-win7-x64.zip` = 8.1 版原包 + 本目录编译出的 4 个 DLL，程序本身不重编、版本号不变。2026-12-24 在真实 Server 2008 R2 上验证能正常使用。

四个二进制共 828 个导入函数对 6.1 核对过，Win8+ 的只有 6 处，处理如下：

| DLL | 函数 | 做法 |
|---|---|---|
| `api-ms-win-core-path-l1-1-0.dll` | `PathCchStripPrefix` | 自己实现（`path.c`，处理 `\\?\C:\` 和 `\\?\UNC\`） |
| `combase.dll` | `CoCreateFreeThreadedMarshaler`、`CoTaskMemFree` | 转发到 ole32（`combase.def`） |
| `combase.dll` | `CoIncrementMTAUsage` | Win7 的 ole32 没有，用 `CoInitializeEx(COINIT_MULTITHREADED)` 保活 MTA 代替（`combase.c`） |
| `api-ms-win-core-winrt-l1-1-0.dll` | `RoGetActivationFactory` | 返回 `REGDB_E_CLASSNOTREG` 降级（`winrt.c`）：WinRT 功能（PDF 预览/通知类）不可用，其余不受影响 |
| `winc-win7-shim.dll` | `SetFileInformationByHandle` | 走 `NtSetInformationFile` 等效实现（`shim.c`，含信息类映射） |

`SetFileInformationByHandle` 在 kernel32 里，垫片 DLL 够不着，所以 `winc.exe` 和 `winc-pty.exe` 各改了导入表：追加一个导入描述符，把这一处指向 `winc-win7-shim.dll`（`patch_import.py`，只改导入表，代码逻辑零改动，exe 多一个 512 字节段）。

注意：

- 4 个 DLL 必须和 `winc.exe` 在同一目录，缺了启动即失败
- 更新提示不要点更新：会换回 8.1 版并丢掉兼容层。新版发布后手动下载新的 `winc-win7-x64.zip` 覆盖（保留 `data` 文件夹）

构建（Linux + MinGW-w64）：`./build.sh`，产物在 `out/`。然后对 8.1 版的 `winc.exe`、`winc-pty.exe` 各跑一次 `python3 patch_import.py <原exe> <输出exe>`，把 4 个 DLL 和打过补丁的 exe 一起打包。
