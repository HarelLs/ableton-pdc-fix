# Repository Agent Rules (`AGENT.md`)

Rules and platform constraints for any coding agent working in `ableton-pdc-fix`.

## 1. Repository Layout
- `VST3_Plugin/` — MIT C++17 zero-JUCE VST3 (`PDCFixer.vst3`, vendor tag **`HL-Plugins`**) exporting **`PDCFixer Listener`** (headless track listener, `PdcHub` + `StereoDelayLine`) and **`PDCFixer Control`** (resizable native Cocoa/GDI+ UI + lock-free `MasterSpectrumRing` + `SpectrumDiffAnalyzer` + portless `RemoteBridgeClient` + `"fixed by HL"` / `"HL-Plugins"` footer).
- `Remote_Script/PDCFixer/` — Ableton Live 11/12 Python 3 Control Surface using portless per-user `0700` file IPC (`~/Library/Caches/PDCFixer/ipc` or `%LOCALAPPDATA%\PDCFixer\ipc`) and `Application.browser.load_item()` + `song.move_device()` for permission-free LOM automation.
- `VST3_Plugin/fonts/` — `JetBrainsMono-Medium.ttf` (`JetBrainsMono-OFL.txt`) auto-installed into per-user OS Fonts by build scripts.
- `scripts/` — One-step build and deploy scripts for macOS (`install_mac.sh`) and Windows (`install_win.ps1`), plus the standalone A/B export verifier (`verify_ab_export.py`).

## 2. VST3 UI, Remote Script & Real-Time Rules
- **Vendor tag & Plugin names**: Keep factory vendor `"HL-Plugins"`, track listener `"PDCFixer Listener"`, and Master controller `"PDCFixer Control"`; preserve exact `"PDCFixer Listener"` lookup in `Remote_Script/PDCFixer/__init__.py` (`_is_pdc_listener`, `_find_pdc_browser_item`) and `"PDCFixer Control"` exclusion in `_is_pdc_master`.
- **Master Bus Mode**: Keep the Master track listener pinned to `mode = 0` (`Playhead Sync`) even when `SNAP TO BAR` is active so Master audio and the analyzer never lag 1 bar behind the playhead.
- **Sidechain alignment model**: Pads are computed only by the Remote Script's `LatencyModel` and written to each listener's `Align Delay` / `Mode` / `Position`. Only Sync Points in front of tempo-synced duckers may run `mode = 1`. Keep `closest_bar_delay` (Python) and `computeClosestBarDelay` (C++) in sync. Keep the probe constants in sync too: `PROBE_ROUND_S` / `MAX_PROBE_ROUNDS` / `MAX_PROBE_MASK` / `MAX_LISTENER_ID` (Python) ↔ `SidechainProbe::kRoundSec` / `kMaxProbeRounds` / `kMaxProbeMask` / `kMaxListenerId` (C++). The probe must keep every Chain End silent while it runs (the Master's End is what keeps the bursts off the speakers). Live `NULL`: keep `MAX_NULL_DELAY` (Python) ↔ `PdcHub::kMaxNullDelay` (C++) in sync; the bus is a timeline addressed by Master Control's `masterFreePos` (never by `projectTimeSamples`), tracks write `nullDelay` ahead, and anything that could leave misaligned data on it must call `markNullStale()`.
- **Versioning**: The version lives in `VST3_Plugin/src/pdc_version.h` (`PDCFIXER_VERSION_STR`; CMake, the factory, the Info.plist and the `Listener Version` parameter read it) and in `VERSION` in `Remote_Script/PDCFixer/__init__.py`. Bump both together with `CHANGELOG.md`. Listeners saved without `Listener Version` are replaced by `AUTO ADD LISTENERS`; an upgrade must carry `Listener ID` and `Probe Key` over to the new instance.
- **Resizable Native Views**: Preserve shared layout geometry in `VST3_Plugin/src/pdc_master_ui.*`, `checkSizeConstraint` minimum bounds (`500×172` / `680×172`), `IPlugViewContentScaleSupport` HiDPI handling on Windows (`pdc_view_win.cpp`), and `NSView` resizing on macOS (`pdc_view_mac.mm`).
- **Zero special permissions or exposed ports**: Never open listening TCP/UDP network sockets (`AF_INET`), never invoke `osascript`/System Events/Accessibility prompts or Windows `SendKeys`, and always install into user-writable directories only (`~/Library/...`, `%LOCALAPPDATA%\...`, User Library) with macOS ad-hoc `codesign` + `xattr -cr`.
- **Real-time audio safety in `VST3_Plugin/`**: Never allocate, lock, or perform I/O on the audio processing thread.

## 3. Build, Verification & Git Workflow
- **Cross-platform scripts**: Keep `scripts/install_mac.sh`, `scripts/install_win.ps1`, `VST3_Plugin/scripts/build_mac.sh`, and `VST3_Plugin/scripts/build_win.ps1` working on both macOS and Windows (quote paths with spaces, check `$LASTEXITCODE` in PowerShell, keep `Gdiplus` `NOMINMAX` guard in `pdc_view_win.cpp`).
- **Verify changes before committing**: Run `pdc_null_test`, `test_pdc_fixer.cpp`, `Remote_Script/tests/test_remote_script.py`, and `./scripts/install_mac.sh`.
- **Always update docs when committing and pushing**: Update `CHANGELOG.md` and `README.md` with every release/feature/bugfix commit.
- **Safe git commits**: Stage specific paths with `--` and double quotes; never commit `.DS_Store`, `__pycache__/`, `*.pyc`, `VST3_Plugin/build-mac/`, `VST3_Plugin/build-win/`, or temporary binaries (`test_pdc_fixer`).
