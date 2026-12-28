# PDCFIX (`v0.1.13` — Deprecated Max for Live Edition)

Precision Plugin Delay Compensation (PDC) fixer for **Ableton Live** — combining an open-source (MIT, zero-JUCE) C++17 **VST3 listener** (`PDCFixer.vst3`) with a **Max for Live Master Companion** (`PDC_Master_Companion.amxd`).

## Controls (`v0.1.12`)
- **Delay Modes** (centered header, sharp boxed radio pair with uniform `6 px` spacing):
  - `LOCK TO PLAYHEAD` — 0 extra delay, reports missing/unreported latency so audio hits dead on the playhead instantly.
  - `SNAP TO BAR` — wraps track latency to the closest whole bar for tempo-synced LFOs/sidechains.
- **2×3 Equal-Sized Boxed Grid**:
  - Row 1: `AUTO ADD LISTENERS` (enabled once Track 1 or any scanned track has ≥1 listener) | `ADD PRE-FX LISTENERS`
  - Row 2: `PING ALL LISTENERS` | `SCAN`
  - Row 3: `REMOVE ALL LISTENERS` (crimson hover glow) | `STOP` (crimson hover glow)
- **Table & Spectrum Diff Analyzer**:
  - `SHOW DIFF >` / `< HIDE DIFF` — expands the device sideways (`528 px` ↔ `736 px`) to display a Pro-Q-style 4096-pt variable-resolution log-frequency analyzer (`0Hz`–`20k`, `0` to `-80 dBFS` scale, `+4.5 dB/oct` tilt) with 3 toggleable checkmark traces: `✓ ORIG` (White), `✓ FIXED` (Blue), and `✓ DIFF` (Orange).
  - `BYPASS` — true 0-PDC A/B bypass (lights up Signal Orange when active).
  - `Track | Type | Latency` table — full labels (`PING`, `LOM`, `NONE`); click `Latency` to toggle `smp` ↔ `ms`, or click `Track`/`Type` to jump straight to that channel.

## Quick Install (One-Step Build + VST3 + Clean AMXD Deploy)
Builds `PDCFixer.vst3`, installs the VST3 and `JetBrainsMono-Medium.ttf` font, repackages `PDC_Master_Companion.amxd` from `.maxpat`, deletes any old `.amxd` copies in your Ableton User Library, and copies the fresh `MaxForLive_Master/` bundle.

### macOS (Apple Silicon + Intel Universal, Command Line Tools only)
```bash
./scripts/install_mac.sh
```
Default M4L destination: `~/Music/Ableton/User Library/Presets/Audio Effects/Max Audio Effect/MaxForLive_Master` (override via `./scripts/install_mac.sh "/custom/path"` or `M4L_DEST_DIR`).

### Windows (Visual Studio 2022, PowerShell)
```powershell
.\scripts\install_win.ps1
```
Default M4L destination: `<Documents>\Ableton\User Library\Presets\Audio Effects\Max Audio Effect\MaxForLive_Master` (override via `-M4lDestDir` or `$env:M4L_DEST_DIR`).

> **VST3-only build**: Run `./VST3_Plugin/scripts/build_mac.sh` (macOS) or `.\VST3_Plugin\scripts\build_win.ps1` (Windows).  
> **UI Font**: `JetBrainsMono-Medium.ttf` (SIL OFL 1.1) is installed automatically into your user Fonts folder by the build scripts and `pdc_runner.js` on first load.

## Unit & Null Audio Tests
```bash
# Core DSP / Hub unit tests
g++ -std=c++17 -O2 -Wall -Wextra -IVST3_Plugin/src VST3_Plugin/src/pdc_hub.cpp VST3_Plugin/tests/test_pdc_fixer.cpp -o test_pdc_fixer && ./test_pdc_fixer

# Full VST3 processor bit-exact null audio & 0.0 rad phase-shift tests
cmake --build VST3_Plugin/build-mac --target pdc_null_test && ./VST3_Plugin/build-mac/pdc_null_test
```
