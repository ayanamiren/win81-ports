@echo off
rem 在 ConEmu 里启动 Codex 的交互界面（Windows 8.1）
rem 把这个文件和 codex.exe 放在同一个文件夹，在 ConEmu 里运行它
chcp 65001 >nul
set TERM=xterm-256color
set COLORTERM=truecolor
"%~dp0codex.exe" %*
