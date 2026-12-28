# Changelog

## v0.2.2 (2026-12-27)
- **`HL-Plugins` Rebrand & Renames**: Replaced `OpenSourceAudio` vendor tags with **`HL-Plugins`**, renamed the track listener VST3 to **`PDCListen`** and the Master controller VST3 to **`PDCFixer Control`**, added `"fixed by HL"` + `"HL-Plugins"` footer text along the bottom of the plugin window, and updated repository URLs to `HarelLs/ableton-pdc-fix`.
- **Legacy Cleanup & Archive (`old ver/deprecated/`)**: Archived working historical snapshots (`v0.1.4`, `v0.1.7`, `v0.1.9`, `v0.1.13`, `v0.2.1`) with per-version usage READMEs under `old ver/deprecated/`, removed obsolete root M4L/duplicate CI files, relocated `JetBrainsMono-Medium.ttf` to `VST3_Plugin/fonts/`, and stripped legacy aliases from `Remote_Script/PDCFixer/__init__.py`.

## v0.2.1 (2026-12-27)
- **Snap to Bar Analyzer Timing Fix**: Forced the Master bus `PDCFixer` listener to remain in `Playhead Sync` (`mode = 0`, 0 extra audio delay) when `SNAP TO BAR` is active so Master output and the analyzer never lag 1 bar behind Live's playhead/beat; also updated the FFT analyzer (`pdc_fft.h` & `pdc_diff_ui.js`) to use a latest-2048-sample Hann window zero-padded to 4096 points, cutting transient visual lag in half (~21 ms) while keeping the 11.7 Hz frequency grid.
- **Freely Resizable `PDCFixer Master` VST3 Window**: Replaced fixed `checkSizeConstraint` lock with minimum-size constraints (`500×172` collapsed / `680×172` expanded) across both macOS (`NSView`/`CoreGraphics`) and Windows (`HWND`/`GDI+` + `IPlugViewContentScaleSupport`), dynamically scaling the scrollable `Track | Type | Latency` table rows, status panel, and live spectrum analyzer width & height.

## v0.2.0 (2026-12-27)
- **M4L-Agnostic `PDCFixer Master` VST3 Plugin**: Added a second VST3 component (`PDCFixer Master`, alongside headless `PDCFixer` track listeners in the single `PDCFixer.vst3` binary) with a native zero-JUCE C++17 GUI (`CoreGraphics/Cocoa` on macOS, double-buffered `GDI+` with `IPlugViewContentScaleSupport` HiDPI on Windows). Provides complete UI parity: boxed `LOCK TO PLAYHEAD` / `SNAP TO BAR`, `AUTO ADD LISTENERS`, `ADD PRE-FX LISTENERS`, `PING ALL LISTENERS`, `SCAN`, crimson-hover `REMOVE ALL LISTENERS` / `STOP`, `BYPASS`, scrollable clickable `Track | Type | Latency` table, and expandable (`528 px` ↔ `736 px`) 4096-pt variable-resolution `ORIG / FIXED / DIFF` spectrum analyzer (`0` latency, bit-exact `0.0f` passthrough via lock-free `MasterSpectrumRing`).
- **Zero-Port, Zero-Permission Auto-Add (`Remote_Script/PDCFixer`)**: Replaced fragile UI `Cmd+C` / `Cmd+V` keystrokes (`osascript` Accessibility / Windows `SendKeys`) and avoided opening any TCP/UDP sockets by communicating over per-user `0700` atomic file IPC (`~/Library/Caches/PDCFixer/ipc` on macOS, `%LOCALAPPDATA%\PDCFixer\ipc` on Windows) into Live's Python `Application.browser.load_item()` + `song.move_device()`. Requires **no** admin/sudo, **no** firewall/network ports, **no** macOS Accessibility permissions, **no** Track 1 seed listener, and **no** Max for Live.
- **macOS Ad-Hoc Signing & Clean Install**: Added `codesign --force --deep --sign -` + `xattr -cr` in `build_mac.sh` and per-user-only installs across macOS and Windows.
- **Rust Evaluation**: Evaluated `nih-plug` + `egui` vs C++17 `steinbergmedia/vst3sdk`; retained C++17 to preserve 100% `v0.1.x` `.als` project compatibility (`kProcessorUID`, `ParamID 100..108`, `'PDCF'` v3 state), lock-free `PdcHub`, small zero-dependency binaries, and native GDI+/CoreGraphics rendering.
- **CI**: Updated `scripts/install_mac.sh`, `scripts/install_win.ps1`, and `.github/workflows/build.yml` to install `Remote_Script/PDCFixer` and run `pdc_null_test` + `Remote_Script/tests/test_remote_script.py` on macOS, Windows, and Linux.

## v0.1.13 (2026-12-27)
- **Spectrum Analyzer Fix (`pdc_diff_ui.js`)**: Fixed a cascading hall-of-mirrors rendering bug in Max `jsui` caused by calling unsupported `mgraphics.clip()` inside `drawCurve()` between `save()` and `restore()`, which threw before `restore()` and compounded Max's transform matrix on every frame. Removed `save()`/`clip()`/`restore()`, switched all calls directly to `mgraphics.*` with `identity_matrix()` + `new_path()`, and clamped curve coordinates cleanly inside the plot frame bounds (`[plotY + 0.5, plotY + plotH - 0.5]`).
- **True Null Residual Scaling**: Updated the `DIFF` FFT trace (`magDiff`) to compute `FIXED - ORIG` directly (unscaled) so spectral phase/comb differences stand out clearly at unity scale against `ORIG` and `FIXED`.

## v0.1.12 (2026-12-27)
- **Pro-Q-Style 3-Trace Spectrum Diff Analyzer (`pdc_diff_ui.js`)**: Replaced `spectroscope~` with a custom `jsui` (`mgraphics`) 4096-pt Hann-windowed FFT analyzer over a `---diffbuf` ring buffer (`buffer~`, `count~`, `poke~`, `qmetro 33`, `snapshot~`). Uses interpolated low-end bins for high bass resolution, 1/12-octave RMS smoothing in the highs, `+4.5 dB/oct` tilt around 1 kHz, a left `0` to `-80 dBFS` scale, and a bottom `0Hz`–`20k` log-frequency scale.
- **3 Trace Checkmarks**: Added `✓ ORIG` (White), `✓ FIXED` (Blue), and `✓ DIFF` (Orange) boxed toggle checkmarks directly beneath the analyzer.
- **Install Scripts**: Updated `scripts/install_mac.sh` and `scripts/install_win.ps1` to deploy `pdc_diff_ui.js` alongside `.amxd`.
- **Branch Protection**: Added `.github/CODEOWNERS` (`* @HarelLs`) and enabled `main` branch protection requiring owner PR approval, stale review dismissal, conversation resolution, and blocking force-pushes/deletions.

## v0.1.11 (2026-12-27)
- **Null Audio & Phase-Shift Test Suite (`pdc_null_test`)**: Added `VST3_Plugin/tests/test_null_audio.cpp` (wired in `VST3_Plugin/CMakeLists.txt`) verifying bit-exact `0.0f` null passthrough (`out == in`) and `0.0 rad` phase shift across 20 Hz–19 kHz in `Role::End` Mode 0 (`LOCK TO PLAYHEAD`), `Role::Start`, `Role::Master` (Bypass + transitions), and host-PDC-compensated `Role::End` Mode 1 (`SNAP TO BAR`). Updated `README.md`.

## v0.1.10 (2026-12-27)
- **Spectrum Diff Analyzer (`SHOW DIFF >`)**: Replaced the slow 250 ms time-domain `scope~` overlay with a 60 fps (`interval: 16`) log-frequency `spectroscope~` overlay (`obj-spec-diff` in Signal Orange over `obj-spec-fixed` in Bone White) computing `(FIXED - delay~(FIXED, scanMaxLat)) * 0.5` to highlight the spectral/transient difference between Ableton's uncompensated timing and `PDCFixer` (dropping to zero when `BYPASS` is ON). Renamed toggle to `SHOW DIFF >` / `< HIDE DIFF`.

## v0.1.9 (2026-12-27)
- **Bugfix (`AUTO ADD LISTENERS`)**: Fixed `finishScan()` in `pdc_hybrid_master.js` calling nonexistent `findPdcDevicesOnTrack()`, which threw inside `try/catch` and kept `AUTO ADD LISTENERS` permanently disabled (`active 0`). Replaced with `countPdcOnTrack(tIds[0]) > 0` and enabled the button whenever Track 1 or any scanned track has a listener.
- **Sharp Boxed Buttons**: Converted all 5 momentary `live.text` buttons (`AUTO ADD LISTENERS`, `PING ALL LISTENERS`, `SCAN`, `REMOVE ALL LISTENERS`, `STOP`) from `mode: 0` (which hardcodes pill corners in `live.guilib`) to `mode: 1` with `rounded: 0.0`, `outputmode: 0`, `parameter_invisible: 2`, and `sel 1 -> delay 90 -> set 0` flash reset so every button renders as a sharp 90° bordered box.
- **Cross-Platform Install Scripts**: Added `scripts/install_mac.sh` and `scripts/install_win.ps1` to build `PDCFixer.vst3`, repackage `PDC_Master_Companion.amxd`, delete stale `.amxd` copies in Ableton's User Library, and deploy the fresh `MaxForLive_Master/` bundle; hardened `VST3_Plugin/scripts/build_win.ps1` with `$LASTEXITCODE` checks and bundle lookup fallback.
- **Docs**: Updated `README.md` and added `AGENT.md` repository rules.

## v0.1.8 (2026-12-27)
- **Wave View Fix**: Reordered `obj-scope-fixed` (transparent overlay) in front of `obj-scope-orig` (opaque dark obsidian) so the white `FIXED` waveform is no longer occluded, switched both `scope~` objects from independent `trigger 1` to synced `trigger 0` (`calccount 64`, `bufsize 188`), added a boxed `panel` border (`obj-wave-box`), split `obj-bg` / `obj-bg-wave` for complete 4-sided borders at both `528 px` and `736 px`, and synced `live.thisdevice` width on load via `outputvalue`.
- **Uniform Boxed Buttons & Hover Fix**: Applied consistent card fills (`#1A1C20`) and midnight navy borders (`#2A579D`) across `ADD PRE-FX LISTENERS`, `REMOVE ALL LISTENERS`, `STOP`, `SHOW WAVE >`, and `BYPASS`, matched `obj-msg-red-off` / `obj-msg-stop-off` reset colors, and fixed `[hover @mode 1]` exit routing (outlet `2` instead of dumpout outlet `1`) so red hover highlights clear on mouse leave.

## v0.1.7 (2026-12-26)
- Centered `PDCFIX` title and `DELAY MODES` label over the button column.
- Split `DELAY MODES` into two boxed radio buttons (`LOCK TO PLAYHEAD` | `SNAP TO BAR`) with the exact same `6 px` center gap as every row below.
- Finalized 2×3 equal-sized button order: `AUTO ADD LISTENERS` | `ADD PRE-FX LISTENERS`, `PING ALL LISTENERS` | `SCAN`, `REMOVE ALL LISTENERS` | `STOP`.
- Added independent crimson red hover glow to both `REMOVE ALL LISTENERS` and `STOP` via native `[hover]`.
- Made `BYPASS` glow Signal Orange (`#D9731F`) when active.
- Updated first-launch status text to `"To start PDCFIX, place a listener on the first channel."`.
- **Bugfix**: Fixed `auto_insert()` skipping Track 1 (or any 1-listener channel) when `ADD PRE-FX LISTENERS` is enabled — now automatically pastes the missing pre-FX `Start` listener onto Track 1 as well.

## v0.1.6
- Redesigned `PDC_Master_Companion.amxd` to an AP Mastering-inspired 3-color boxed UI (Matte Obsidian, Bone White, Dark Midnight Navy Blue).
- Added expandable live `ORIG vs FIXED` waveform side window (`SHOW WAVE >` / `< HIDE WAVE`, `528 px` ↔ `736 px`).
- Updated table to full words (`PING`, `LOM`, `NONE`, `Latency`) with click-to-toggle `smp` ↔ `ms` on the `Latency` column.
- Added `AUTO ADD LISTENERS` gating (grayed out until Track 1 has ≥1 listener) and concise 1–2 line Info View annotations.

## v0.1.5
- Switched all UI controls to `JetBrains Mono Medium` (SIL OFL 1.1) with automatic per-user OS font installation in `pdc_runner.js` (`@autostart 1`), `build_mac.sh`, and `build_win.ps1`.

## v0.1.4
- Fixed A/B bypass wiping `measuredLatency` on `Role::Start` unregister.
- Added state v3 persistence for `measuredLatency`, zeroed `Start` buffer during ping impulse (`0.15f` threshold), and `ping_all()` bypass/scan guards.

## v0.1.3
- Disabled floating VST3 badge window (`createView()` returns `nullptr`) and removed scope pickers so all tracks, Groups, Returns, and Master are always covered.

## v0.1.2
- Made `Lock to Playhead` (0 extra delay, playhead-locked) the default mode, added automatic closest-bar `Snap to Bar` (`computeClosestBarDelay`), and removed transport-start mute pre-roll (`settleSamplesRemaining_ = 0`).

## v0.1.1
- Eliminated project sluggishness with lazy-allocated `262,144`-sample power-of-2 `StereoDelayLine`, O(1) `reset()`, fast block `memcpy` on 0-delay tracks, and skipped redundant LOM writes on `Scan`.

## v0.1.0
- Initial MIT C++17 single-plugin VST3 (`PDCFixer.vst3`) with lock-free `PdcHub` (128 channels) and Max for Live Master Companion (`PDC_Master_Companion.amxd`).
