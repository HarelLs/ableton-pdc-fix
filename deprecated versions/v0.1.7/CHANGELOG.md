# Changelog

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
