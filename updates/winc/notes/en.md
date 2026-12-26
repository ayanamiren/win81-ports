## 0.3.1030-win81.2 · 2026-12-26

Security fix release; upstream version is still v0.3.1030. Fixes upstream issue #2767: Markdown preview downloaded remote images to the predictable temp path `winc-markdown-images/<hash>.png`, writing the in-progress `.part<pid>` file via `curl -o`, which follows a pre-planted symlink and can overwrite files (CVSS 6.0; exploitation needs another local user able to plant links in a shared temp directory, so risk is low with Windows' per-user `%TEMP%`).

- Fix: the temp file is now created with a random name via `create_new` (never following symlinks), the download is streamed through a pipe into the already-open handle instead of letting curl write to a predictable path, and a symlinked cache directory is refused.
- The Windows 7 / Server 2008 R2 compatibility package is rebuilt the same way; it still updates manually — do not accept the in-app update prompt.
- Everything else is identical to 0.3.1030-win81.1.

## 0.3.1030-win81.1 · 2026-12-24

Synced to official Winc v0.3.1030 (stable, 2026-12-21), skipping 0.3.539, 0.3.601, 0.3.798 and 0.3.978. Brings the upstream features from those releases, including the plugin system, per-project language server selection via `.winc/config.json`, the Problems panel and automatic debug configuration generation.

- All Windows 8.1 compatibility changes kept: `GetDpiForWindow` is looked up at runtime, falling back to `GetDpiForMonitor`; the built-in terminal falls back to the bundled winpty 0.4.3 when ConPTY is missing; networking uses the system WinHTTP when `curl` is missing; program icon and version info.
- Updates still only check this repository's signed `updates/winc/appcast-windows.xml`; when a newer version exists it notifies you and opens the GitHub Releases page for a manual download. Files are never replaced automatically, and the official Windows 10 build is never installed.
- The remote host server process (winc-server) is still not provided by this repository.

## 0.2.991-win81.1 · 2026-12-14

First release of the Winc v0.2.991 Windows 8.1 x64 portable build from this repository.

- Starts on Windows 8.1: `GetDpiForWindow` is looked up at runtime, falling back to `GetDpiForMonitor`.
- Built-in terminal falls back to the bundled winpty 0.4.3 when ConPTY is missing.
- Updates: checks this repository's signed `updates/winc/appcast-windows.xml`; when a newer version exists it notifies you and opens the GitHub Releases page for a manual download. Files are never replaced automatically.
- Uses the system WinHTTP when `curl` is missing (Windows 8.1).
- Program icon and version info.
