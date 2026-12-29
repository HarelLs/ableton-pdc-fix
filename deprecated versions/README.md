# Deprecated Versions (`deprecated versions`)

Archived working snapshots of earlier `PDCFIX` releases.  
> **Active release**: the repository root. Use it for new projects.
> Snapshots are added by `scripts/release.sh`. Releases up to v0.3.2 are under the MIT License. v0.3.3 was never committed on its own: its changes are part of v0.4.0.

| Version | Era / Description | How to Install & Use |
| :--- | :--- | :--- |
| **[`v0.1.4`](./v0.1.4/)** | Initial pure-C++17 VST3 (3-role `Start` / `End` / `Master`, lazy delay line, state v3, no M4L device yet) | Build with `VST3_Plugin/scripts/build_mac.sh` or `build_win.ps1`; load `PDCFixer.vst3` on tracks (`End` / `Start`) and optionally `Master`. |
| **[`v0.1.7`](./v0.1.7/)** | Early Max for Live Master Companion (`PDC_Master_Companion.amxd`) with Wave View & auto font loader | Build VST3 via `VST3_Plugin/scripts/build_mac.sh` (or `build_win.ps1`), copy `MaxForLive_Master/` to Ableton User Library, drop `PDCFixer` on Track 1 + `.amxd` on Master. |
| **[`v0.1.9`](./v0.1.9/)** | Boxed buttons (`mode: 1`), Wave View Z-order fix, `AUTO ADD LISTENERS` fix, one-step install scripts | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.1.9/`. Drop `PDCFixer` on Track 1 and `.amxd` on Master. |
| **[`v0.1.13`](./v0.1.13/)** | Final Max for Live `.amxd` edition with working `SHOW DIFF >` 4096-pt 3-trace spectrum diff analyzer | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.1.13/`. Uses `osascript`/`SendKeys` clipboard paste with `PDC_Master_Companion.amxd` on Master. |
| **[`v0.2.1`](./v0.2.1/)** | First M4L-agnostic `PDCFixer` + `PDCFixer Master` VST3 + portless Remote Script (before `HL-Plugins` / `PDCListen` + `PDCFixer Control` rename) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.2.1/`. Enable `PDCFixer` Control Surface in Live Settings and load `PDCFixer Master` on Master. |
| **[`v0.2.2`](./v0.2.2/)** | `HL-Plugins` rebrand: `PDCListen` + `PDCFixer Control`, footer | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.2.2/`. |
| **[`v0.2.3`](./v0.2.3/)** | Sidechain latency-graph solver, UI-thread latency reporting, Live 12 fixes | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.2.3/`. |
| **[`v0.2.4`](./v0.2.4/)** | Parallel sidechain probe, third-party A/B verifier & test methodology | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.2.4/`. |
| **[`v0.3.0`](./v0.3.0/)** | Collapsible LOG/CHANNELS/DIFF UI panels, draggable scrollbar & smooth wheel scroll | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.3.0/`. |
| **[`v0.3.1`](./v0.3.1/)** | Live NULL monitor on a delay-aligned timeline, ping pre-ring fix, UI scaling, clean editor setup | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.3.1/`. |
| **[`v0.3.2`](./v0.3.2/)** | Version label next to the credits, listener version check, bundle Info.plist fix | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.3.2/`. |
| **[`v0.4.0`](./v0.4.0/)** | MLS GCC-PHAT ping, stereo `NULL` / `DIFF`, latency hysteresis (draft release on GitHub) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.4.0/`. |
| **[`v0.4.1`](./v0.4.1/)** | Min / Max Latency, calibrated `DIFF` meters (not released) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.4.1/`. |
| **[`v0.4.2`](./v0.4.2/)** | `Phase Fix`, automation-aware `PING ALL` (not released) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.4.2/`. |
| **[`v0.4.3`](./v0.4.3/)** | Switched effects, wiring read from the saved set, silent pings (not released) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.4.3/`. |
