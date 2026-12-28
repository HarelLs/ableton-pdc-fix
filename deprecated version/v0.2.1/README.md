# PDCFIX (`v0.2.1`)

Precision Plugin Delay Compensation (PDC) fixer for **Ableton Live** (Intro, Standard & Suite on **macOS & Windows**) — combining a dual-plugin zero-JUCE C++17 VST3 bundle (`PDCFixer` headless track listeners + resizable `PDCFixer Master` full GUI companion) with an in-process **Ableton Python MIDI Remote Script** (`Remote_Script/PDCFixer`) for Max-for-Live-free control and clipboard-free auto-insertion. *(Legacy `MaxForLive_Master/PDC_Master_Companion.amxd` is also kept updated.)*

## Architecture (`v0.2.1`)
1. **`PDCFixer.vst3`** (Universal macOS `arm64 + x86_64` & Windows `x64`):
   - **`PDCFixer`**: Lightweight headless track listener (`createView() -> nullptr`) that sits at Start / End of track chains, pings true black-box latency, reports hidden latency to Ableton's PDC engine, and passes audio bit-exact (`0.0f` null, `0.0 rad` phase shift).
   - **`PDCFixer Master`**: Drop onto your **Master** track for the freely resizable Matte Obsidian / Midnight Navy UI (`LOCK TO PLAYHEAD` / `SNAP TO BAR`, `AUTO ADD LISTENERS`, `ADD PRE-FX LISTENERS`, `PING ALL LISTENERS`, `SCAN`, `REMOVE ALL LISTENERS`, `STOP`, `BYPASS`, scrollable `Track | Type | Latency` table, and expandable `SHOW DIFF >` 4096-pt variable-resolution `ORIG / FIXED / DIFF` spectrum analyzer). Zero audio latency, bit-exact passthrough.
2. **`Remote_Script/PDCFixer`** (Python 3 Control Surface):
   - Uses `Application.browser.load_item()` + `song.move_device()` directly inside Live over portless per-user local IPC — **no exposed TCP/UDP ports, no firewall prompts, no admin/sudo, no macOS Accessibility prompts, no Track 1 seed listener, and no `Cmd+C`/`Cmd+V` clipboard pasting**.

### One-Time Setup in Ableton Live
1. Run the installer for your OS below.
2. Open Ableton Live **Settings → Link, Tempo & MIDI → Control Surface**, and select **`PDCFixer`** in an empty slot (Input/Output: `None`). This persists across all projects and Live updates.
3. Drop **`PDCFixer Master`** on your **Master** track and click **`AUTO ADD LISTENERS`**!

## Controls (`v0.2.0`)
- **Delay Modes** (centered header, sharp boxed radio pair with uniform `6 px` spacing):
  - `LOCK TO PLAYHEAD` — 0 extra delay, reports missing/unreported latency so audio hits dead on the playhead instantly.
  - `SNAP TO BAR` — wraps track latency to the closest whole bar for tempo-synced LFOs/sidechains.
- **2×3 Equal-Sized Boxed Grid**:
  - Row 1: `AUTO ADD LISTENERS` (enabled once Track 1 or any scanned track has ≥1 listener) | `ADD PRE-FX LISTENERS`
  - Row 2: `PING ALL LISTENERS` | `SCAN`
  - Row 3: `REMOVE ALL LISTENERS` (crimson hover glow) | `STOP` (crimson hover glow)
- **Table & Spectrum Diff Analyzer**:
  - `SHOW DIFF >` / `< HIDE DIFF` — expands the device sideways (`528 px` ↔ `736 px`) to display a 4096-pt variable-resolution log-frequency analyzer (`0Hz`–`20k`, `0` to `-80 dBFS` scale, `+4.5 dB/oct` tilt, high-resolution low-end bins + 1/12-octave high-end smoothing) with 3 toggleable checkmark traces: `✓ ORIG` (White), `✓ FIXED` (Blue), and `✓ DIFF` (Orange).
  - `BYPASS` — true 0-PDC A/B bypass (lights up Signal Orange when active).
  - `Track | Type | Latency` table — full labels (`PING`, `LOM`, `NONE`); click `Latency` to toggle `smp` ↔ `ms`, or click `Track`/`Type` to jump straight to that channel.

## Quick Install (VST3 + Remote Script + Font + M4L Companion)
Builds `PDCFixer.vst3` (`PDCFixer` + `PDCFixer Master`), ad-hoc signs/clears quarantine on macOS, installs the VST3 and `JetBrainsMono-Medium.ttf` font into user-only directories (no admin/sudo required), installs the Python Control Surface (`User Library/Remote Scripts/PDCFixer`), and updates the optional M4L bundle.

### macOS (Apple Silicon + Intel Universal, Command Line Tools only)
```bash
./scripts/install_mac.sh
```
Default Remote Script path: `~/Music/Ableton/User Library/Remote Scripts/PDCFixer`  
Default M4L destination: `~/Music/Ableton/User Library/Presets/Audio Effects/Max Audio Effect/MaxForLive_Master` (override via `./scripts/install_mac.sh "/custom/path"` or `M4L_DEST_DIR`).

### Windows (Visual Studio 2022, PowerShell)
```powershell
.\scripts\install_win.ps1
```
Default Remote Script path: `<Documents>\Ableton\User Library\Remote Scripts\PDCFixer`  
Default M4L destination: `<Documents>\Ableton\User Library\Presets\Audio Effects\Max Audio Effect\MaxForLive_Master` (override via `-M4lDestDir` or `$env:M4L_DEST_DIR`).

> **VST3-only build**: Run `./VST3_Plugin/scripts/build_mac.sh` (macOS) or `.\VST3_Plugin\scripts\build_win.ps1` (Windows).  
> **UI Font**: `JetBrainsMono-Medium.ttf` (SIL OFL 1.1) is installed automatically into your user Fonts folder by the build scripts.

## Tests
```bash
# Core DSP / Hub unit tests
g++ -std=c++17 -O2 -Wall -Wextra -IVST3_Plugin/src VST3_Plugin/src/pdc_hub.cpp VST3_Plugin/tests/test_pdc_fixer.cpp -o test_pdc_fixer && ./test_pdc_fixer

# Full VST3 & Master processor bit-exact null audio + 0.0 rad phase-shift + FFT tests
cmake --build VST3_Plugin/build-mac --target pdc_null_test && ./VST3_Plugin/build-mac/pdc_null_test

# Ableton Python MIDI Remote Script (browser.load_item + TCP JSON bridge) tests
python3 Remote_Script/tests/test_remote_script.py
```
