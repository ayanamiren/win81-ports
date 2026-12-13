# Codex CLI（Windows 8.1 64 位重编译版，win81 fix 4）

## 这是什么
- OpenAI 开源的 **Codex CLI 0.177.3**（GitHub 标签 `rust-v0.177.3`），是 2026-12-13 能拿到的最新正式版。我用源码重新编译，让它能在 Windows 8.1 上运行。
- 编译目标是 `x86_64-win7-windows-gnu`，也就是 Rust 官方以 Win7 为最低要求的目标，用 MinGW-w64 交叉编译。编译器用的是 Rust 1.99.1（和 Codex 官方指定的版本一致），标准库自己从源码编译（`-Z build-std`）。
- **只有 64 位版本。** 32 位的 Windows 8.1 用不了。
- 文件：`codex.exe`，**753,925,834 字节**（约 754 MB；保留了函数名符号，方便定位错误）。也可以下载压缩包 `codex-win81-x64.zip`，内容一样。
- 怎么确认自己运行的是这一版：在 `codex.exe` 上点右键 → 属性，看“大小”是不是 753,925,834 字节。
- SHA256：`22179c00ec44104508e141cd53597eb25e260d69c9000e00910a6b1f2ec91026`

## win81 fix 4（2026-12-14 更新）
**1. 在 Winc 内置终端里运行乱码 → 已修**
- 原因：fix 3 只要看到环境变量 `TERM_PROGRAM`（还有 `WT_SESSION`、`MSYSTEM` 等）就认为“这个终端自己能解释 ANSI 控制码”，直接把控制码写出去。Winc 的内置终端会设 `TERM_PROGRAM=winc`，但它在 8.1 上是通过 winpty 读一个隐藏的老式控制台的画面，老控制台不认识控制码，于是控制码被当成文字显示出来。
- 现在按真实能力判断：先试着给控制台打开 Win10 的“虚拟终端”模式，并读回来确认真的打开了；打得开（Win10/11）就直接输出 ANSI。打不开（8.1）时，只有 ConEmu、ANSICON 这类真正会接管控制台输出、自己解释控制码的宿主才直接输出 ANSI，其他情况（Winc 内置终端、8.1 自带黑框、mintty + winpty 等）一律用 8.1 控制台 API 画界面。`TERM_PROGRAM` 之类的变量不再作数。
- 手动切换照旧：`CODEX_WIN81_VT=translate` 强制用控制台 API 画，`CODEX_WIN81_VT=ansi` 强制直接输出 ANSI。

**2. ConEmu 里中文重复显示（“出出错错”）→ 已修**
- 只要有任何一个 ConEmu 的环境变量（`ConEmuPID`、`ConEmuServerPID`、`ConEmuWorkDir` 等），就认定是 ConEmu，交给 ConEmu 自己显示，不再两边一起画。所以 `$env:CODEX_WIN81_VT="ansi"` 不用再设了。
- 用控制台 API 画中文时，会给每个中文字的前后两格打上“前半/后半”标记，不会被画成两个字。

**3. 中文占几格，启动时实测**
- 8.1 的老控制台在中文代码页（936）下中文占两格，在 437、65001 等代码页下只占一格。启动时会实际写一个中文字量一下（量完立刻擦掉），按结果排版：占一格时在每个中文字后面补一个空格，后面的内容就不会错位。
- 想强制指定可以设 `CODEX_WIN81_WIDE=2` 或 `CODEX_WIN81_WIDE=1`。

**4. 默认不再启动后台服务**
- 这个版本的 Codex 默认会自动启动一个后台服务（daemon），它需要官方完整安装包，单个 exe 没有，所以会报 “this CLI has no complete local package”。现在这个自编译版默认关闭它，不用再加 `--no-daemon`，`config.toml` 里也不用写 `daemon_auto_start = false`。真想开可以在 `config.toml` 里写 `[features]` 下 `daemon_auto_start = true`。

**测试情况**：在 Wine 里模拟 8.1 控制台测过：设 `TERM_PROGRAM=winc` 时会自动改用控制台 API 画界面，主界面、输入框、中文提问都显示正常，没有控制码乱码，也没有后台服务报错；有 ConEmu 变量时直接输出 ANSI；`CODEX_WIN81_VT` 手动切换有效。新增的系统函数只有 `ReadConsoleOutputAttribute`、`ReadConsoleOutputCharacterW`（Windows 2000 起就有），导入表核对仍然没有 Win10 才有的函数。**还没在真 8.1 上测过。**

## win81 fix 3（2026-12-13 更新）
fix 2 在真 8.1 上还是报 `参数错误。 (os error 87)`。这一版的思路是：能换成 8.1 自带 API 的都换掉，换不了的也不再让程序退出，而且出错时会自己写下出错位置。

**1. 控制台全部改用 8.1 能用的方式**
- 8.1 的控制台不认识 Win10 的“虚拟终端”参数（`ENABLE_VIRTUAL_TERMINAL_PROCESSING` 等）。现在程序里所有 `SetConsoleMode` 调用都会经过一层兼容：遇到 87 错误，就去掉 8.1 不认识的那几位再设置一次，并当作成功。这样不管是 Codex 自己还是它用的库（crossterm 等）开 VT 模式，都不会因为这个退出。
- **新增：用 8.1 控制台 API 画界面。** 在 8.1 自带的黑框（cmd / PowerShell 窗口，conhost）里运行时，Codex 输出的 ANSI 控制码会在程序内部被翻译成 8.1 自带的控制台函数：`SetConsoleCursorPosition`（移动光标）、`SetConsoleTextAttribute`（颜色）、`FillConsoleOutputCharacterW/Attribute`（清屏、清行）、`ScrollConsoleScreenBufferW`（滚动区域、插入/删除行）、`ReadConsoleOutputW/WriteConsoleOutputW`（备用屏幕）、`SetConsoleCursorInfo`（显示/隐藏光标）、`SetConsoleTitleW`（窗口标题）。**所以现在不装 ConEmu 也能用交互界面。**
  - 真彩色和 256 色会自动换成最接近的 16 色，粗体变高亮色。下划线、斜体这类 8.1 控制台不支持的效果直接忽略。
  - 中文按两格宽处理，写到行尾时不会把整屏往上推一行。
- 在 ConEmu（开了 ANSI）、ANSICON、Git Bash/MSYS 里运行时，这些终端自己就能解释 ANSI 控制码，所以 Codex 会直接输出 ANSI，不做翻译。（fix 4 改了判断方法，见上面。）
- 想手动切换可以设环境变量 `CODEX_WIN81_VT`：`translate` 表示强制用 8.1 控制台 API 画，`ansi` 表示强制直接输出 ANSI。
- 检测到老控制台时，仍会自动设置 `TERM=xterm-256color`。

**2. 以前那 7 个 Win10 函数，现在大多换成了 8.1 上能真正用的实现**（Win10/11 上仍然调用系统原版）
- `GetDiskSpaceInformationW` → 改用 8.1 的 `GetDiskFreeSpaceW` + `GetDiskFreeSpaceExW` 算出磁盘空间。
- `CreateFileMappingFromApp` / `MapViewOfFileFromApp` → 改用 `CreateFileMappingW` / `MapViewOfFile`。
- `IsApiSetImplemented` → 改为用 `GetModuleHandleA` / `LoadLibraryExA` 检查系统能不能加载这个组件。
- `CompareObjectHandles` → 两个句柄相同就直接判定相同；如果都是磁盘文件，就用 `GetFileInformationByHandle` 比较“卷序列号 + 文件编号”。其他类型的句柄保守地判为不同。
- `DeriveCapabilitySidsFromName` → 按 Windows 的算法自己算：名字转大写后做 SHA-256（用 8.1 自带的 `BCryptCreateHash` 系列函数），再拼成 `S-1-15-3-1024-…` 和 `S-1-5-32-…` 两个 SID。
- `ResizePseudoConsole`（ConPTY，Win10 1809 才有）→ 8.1 上没有 ConPTY。现在需要“伪终端”运行命令时，会自动改用普通管道运行，不会报错。代价是被运行的程序不知道自己在终端里，个别需要交互的命令（比如要你按键确认的）可能表现不同。

**3. 出错时自动定位**
- 在老控制台上（或者设置了 `CODEX_WIN81_DEBUG=1`），程序会把每一次“参数错误（87）”连同调用位置（函数名）写进日志：
  `%TEMP%\codex-win81-debug.log`
  已知无害的情况（比如 Rust 标准库自己先试 Win10 接口、失败后再换老接口）不写进日志。
- 如果程序因错误退出，会显示一行 `[codex win81] 出错了。详细日志（含出错位置）: …`，日志最后一段 `==== fatal error` 是完整的错误链，每一步都带名字（例如 `tui::init: enable_raw_mode: …`）。**如果还是出错，把这个日志文件发给我就能看到具体是哪一行。**
- 这一版保留了函数名符号，所以日志里的调用栈是能看懂的函数名，不再是一排 `<unknown>`。exe 因此变大了。
- 其他测试开关（一般用不到）：`CODEX_WIN81_TRACE_ERR=87,33` 指定要记录的错误码；`CODEX_WIN81_SIMULATE_LEGACY=1` 在 Win10 或 Wine 上模拟 8.1 控制台，是我测试用的。

**4. 逐个核对了导入表**
把 exe 用到的所有系统函数，和 MinGW-w64 头文件里按 Windows 8.1（`_WIN32_WINNT=0x0603`）条件声明的函数逐个比对，没有发现只有 Win10 才有的函数。

**测试情况**：在 Wine 里模拟 8.1 控制台（VT 参数一律返回 87）测过：交互界面能进入主界面，能输入、提交，遇到网络错误也能正常显示，按 Ctrl+C 能正常退出；用 8.1 控制台 API 画的界面排版正确。**还没在真 8.1 上测过。**

## win81 fix 2（2026-12-13 更新）
- **修复**：在真 8.1 上直接运行 `codex.exe` 进入交互界面时报 `参数错误。 (os error 87)` 并退出。原因是 Codex 启动界面时要开启 Win10 才有的控制台“虚拟终端”模式（`ENABLE_VIRTUAL_TERMINAL_PROCESSING` / `ENABLE_VIRTUAL_TERMINAL_INPUT`），8.1 的控制台不认识这个参数。
- 现在这些调用失败时不再退出：输出端退回普通模式，键盘输入保持老式的“输入记录”模式（8.1 能正常读键盘）；括号粘贴开不了也不报错。Win10/11 上行为不变。
- 检测到是 8.1 这种老控制台时，Codex 会自动把 `TERM` 设为 `xterm-256color`，让界面用 ANSI 控制码绘制。ConEmu 能解释这些控制码。（fix 3 起，8.1 自带的黑框也能正常显示，见上面；另外 fix 3 不再自动切换代码页，因为界面输出和键盘输入都直接走 Unicode 版的系统函数，中文不受代码页影响。需要的话 `codex-conemu.bat` 里仍会执行 `chcp 65001`。）

## 为了兼容 8.1 改了什么
1. **去掉了 7 个 Windows 10 才有的系统函数的直接引用**：`ResizePseudoConsole`、`GetDiskSpaceInformationW`、`CreateFileMappingFromApp`、`MapViewOfFileFromApp`、`IsApiSetImplemented`、`CompareObjectHandles`、`DeriveCapabilitySidsFromName`。
   官方版直接依赖这些函数，8.1 上一打开就会报“找不到入口点”或“缺少 api-ms-win-…dll”。我加了一层兼容：运行时先查系统有没有这个函数，有就调用，没有就返回“不支持”，其中两个内存映射函数会自动改用老 API。
   改完后我逐个核对了 exe 的导入表，剩下的系统函数都是 Windows 8 / 8.1 自带的。
2. **没编进 JavaScript 代码执行模块（V8 引擎）**。这个模块本来就是单独的程序，不在 `codex.exe` 里。它只影响 Codex 的实验性“代码模式”，普通对话、改代码、跑命令都不受影响。
3. 体积大是因为界面模块 `codex-tui` 用了最低优化级别编译。编译机内存只有 6 GB，开高优化会内存不够。功能完全一样，只是文件大、启动稍慢。

## 已知风险（我没有 Win8.1 真机，这些都还没测过）
- **只在 Wine（Linux 上模拟 Windows 的软件）里试过**：`codex --version` 输出 `codex-cli 0.177.3`，`codex exec --help` 也正常。Wine 跑通不代表真 8.1 一定行，请你在自己电脑上跑一下。
- **Windows 沙箱**：Codex 在 Windows 上会用系统沙箱限制它执行的命令，这套机制是按 Win10/11 设计的，8.1 上很可能用不了。遇到命令执行失败，就用下面的“关闭沙箱”配置，但关掉后 Codex 跑的命令就不受限制了，只在你信任的文件夹里用。
- **界面显示**：fix 3 起在 8.1 自带的命令提示符里改用老式控制台 API 绘制，只有 16 色，没有下划线/斜体。如果显示还有问题，可以设 `set CODEX_WIN81_VT=ansi` 后在 ConEmu 里运行，或者改用 `codex exec "你的要求"`。
- **HTTPS 证书**：8.1 的根证书如果太久没更新，连接 API 可能报证书错误。先把 Windows 更新打满，或者装一下根证书更新包。
- 需要 64 位的 Windows 8.1，建议先把系统更新装全。

## 怎么接入 OpenAI 兼容的 API
⚠️ 这个版本的 Codex **只支持 Responses 接口**（`/v1/responses`），老的 `chat/completions` 接口已经被官方删掉了。你的 API 服务商必须支持 Responses 接口，不支持的话会直接报错。

1. 新建文件夹 `C:\Users\你的用户名\.codex\`，在里面新建 `config.toml`，内容如下（把网址、模型名换成你自己的）：

```toml
model = "gpt-5.1-codex"          # 换成服务商提供的模型名
model_provider = "myapi"

# 8.1 上建议先关掉沙箱（见上面的风险说明）
sandbox_mode = "danger-full-access"
approval_policy = "on-request"

[model_providers.myapi]
name = "My API"
base_url = "https://你的服务商地址/v1"
env_key = "MYAPI_KEY"
wire_api = "responses"
```

2. 打开命令提示符，先设置 Key（只在当前窗口有效）：

```
set MYAPI_KEY=你的key
```

想永久保存可以用 `setx MYAPI_KEY 你的key`，执行后要重新打开窗口才生效。

3. 进到你的项目文件夹运行：

```
codex.exe
```

或者用一次性模式：

```
codex.exe exec "帮我看看这个项目是干什么的"
```

用 OpenAI 官方账号的话，直接运行 `codex.exe login` 也可以，不过需要能正常访问 OpenAI。

## 源码与许可
Codex 源码来自 https://github.com/openai/codex（Apache-2.0 许可）。除了上面说的兼容层和去掉 V8 模块，没有改动任何功能代码。
