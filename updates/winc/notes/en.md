## 0.4.0-win81.2 · 2026-12-28

Windows 7 / Server 2008 R2 package: official code plugins can now run (synch shim for `WaitOnAddress`/`WakeByAddress*` plus `GetSystemTimePreciseAsFileTime`/`ProcessPrng` in the shim; on pre-Windows 8 only, plugin processes get the shim directory on PATH and those imports repointed, reapplied after plugin updates). The pdfium plugin is still expected to fail (its `pdfium.dll` declares subsystem 10.0), and language-server external programs remain uncovered on 2008 R2. The Windows 8.1 build is functionally unchanged from win81.1.

## 0.4.0-win81.1 · 2026-12-28

Synced to upstream Winc v0.4.0.

- Language servers and debug adapters are now official per-language plugins, auto-installed from the marketplace if you used them before; plugin downloads are HTTPS-only with SHA-256 verification, via system WinHTTP on 8.1. Plugin binaries are built upstream for Windows 10 and an individual one may not run on 8.1; then only that language loses its LSP.
- Code plugin system and marketplace installs.
- User experience improvement programme: no reporting endpoint is compiled into this build, so nothing is reported; there is also a settings switch.
- The Markdown remote-image temp-file symlink issue (upstream #2767) is fixed upstream; the symlinked-cache-directory refusal is kept.
- Updates still check only this repository's signed appcast and open the Releases page for a manual download.
