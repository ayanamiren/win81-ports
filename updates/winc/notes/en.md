## 0.2.991-win81.1 · 2026-12-14

First release of the Winc v0.2.991 Windows 8.1 x64 portable build from this repository.

- Starts on Windows 8.1: `GetDpiForWindow` is looked up at runtime, falling back to `GetDpiForMonitor`.
- Built-in terminal falls back to the bundled winpty 0.4.3 when ConPTY is missing.
- Updates: checks this repository's signed `updates/winc/appcast-windows.xml`; when a newer version exists it notifies you and opens the GitHub Releases page for a manual download. Files are never replaced automatically.
- Uses the system WinHTTP when `curl` is missing (Windows 8.1).
- Program icon and version info.
