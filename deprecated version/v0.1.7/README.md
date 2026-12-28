# PDCFIX (`v0.1.7`)

Precision Plugin Delay Compensation (PDC) fixer for **Ableton Live** — combining an open-source (MIT, zero-JUCE) C++17 **VST3 listener** (`PDCFixer.vst3`) with a **Max for Live Master Companion** (`PDC_Master_Companion.amxd`).

## Controls (`v0.1.7`)
- **Delay Modes** (centered header, boxed radio pair with uniform `6 px` spacing):
  - `LOCK TO PLAYHEAD` — 0 extra delay, reports missing/unreported latency so audio hits dead on the playhead instantly.
  - `SNAP TO BAR` — wraps track latency to the closest whole bar for tempo-synced LFOs/sidechains.
- **2×3 Equal-Sized Grid**:
  - Row 1: `AUTO ADD LISTENERS` (disabled until Track 1 has ≥1 listener) | `ADD PRE-FX LISTENERS`
  - Row 2: `PING ALL LISTENERS` | `SCAN`
  - Row 3: `REMOVE ALL LISTENERS` (crimson hover glow) | `STOP` (crimson hover glow)
- **Table & Utilities**:
  - `SHOW WAVE >` / `< HIDE WAVE` — expands the device sideways (`528 px` ↔ `736 px`) to display a live `ORIG` (Navy) vs. `FIXED` (White) waveform overlay.
  - `BYPASS` — true 0-PDC A/B bypass (lights up Signal Orange when active).
  - `Track | Type | Latency` table — full labels (`PING`, `LOM`, `NONE`); click `Latency` to toggle `smp` ↔ `ms`, or click `Track`/`Type` to jump straight to that channel.

## Quick Install
### macOS (Apple Silicon + Intel Universal, Command Line Tools only)
```bash
cd VST3_Plugin
./scripts/build_mac.sh
```
Copy `MaxForLive_Master/` into:
`~/Music/Ableton/User Library/Presets/Audio Effects/Max Audio Effect/`

### Windows (Visual Studio 2022)
```powershell
cd VST3_Plugin
.\scripts\build_win.ps1
```
Copy `MaxForLive_Master/` into your Ableton User Library `Max Audio Effect` folder.

> **UI Font**: `JetBrainsMono-Medium.ttf` (SIL OFL 1.1) is installed automatically into your user Fonts folder by both the build scripts and `pdc_runner.js` on first load.

## Unit Tests
```bash
g++ -std=c++17 -O2 -Wall -Wextra -IVST3_Plugin/src VST3_Plugin/src/pdc_hub.cpp VST3_Plugin/tests/test_pdc_fixer.cpp -o test_pdc_fixer && ./test_pdc_fixer
```
