# Deprecated Versions (`old ver/deprecated`)

Archived working snapshots of earlier `PDCFIX` releases.  
> **Active release**: Use the root repository (`v0.2.2`, **`HL-Plugins`**: **`PDCListen`** + **`PDCFixer Control`** + `Remote_Script/PDCFixer`) for new projects.

| Version | Era / Description | How to Install & Use |
| :--- | :--- | :--- |
| **[`v0.1.4`](./v0.1.4/)** | Initial pure-C++17 VST3 (3-role `Start` / `End` / `Master`, lazy delay line, state v3, no M4L device yet) | Build with `VST3_Plugin/scripts/build_mac.sh` or `build_win.ps1`; load `PDCFixer.vst3` on tracks (`End` / `Start`) and optionally `Master`. |
| **[`v0.1.7`](./v0.1.7/)** | Early Max for Live Master Companion (`PDC_Master_Companion.amxd`) with Wave View & auto font loader | Build VST3 via `VST3_Plugin/scripts/build_mac.sh` (or `build_win.ps1`), copy `MaxForLive_Master/` to Ableton User Library, drop `PDCFixer` on Track 1 + `.amxd` on Master. |
| **[`v0.1.9`](./v0.1.9/)** | Boxed buttons (`mode: 1`), Wave View Z-order fix, `AUTO ADD LISTENERS` fix, one-step install scripts | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.1.9/`. Drop `PDCFixer` on Track 1 and `.amxd` on Master. |
| **[`v0.1.13`](./v0.1.13/)** | Final Max for Live `.amxd` edition with working `SHOW DIFF >` 4096-pt 3-trace spectrum diff analyzer | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.1.13/`. Uses `osascript`/`SendKeys` clipboard paste with `PDC_Master_Companion.amxd` on Master. |
| **[`v0.2.1`](./v0.2.1/)** | First M4L-agnostic `PDCFixer` + `PDCFixer Master` VST3 + portless Remote Script (before `HL-Plugins` / `PDCListen` + `PDCFixer Control` rename) | Run `./scripts/install_mac.sh` or `.\scripts\install_win.ps1` inside `v0.2.1/`. Enable `PDCFixer` Control Surface in Live Settings and load `PDCFixer Master` on Master. |
