# Changelog

## v0.3.0 (2026-12-27)
- **Collapsible UI panels (`pdc_master_ui.*`, `pdc_master_controller.cpp`)**:
  - Added collapsible **`LOG`**, **`CHANNELS`**, and **`DIFF`** panels with geometric triangle toggles (`▶ TITLE` when collapsed, `TITLE ◀` when open) that dynamically resize the plugin window (`288×148` controls-only strip up to `736×172` full view) while keeping `BYPASS` and all toggles accessible in every state.
  - Collapsed `LOG` bar keeps a compact at-a-glance `On / Miss / Max` readout on the right.
- **Interactive Channels Scrollbar & Smooth Mouse/Trackpad Scroll (`pdc_master_ui.*`, `pdc_view_mac.mm`, `pdc_view_win.cpp`)**:
  - Upgraded the `Track | Type | Latency` sidebar scrollbar (`12 px` wide with hover/drag highlights) to support click-to-jump and click-and-drag thumb scrubbing across macOS (`mouseDragged:`/`mouseUp:`) and Windows (`WM_LBUTTONUP`/`SetCapture`/`ReleaseCapture`).
  - Added smooth fractional accumulation in `onMouseWheel` so macOS trackpads (`hasPreciseScrollingDeltas`) and Windows precision touchpads scroll smoothly while discrete mouse wheels step cleanly per notch.
- **Version bump to `0.3.0`** across VST3 factory (`pdc_entry.cpp`), `CMakeLists.txt`, Remote Script bridge, and docs, plus automated UI unit test (#16 in `test_null_audio.cpp`).

## v0.2.4 (2026-12-27)
- **Sidechain probe: finds keys picked in Live's plug-in sidechain panel** (any VST/AU, e.g. Pro-C 3, kHs Compactor, Trackspacer). Live's API hides those keys and Live doesn't line them up (checked in v0.2.3), so PING ALL now finds them by listening:
  - **Listener (`sidechain_probe.h`, `pdc_processor.*`, `pdc_controller.cpp`, `pdc_ids.h`)**: new `Probe Rounds` / `Probe Code` / `Probe Result` / `Listener ID` / `Probe Key` parameters (state v5; v1–v4 sets load unchanged). During a probe a Chain Start replaces its input with −18 dBFS noise. A Chain End sends an 80 ms broadband burst (+6 dBFS RMS, so it crosses even a 0 dB threshold and gets through sidechain EQ/HPF) in its coded rounds, is silent otherwise (so the Master's End keeps the speakers quiet), and reports in which rounds its input level dipped by ≥ 3 dB (ducker) or rose by ≥ 10 dB (gate; a ducker's release recovery stays below that). Both thresholds widen on chains whose level wobbles. Rounds are 0.7 s, every listener runs them on its own sample clock, and the measuring windows tolerate start jitter of a few blocks. Real-time safe: no allocation, locks or I/O.
  - **Parallel test (`Remote_Script/PDCFixer/__init__.py`)**: every key track gets a different constant-weight code, so all keys are tested in the same rounds (12 tracks: 1 silent warm-up + 6 coded + 1 control round, ~5.6 s, instead of 12+). The warm-up round lets chains settle on the test noise and reverbs fill up before anything is measured. Results are collected on a wall-clock deadline (Live's ticks drift), and the raw codes/results are written to Live's Log.txt. Unclear chains (two keys, a missed or extra reaction) are re-tested one candidate per round; chains that also react in the silent control round (LFOs) are skipped with a warning. A dip from a key the track already uses (Live's Compressor, Audio To) isn't blamed on another plug-in. Tracks routed to Ext. Out never burst (they'd be heard), and the probe is skipped while a track is soloed in Cue mode (the bursts could reach the headphones).
  - The found key is aligned like an Audio To key, a missing Sync Point is added automatically, and the Sync Point saves the key track's Listener ID, so the result survives reloading the set. Duplicated tracks get fresh Listener IDs, and IDs Live resets on a fresh listener are re-asserted.
- **Third-party A/B verification (`scripts/verify_ab_export.py`, `README.md`)**: Added a standalone Python A/B stem verification CLI (`--self-test` ground-truth check + GCC-PHAT sample lag, aligned null test, 31-band ISO 1/3-octave spectrum `20 Hz–20 kHz`, and `0.5 ms` Hilbert-envelope sidechain dip timing), along with full 5-layer test methodology and real-world Ableton Live 12.4.17 35-track A/B benchmark results in `README.md`.
- **Tests**: probe engine simulation (two keys bursting in the same rounds, a keyed ducker reports exactly its key's code), decision rule, processor-level probe audio and v5 state round trip (`test_pdc_fixer.cpp`, `test_null_audio.cpp`). Remote Script: codes and decoding, finding a panel key and restoring it after a reload, re-testing an unclear chain, skipping an unstable chain, not blaming a dip from a known key on another plug-in, no bursts from Ext. Out tracks, skipping during a Cue-mode solo, upgrading pre-v0.2.4 listeners via AUTO ADD, and no probe without hidden keys.

## v0.2.3 (2026-12-27)
- **Track Listener Rename**: Renamed `PDCListen` to **`PDCFixer Listener`** (under vendor tag **`HL-Plugins`**, paired with **`PDCFixer Control`**) across the VST3 factory, Remote Script browser lookup, docs, and install scripts.
- **Sidechain & Ducker Alignment, rebuilt**. The previous attempt moved the End listener before the ducker, which changed nothing: in LOCK the End listener applies no delay, and SNAP only bar-shifted the track. Groups and returns were also forced out of SNAP. Replaced with an exact, general solution:
  - **Latency-graph solver (`Remote_Script/PDCFixer/__init__.py`)**: Models groups (max child output), returns (senders via sends), master, monitored inputs and rack chains. It reads each ducker's key from `input_routing_type` / `input_routing_channel` (`Pre FX` / `Post FX` / `Post Mixer` / rack-chain taps), `MaxDevice.audio_inputs`, and the source track's `Audio To → device` routing, then solves integer pads by fixed-point iteration. A **Sync Point** pads the main input when the key is later; the key track's **Chain End** pads `Post FX` / `Post Mixer` keys when the main signal is later. Unfixable `Pre FX` / rack-chain taps, feedback keys, hidden VST3 sidechains and missing listeners are reported in the status bar.
  - **Sync Point listeners**: `AUTO ADD LISTENERS` places one immediately before every external-sidechain or tempo-synced device. Layout is `[Instrument][Start] … [Sync][Ducker] … [End]`, and legacy v0.2.x layouts are migrated automatically.
  - **SNAP TO BAR, done right**: Only Sync Points before tempo-synced duckers (LFOTool, ShaperBox, Kickstart, VolumeShaper, synced Auto Pan/Filter) wrap their upstream latency to a whole bar, live with host tempo. The plug-in formula is mirrored in Python (`closest_bar_delay`) so downstream pads stay exact. Ends no longer wrap, and Master stays in Playhead Sync.
  - **Self-driven re-solve**: The Remote Script re-solves every 2 s with the last mode/bypass from `PDCFixer Control`, so pads follow edits while the Control window is closed. It stops after `REMOVE ALL LISTENERS`.
  - **VST3 (`pdc_processor.*`, `delay_line.h`, `pdc_hub.*`, `pdc_controller.cpp`, `pdc_ids.h`)**: New persisted `Position` parameter (`Chain End` / `Chain Start` / `Sync Point`, state v4). `Align Delay` is now an applied exact delay and is reported as latency. Sync Points pass audio through untouched while pings are in flight and never register as End. Delay buffers are allocated lazily by a background `DelayBufferService`, so the audio thread never allocates (0 delay is reported until the buffer is ready). Pre-v4 states drop the stale `Align Delay`. Removed the cross-track master-mode override, so each listener uses the mode the Remote Script sets.
  - **Parameter precision**: Normalized parameter writes now use a `1e-7` tolerance. The old `1e-5` silently dropped 1–2-sample changes.
  - **Stale-Ping Protection & Ping Reliability (`pdc_hub.*`, `pdc_processor.cpp`, `__init__.py`)**: `manualAtPing` / `preAtPing` snapshots, `0.05f` impulse threshold, and `PING ALL` waits scaled to chain latency.
- **Found by testing in Live 12.4.17** (Factory Pack set "Vibrations – Rain Or Shine", 5 sidechained Compressors keyed from a Drum Rack chain):
  - **Listener latency never reached Live (`pdc_processor.*`, `pdc_controller.*`, `pdc_hub.*`)**. `process()` allocated an `IMessage` and the controller called `restartComponent(kLatencyChanged)` from the audio thread. That breaks the real-time rule, and Live ignored it: Sync Points showed `Align Delay 131` but a device latency of 0. Now the audio thread only sets a lock-free `LatencyMailbox` flag. The processor hands the mailbox to its controller over `IConnectionPoint` (non-RT `connect`), and a 20 ms UI-thread `Steinberg::Timer` in the controller calls `restartComponent` on the correct thread.
  - **Live resets a freshly loaded listener**. The next load on the same track reset the previous listener's parameters to defaults, so 4 of 11 tracks lost their Start and it was re-tagged as a spare Sync Point. The Remote Script now keeps each listener's identity for the session, classifies from that, and re-writes any parameter Live resets on the next solve.
  - **`Measured Latency` was invisible to the Remote Script**. Live hides read-only plug-in parameters from the LOM, so ping results (unreported latency) were never used in the alignment. The parameter is no longer read-only, and the processor still ignores host writes to it.
  - **PING ALL measured echoes as latency**. An impulse can't tell latency from a 100%-wet delay or reverb: the Delay return "measured" 11025 smp and the Reverb return 1034 smp. Once latency reporting worked, that would have pushed the whole set ~250 ms late. Return tracks and chains with time-based effects (Live's Delay/Echo/Reverb/Hybrid Reverb/Grain & Filter Delay/Beat Repeat/Spectral Time/Looper/Align Delay, and plug-ins named like delays/reverbs) are no longer pinged (only devices between the Start and End count, so an instrument rack with reverb pads before the Start doesn't block it). They keep Live's own latency, shown as `LOM`, and their Start is set to passthrough so stale pings saved in a set are ignored. As a safety net, the plug-in and the Remote Script ignore any ping claiming more than 2048 smp of unreported latency (`kMaxPingUnreported`), and the status bar reports it.
  - **Checked: Live doesn't line up sidechain keys** (with the Drums 131 smp late, keyed from Drums Post FX). A ping between the Start and End listeners showed no main-signal delay for Live's Compressor or for FabFilter Pro-C 3 keyed in Live's plug-in sidechain panel, after a reload and after re-picking the source live. So the Sync Points are needed, and panel-picked plug-in keys (hidden from the API) keep the "use Audio To" warning. The Audio To route works for third-party plug-ins: kHs Compactor got a Sync Point of +131, and Live reports 131.
  - Return tracks auto-named by Live after their devices no longer show "PDCFixer Listener" in the table.
  - New read-only `describe` bridge command (device chains with raw listener parameters) for diagnostics, plus log lines when an insert can't find its new listener.
- **Bug fixes (PDCFixer Control / bridge)**:
  - The host sample rate is now sent with every bridge request and always tracked by the UI. Before, the ms display and bar math assumed 48 kHz unless SHOW DIFF was open.
  - UI edits now update the controller model. Before, the next host parameter change reverted toggles and the `smp`/`ms` unit.
  - Added `terminate()`, which drops the UI callback that captured the controller.
  - View attach/detach is reference counted and the resize callback is owned per view, so closing a stale editor no longer stops the bridge or the resize handling of a newer one.
  - Windows: the window class is registered with the plug-in DLL's `HINSTANCE` (not the host EXE's) and unregistered on close. GDI+ is started/stopped by the views instead of from `DllMain`.
  - JSON parser: UTF-16 surrogate pairs (emoji track names), `\b` / `\f`, rejects a bare `-`, tolerates floats/exponents, and skips mistyped values instead of desyncing.
  - IPC temp files are unique per write (several Control instances in one host), temp files are cleaned up on failure, and Windows `MoveFileExW` retries on sharing violations.
  - Spectrum: no re-analysis of an empty ring, re-analysis on resize while paused, write headroom for long visual delays, and zero-delta mouse-wheel events are ignored.
  - Scripts/CI: `build_mac.sh` fails cleanly if the bundle is missing (and no longer risks SIGPIPE under `pipefail`). `build_win.ps1` uses `-LiteralPath` and creates the per-user Fonts registry key if needed. The CI Windows step checks `$LASTEXITCODE`, and artifacts use `if-no-files-found: error`.
- **Tests**: New lazy-allocation, Sync Point, Align Delay, v3→v4 state-migration, Sync bar-wrap and UI-thread latency-notification tests (`test_pdc_fixer.cpp`, `test_null_audio.cpp`; the null test now links the controller and the SDK `HostApplication`). Also a `LiveQuirkTests` regression that reproduces the Live 12 reset. The Remote Script suite was rewritten for the solver: Post FX / Post Mixer padding, Pre FX warning, one key with many consumers, group bus + rack prefix, SNAP on synced duckers, Audio To routing, hidden sidechains, legacy migration, bypass/ping, feedback, Master in Playhead Sync, and background re-solve.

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
