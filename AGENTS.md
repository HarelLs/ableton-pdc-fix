# Repository Agent Rules (`AGENTS.md`)

Rules and platform constraints for any coding agent working in `ableton-pdc-fix`.

## 1. Repository Layout
- `VST3_Plugin/` — Apache-2.0 C++17 zero-JUCE VST3 (`PDCFixer.vst3`, vendor tag **`HL-Plugins`**) exporting **`PDCFixer Listener`** (headless track listener) and **`PDCFixer Control`** (resizable native Cocoa/GDI+ UI + lock-free `MasterSpectrumRing` + `SpectrumDiffAnalyzer` + portless `RemoteBridgeClient` + `"fixed by HL"` footer):
  - `src/pdc_entry.cpp` — VST3 factory.
  - `src/core/` — shared state & DSP (`pdc_ids.h`, `pdc_version.h`, `pdc_hub.*`, `delay_line.h`, `ping_pick.h`, `ping_correlator.h`, `long_ping.h`, `phase_align.h`, `switch_delay.h`, `sidechain_probe.h`, `tail_gate.h`).
  - `src/listener/` — `PDCFixer Listener` processor and controller (`pdc_processor.*`, `pdc_controller.*`).
  - `src/master/` — `PDCFixer Control` processor, controller, UI model, spectrum ring/FFT, and IPC client (`pdc_master_*`, `pdc_fft.h`, `pdc_remote_client.*`).
  - `src/platform/` — native resizable views (`pdc_view.h`, `pdc_view_mac.mm`, `pdc_view_win.cpp`).
  - `tests/core/` — SDK-free DSP/hub/probe tests (`pdc_core_test`).
  - `tests/vst3/` — host-level VST3 tests (`pdc_null_test`), including the simulated-host NULL/DIFF oracle (`test_null_oracle.cpp`).
- `Remote_Script/PDCFixer/` — Ableton Live 11/12 Python 3 Control Surface package using portless per-user `0700` file IPC (`~/Library/Caches/PDCFixer/ipc` or `%LOCALAPPDATA%\PDCFixer\ipc`) and `Application.browser.load_item()` + `song.move_device()`:
  - `__init__.py` (entry point), `constants.py`, `ipc.py`, `lom.py`, `params.py`, `timing.py`, `sidechain.py`, `layout.py`, `model.py`, `null_monitor.py`, `spots.py` (where in the song to ping automated tracks), `settings.py` (the user's `READ .ALS` choice), `setfile.py` (reads automation lines from the saved `.als`, read-only), `routes.py` (hidden sidechain sources, places inside racks, Track Delays and pre-fader sends from the saved `.als`, read right after a set is opened or saved; chains are found by Id, never by name), `switches.py` (hidden latency of effects that automation switches), `surface.py` (the Control Surface class: state, solve loop, listener parameters), and its mixins `server.py` (requests), `mixer_watch.py`, `auto_insert.py`, `pinging.py`, `spot_search.py`, `probe.py`.
- `VST3_Plugin/fonts/` — `JetBrainsMono-Medium.ttf` (`JetBrainsMono-OFL.txt`) auto-installed into per-user OS Fonts by build scripts.
  - `Remote_Script/tests/` — one test file per topic (`test_solver.py`, `test_automation.py`, `test_null.py`, `test_routes.py`, `test_probe.py`, `test_wiring.py`) on a shared stand-in for Live (`live_mock.py`).
- `scripts/` — One-step build/install scripts for macOS (`install_mac.sh`) and Windows (`install_win.ps1`), plus the standalone A/B export verifier (`verify_ab_export.py`).
- `ROADMAP.md` — Tracked PDC/NULL edge cases and planned fixes, starting with the list of what is still open.
- `CONTRIBUTING.md` — Branches, pull requests and bug reports, for people.
- `web/` — Web preview of the UI (`build.sh`; `pdc_web_demo.cpp` needs a stand-in for every new `RemoteBridgeClient` request, or the preview no longer links).

## 2. VST3 UI, Remote Script & Real-Time Rules
- **Vendor tag & Plugin names**: Keep factory vendor `"HL-Plugins"`, track listener `"PDCFixer Listener"`, and Master controller `"PDCFixer Control"`; preserve exact `"PDCFixer Listener"` lookup in `Remote_Script/PDCFixer/` (`lom._is_pdc_listener`, `auto_insert._find_pdc_browser_item`) and `"PDCFixer Control"` exclusion in `lom._is_pdc_master`.
- **Master Bus Mode**: Keep the Master track listener pinned to `mode = 0` (`Min Latency`) even when `MAX LATENCY` is active so Master audio and the analyzer never lag 1 bar behind the playhead.
- **Sidechain alignment & Live `NULL`/`DIFF` model**: Pads are computed only by the Remote Script's `LatencyModel` (`model.py`) and written to each listener's `Align Delay` / `Mode` / `Position`. Only Sync Points in front of tempo-synced duckers may run `mode = 1`. The rules of Live's delay compensation were measured and are listed at the top of `model.py`; `tests/test_wiring.py` holds a second, independent copy of them (`LiveTiming`): change either only for something measured in Live. Listeners inside racks are Sync Points (in front of a ducker, or at the end of a chain that a sidechain listens at) or a `Chain Start` + `Chain End` pair on its own `PdcHub` channel around post-instrument effects in an instrument or drum rack chain (marked by `kGridRackEnd` ↔ `constants._GRID_RACK_END` so it reports latency to Live without writing to the `NULL` timeline), and hold nothing back while measuring. Keep `timing.closest_bar_delay` (Python) and `computeClosestBarDelay` (C++) in sync. `Grid` carries the bars to wrap to (`wrapBarsFromGrid` ↔ `constants._GRID_FOR_BARS`) or `kGridRackEnd` on a rack-chain `End`. Keep the probe constants in sync too: `constants.PROBE_ROUND_S` / `MAX_PROBE_ROUNDS` / `MAX_PROBE_MASK` / `MAX_LISTENER_ID` (Python) ↔ `SidechainProbe::kRoundSec` / `kMaxProbeRounds` / `kMaxProbeMask` / `kMaxListenerId` (C++). The probe must keep every Chain End silent while it runs. Live hands a plug-in its parameters later by all the latency in front of it: nothing may wait for a bar (`mode = 1`) while pinging or probing (`_unwrap_sync_points`), and a ping is over when `Match Count` changes, not after a fixed time. `Phase Fix`: keep `constants.MAX_PHASE_DELAY` ↔ `PhaseFir::kMaxPre` in sync; its delay is part of `Measured Latency` and of the latency reported to Live, and never name a listener parameter with "align", "ping", "manual" or "measured" in it (`_param_map` matches those by substring). Sync Points measure the same ping (`measureAtSync`): their `Measured Latency` counts from the Chain Start and is 0 when unknown, and what they hold back goes to the Chain End as `Held Ahead` (the null residual needs it). Keep `constants.MAX_MATCH_COUNT` ↔ `kMaxMatchCount` in sync. Hidden latency above `kMaxPingUnreported` is never applied unless the user confirmed it (`Long Latency`); keep `constants.MAX_LONG_UNREPORTED` / `LONG_TOLERANCE` ↔ `kMaxLongUnreported` / `kLongTolerance` in sync (`Switch Delay` and `Held Ahead` are scaled by the former). Live `NULL` / `DIFF`: keep `constants.MAX_NULL_DELAY` (Python) ↔ `PdcHub::kMaxNullDelay` (C++) in sync; the bus is a timeline addressed by Master Control's `masterFreePos` (never `projectTimeSamples`), tracks write `nullDelay` ahead whenever `hub.nullBusWanted()` (either `NULL` or open `DIFF` panel), Master feeds both mix (`FIXED`) and residual (`NULL`) into `MasterSpectrumRing` so `ORIG = FIXED - NULL`, and anything that could leave misaligned or undrained data on the timeline must call `markNullStale()`.
- **Versioning**: The version lives in `VST3_Plugin/src/core/pdc_version.h` (`PDCFIXER_VERSION_STR`; CMake, the factory, the Info.plist and the `Listener Version` parameter read it) and in `VERSION` in `Remote_Script/PDCFixer/constants.py`. Bump both together with `CHANGELOG.md`. Listeners saved without a parameter this build has (`Listener Version`, `Phase Fix`, `Switch Delay`, `Held Ahead`, `Long Latency`; see `params._needs_upgrade`) are replaced by `AUTO ADD LISTENERS`; an upgrade must carry `Listener ID`, `Probe Key`, `Phase Fix` and `Long Latency` over to the new instance.
- **Resizable Native Views**: Preserve shared layout geometry in `VST3_Plugin/src/master/pdc_master_ui.*`, `checkSizeConstraint` minimum bounds, `IPlugViewContentScaleSupport` HiDPI handling on Windows (`src/platform/pdc_view_win.cpp`), and `NSView` resizing on macOS (`src/platform/pdc_view_mac.mm`).
- **Zero special permissions or exposed ports**: Never open listening TCP/UDP network sockets (`AF_INET`), never invoke `osascript`/System Events/Accessibility prompts or Windows `SendKeys`, and always install into user-writable directories only (`~/Library/...`, `%LOCALAPPDATA%\...`, User Library) with macOS ad-hoc `codesign` + `xattr -cr`.
- **The saved set is private**: an `.als` is opened only through `Settings.open_set` (`settings.py`), read-only, and nothing about the file is looked at while `READ .ALS` is off. Whatever is newly read from it is added to the table under Privacy in `README.md`, with what happens when it is off; every feature has to keep working without it.
- **Real-time audio safety in `VST3_Plugin/`**: Never allocate, lock, or perform I/O on the audio processing thread.

## 3. Build, Verification & Git Workflow
- **Cross-platform scripts**: Keep `scripts/install_mac.sh`, `scripts/install_win.ps1`, `VST3_Plugin/scripts/build_mac.sh`, and `VST3_Plugin/scripts/build_win.ps1` working on both macOS and Windows (quote paths with spaces, check `$LASTEXITCODE` in PowerShell, copy all `Remote_Script/PDCFixer/*.py`, keep `Gdiplus` `NOMINMAX` guard in `pdc_view_win.cpp`).
- **Verify changes before committing**: Run `ctest --test-dir VST3_Plugin/build-mac -j4 --output-on-failure` (runs `pdc_core_test`, `pdc_null_test` and every `Remote_Script/tests/test_*.py`), the Steinberg VST3 `validator`, and `./scripts/install_mac.sh`.
- **Always update docs when committing and pushing**: Update `CHANGELOG.md` and `README.md` with every release/feature/bugfix commit.
- **Safe git commits**: Stage specific paths with `--` and double quotes; never commit `.DS_Store`, `__pycache__/`, `*.pyc`, `VST3_Plugin/build-mac/`, `VST3_Plugin/build-win/`, or temporary binaries.
- **Explain the tests**: `docs/TESTING.md` describes every test method. A new kind of test, test signal or measurement in Live is added there in the same commit.
- **Nobody may hear a measurement**: every Chain End stays silent through pings and probes and until its chain has rung out (`tail_gate.h`). Before measuring by hand in the owner's Live, turn the Main volume of the test copy all the way down.

## 4. Branches
[`CONTRIBUTING.md`](CONTRIBUTING.md) has the full table. In short:
- `main` is the released version or the one about to be released. Never build new work on it.
- `develop` is the next version: pull requests and finished branches go there. The version number is bumped on `develop`.
- `deprecated-versions` holds archived snapshots of older releases (`deprecated versions/` alone, nothing else); `scripts/release.sh` updates it automatically and `main` / `develop` never contain `deprecated versions/`.
- New work starts from `develop` on its own branch: `feature/<topic>`, `fix/<topic>` or `docs/<topic>`, one topic each. Merge it with `git merge --no-ff` once every check passes (and Live was tried, if it changes what happens in Live), then delete it.
- An urgent fix of the released version starts from `main` as `hotfix/<topic>` and is merged into `main` and `develop`.
- **Push only when the owner asks.** A push to `main` or `develop` and a pull request only run the checks; `web-preview.yml` may touch the plugins page only for a published release or a manual run.

## 5. Releasing (the only way a version goes out)
Every release is done the same way, with `scripts/release.sh`:
1. On `develop`: set the new version in `VST3_Plugin/src/core/pdc_version.h`, `Remote_Script/PDCFixer/constants.py` and the `README.md` title, and add `## vX.Y.Z (YYYY-MM-DD)` at the top of `CHANGELOG.md`.
2. If installing or using the plug-in changed, update `.github/release/INSTALL-*.txt`, the release notes in `.github/workflows/release.yml` and `web/site.json`.
3. Commit, merge `develop` into `main` (`git switch main && git merge --no-ff develop`), then run `bash scripts/release.sh`. It checks the versions and runs the tests, and changes nothing on GitHub.
4. When the owner says to release: `bash scripts/release.sh --push`. It archives the previous release onto the `deprecated-versions` branch (`deprecated versions/` alone), pushes `main`, waits for CI on macOS and Windows, makes a trial build of both downloads, and only then pushes the tag and waits for GitHub to build the **draft** release (DMG, Windows zip, MD5 codes).
5. Report the draft's link and stop.

Rules:
- **Never publish the draft release, and never publish or update the plugins website.** The owner chooses the release day (publishing the draft updates the plugins page).
- Never tag by hand, and never move or delete a pushed tag: a fix after tagging is a new patch version.
- Never edit `deprecated versions/` snapshots on `deprecated-versions` by hand, and never add `deprecated versions/` back onto `main` or `develop`.
- `main` asks for a reviewed pull request from others; the owner's own push goes through directly.

