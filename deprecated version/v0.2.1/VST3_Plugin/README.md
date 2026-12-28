# PDCFixer VST3 (No Max for Live Required — macOS & Windows)

A single, 100% open-source (MIT) VST3 plugin that acts as **End**, **Start**, or **Master** — no Max for Live required, no plugin wrappers, and works in Ableton Live Intro, Standard, and Suite (plus any other VST3 DAW).

## How One Plugin Handles All 3 Roles

All instances of `PDCFixer.vst3` communicate inside the DAW process via a lock-free shared `PdcHub` (zero networking, zero M4L):

- **Role = `End` (default):** Drop at the end of a channel. Applies sample-accurate delay (`Grid Sync` to fix Ableton's PPQ timing bug for repeating LFOs/sidechains, or `Align Tracks` to sample-align channels with unreported plugin latency) and reports its delay to Live via VST3 `getLatencySamples()` + `kLatencyChanged`.
- **Role = `Start` (optional, for automatic ping measurement):** Drop at the start of the same channel and match the **Channel** number (`1..64`). Clicking **Ping** sends a silent 1-sample calibration impulse from `Start` to `End` and measures the exact sample latency through every plugin between them (even while transport is stopped, and even for plugins that don't report latency).
- **Role = `Master` (optional, 1 on Master track):** Displays every linked channel's measured latency in samples and ms, syncs **Mode** (`Grid Sync` / `Align Tracks`) and **Grid** (`1/4`..`4 Bars`) globally, and triggers **Ping All**.

*(Note on VST3 limitations without Max for Live: standard VST3 plugins cannot read Ableton's Live Object Model, so they cannot auto-insert/remove themselves on other tracks or read latency of tracks that don't have `PDCFixer` loaded. Use `Start` + `End` for automatic measurement, or set `Manual Latency` in `End`-only mode.)*

## Build & Install

### macOS (Works with Command Line Tools Only — No Full Xcode Needed!)
```bash
chmod +x scripts/build_mac.sh
./scripts/build_mac.sh
```
Installs Universal (`arm64` + `x86_64`) `PDCFixer.vst3` to `~/Library/Audio/Plug-Ins/VST3/`.

### Windows (x64)
```powershell
powershell -ExecutionPolicy Bypass -File scripts\build_win.ps1
```
Installs `PDCFixer.vst3` to `%LOCALAPPDATA%\Programs\Common\VST3\`.

### GitHub Actions (No Local Compiler Needed)
Push to GitHub and run `.github/workflows/build.yml` to download compiled macOS & Windows `.vst3` bundles.
