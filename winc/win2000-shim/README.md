# Winc Win2000 兼容层

把 Winc 0.4.0（i686）跑在 Windows 2000 SP4 上的 shim 源码与构建脚本。
发布包是 Release `winc-v0.4.0-win81.2` 的第三个附件 `winc-win2000-x86.zip`，
使用说明见包内 `README-2000.txt`（本目录同名文件）。

- `src/w2kshim.c`：兼容层本体——SRWLock/ConditionVariable/Fls/InitOnce/
  WaitOnAddress 等 Rust std 地基真实现 + 应用层降级（dwmapi/触摸/DPI/
  Cred*/SHGetKnownFolderPath 换 CSIDL 等）+ GetProcAddress 拦截兜底
  （keyed events、Command::output 匿名管道模拟）
- `src/fwd.c` + `src/*.def`：8 个同名转发 DLL（dwmapi/combase/propsys/
  uxtheme/bcrypt/api-ms-*，Win2000 上不存在，只导出 Winc 用到的函数）
- `winc-src-win2000.patch`：Winc 本体源码改动（字体回退、旧版文件对话框、
  winpty 加载标志回退、终端 job 标志回退等，运行时版本判断，
  不影响 win81/win7 包）
- `build_phase2.sh`：全流水线（shim + 转发 DLL + 导入库 + 打包）
- `audit.py`：导入审计（对照 Win2000 导出表）
- `patch_imports.py` / `retarget_imports.py` / `gen_import_libs.py`：导入表工具

注意：Win2000 加载器对导入描述符数量有上限（88–108 之间），所以走
链接期导入库路线（dlltool 生成 libw2kshim.a 排系统库前），不要用
逐函数重定向堆描述符。CPU 需 SSE2，奔腾 III 跑不了。
更新/插件市场/LSP 在 Win2000 上基本不可用（无 TLS 1.2），手动更新，
不要接受应用内更新提示。
