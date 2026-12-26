# Repository Agent Rules (`AGENT.md`)

Rules and platform constraints for any coding agent working in `abelton-pdc-fix`.

## 1. Repository Layout
- `VST3_Plugin/` — MIT C++17 zero-JUCE VST3 (`PDCFixer.vst3`) with lock-free 128-channel `PdcHub` and lazy power-of-2 `StereoDelayLine`.
- `MaxForLive_Master/` — Max for Live companion (`PDC_Master_Companion.maxpat`, binary `PDC_Master_Companion.amxd`, `pdc_hybrid_master.js`, `pdc_runner.js`, `fonts/`).
- `scripts/` — One-step build, clean, and deploy scripts for macOS (`install_mac.sh`) and Windows (`install_win.ps1`).

## 2. Max for Live UI & `.amxd` Rules
- **No pill-shaped `live.text` buttons (`mode: 0`)**: Max's `live.guilib` ignores `rounded: 0.0` and hardcodes semicircular pill corners (`oval = height - 4.0`) whenever `live.text` has `mode: 0`. Always use `mode: 1` with:
  - `"rounded": 0.0`, `"outputmode": 0`
  - `"parameter_invisible": 2`, `"parameter_initial_enable": 1`, `"parameter_initial": [0]`
  - `"sel 1" -> "delay 90" -> "set 0"` back to the button for momentary flash-and-reset
  - A `"bang"` message bridge if the target `js` handler expects `bang` (e.g. `obj-btn-scan` -> `obj-msg-scan` -> `obj-js`).
- **Z-order in `.maxpat` JSON**: Lower indices in `patcher.boxes[]` render **in front**; `"background": 1` panels must be placed at the end of `boxes[]`.
  - Keep transparent overlays (`obj-spec-diff`) **before** opaque backgrounds (`obj-spec-fixed`), and place `panel` borders (`obj-wave-box`, `obj-status-bg`) **after** the objects they frame.
- **Diff View `spectroscope~` setup**: Use dual stacked `spectroscope~` objects (`interval: 16`, `logfreq: 1`, `logamp: 1`, `sono: 0`) with `obj-spec-diff` (`bgcolor` alpha `0.0`) on top of `obj-spec-fixed` (opaque dark obsidian) inside the `obj-wave-box` `panel` border (`spectroscope~` ignores `bordercolor`).
- **`hover` outlets**: `hover` has 4 outlets (`0`: entered, `1`: dumpout `none`, `2`: left, `3`: left `none`). Wire outlet `2` (never `1`) for hover-exit.
- **Always rebuild `.amxd` after editing `.maxpat`**:
  - `.amxd` consists of the 32-byte header `ampf\x04\x00\x00\x00aaaameta\x04\x00\x00\x00\x00\x00\x00\x00ptch` + 4-byte little-endian JSON byte length + exact UTF-8 JSON (no BOM) of `PDC_Master_Companion.maxpat`.
- **Windows PowerShell JSON compatibility**: Never introduce case-insensitive duplicate keys in `.maxpat` so Windows PowerShell 5.1 `ConvertFrom-Json` always succeeds.

## 3. JavaScript, Node & C++ Audio Rules
- **No silent `try/catch` failures in `pdc_hybrid_master.js`**: Verify every helper call exists (Max `js` silently swallows `ReferenceError` inside `try/catch`).
- **Cross-platform `pdc_runner.js`**: Preserve macOS `osascript` virtual key code handling, Windows `WScript.Shell` `SendKeys`, and automatic per-user `JetBrainsMono-Medium.ttf` font installation.
- **Real-time audio safety in `VST3_Plugin/`**: Never allocate, lock, or perform I/O on the audio processing thread.

## 4. Build, Verification & Git Workflow
- **Cross-platform scripts**: Keep `scripts/install_mac.sh`, `scripts/install_win.ps1`, `VST3_Plugin/scripts/build_mac.sh`, and `VST3_Plugin/scripts/build_win.ps1` working on both macOS and Windows (quote paths with spaces, check `$LASTEXITCODE` in PowerShell, avoid requiring Python on Windows).
- **Verify changes before committing**:
  - For `MaxForLive_Master/` changes: validate all patchlines, inlets/outlets, `mode == 1`, `rounded == 0.0`, and `.amxd` byte parity with `.maxpat`, and test `./scripts/install_mac.sh` on macOS.
  - For `VST3_Plugin/` changes: run the C++ unit test suite (`test_pdc_fixer.cpp`) and rebuild `PDCFixer.vst3`.
- **Always update docs when committing and pushing**: Update `CHANGELOG.md` and `README.md` with every release/feature/bugfix commit.
- **Safe git commits**: Stage specific paths with `--` and double quotes; never commit `.DS_Store`, `VST3_Plugin/build-mac/`, `VST3_Plugin/build-win/`, or temporary binaries (`test_pdc_fixer`).
