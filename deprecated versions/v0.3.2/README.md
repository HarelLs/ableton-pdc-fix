# PDCFIX (`v0.3.2`) — HL-Plugins

Precision Plugin Delay Compensation (PDC) fixer for **Ableton Live 11 & 12** (Intro, Standard & Suite on **macOS & Windows**) — combining a dual-plugin zero-JUCE C++17 VST3 bundle (`HL-Plugins`: **`PDCFixer Listener`** + resizable **`PDCFixer Control`**) with an in-process **Ableton Python MIDI Remote Script** (`Remote_Script/PDCFixer`). Zero Max for Live dependency, zero admin privileges, zero open ports, and zero OS Accessibility prompts.

## Architecture (`HL-Plugins`)
1. **`PDCFixer.vst3`** (Universal macOS `arm64 + x86_64` & Windows `x64`, vendor tag **`HL-Plugins`**):
   - **`PDCFixer Listener`**: Headless track listener (`createView() -> nullptr`) with a persisted `Position` (`Chain Start` / `Sync Point` / `Chain End`). It pings true black-box latency (stale pings are invalidated when devices change), reports missing latency to Ableton's PDC engine, and applies the exact sidechain alignment pads the Remote Script computes. Pads are real-time-safe delays whose buffers are allocated off the audio thread. With no pad, audio passes bit-exact (`0.0f` null, `0.0 rad` phase shift).
   - **`PDCFixer Control`**: Drop onto your **Master** track for the freely resizable, proportionally scaling Matte Obsidian / Midnight Navy UI (`LOCK TO PLAYHEAD` / `SNAP TO BAR`, `AUTO ADD LISTENERS`, `ADD PRE-FX LISTENERS`, `PING ALL LISTENERS`, `SCAN`, `REMOVE ALL LISTENERS`, `STOP`, **`NULL`** live `FIXED − BYPASS` difference monitor, `BYPASS`, collapsible **`LOG`**, **`CHANNELS`**, and **`DIFF`** sections with triangle toggle headers, draggable scrollbar + smooth mouse/trackpad scrolling on the `Track | Type | Latency` sidebar, and expandable 4096-pt variable-resolution `ORIG / FIXED / DIFF` spectrum analyzer, `"fixed by HL"` + version label that turns orange when the Remote Script or a track's listeners are on another version). Zero audio latency, bit-exact passthrough when `NULL` is off.
2. **`Remote_Script/PDCFixer`** (Python 3 Control Surface):
   - Uses `Application.browser.load_item()` + `song.move_device()` directly inside Live over portless per-user local IPC (`0700`) — **no exposed TCP/UDP ports, no firewall prompts, no admin/sudo, no macOS Accessibility prompts, no Track 1 seed listener, and no `Cmd+C`/`Cmd+V` clipboard pasting**.

### One-Time Setup in Ableton Live
1. Run the installer for your OS below.
2. Open Ableton Live **Settings → Link, Tempo & MIDI → Control Surface**, and select **`PDCFixer`** in an empty slot (Input/Output: `None`). This persists across all projects and Live updates.
3. Under **Plug-Ins → VST3 → HL-Plugins**, drop **`PDCFixer Control`** onto your **Master** track and click **`AUTO ADD LISTENERS`**.

## Sidechain & Ducker Alignment
Live compensates track *outputs*, but it does **not** align a sidechain key with the main input of the device it feeds. It also gives plug-ins a song position that ignores the latency of the devices before them. So a ducker after a 512-sample EQ fires 512 samples early, and tempo-synced duckers (LFOTool, ShaperBox, Kickstart, VolumeShaper, synced Auto Pan/Filter) run early by their upstream latency.

The Remote Script models the whole set as a latency graph (groups, returns via sends, monitored inputs, rack chains, master) and solves exact, integer sample pads:
- A **Sync Point** listener goes immediately before every time-critical device. When the key arrives later than the main signal, it delays the main input.
- The key track's **Chain End** listener delays `Post FX` / `Post Mixer` keys when the main signal is later. One key feeding several duckers is padded once, and each other consumer is padded at its own Sync Point.
- Keys routed with the source track's **Audio To → device** are found too, for any plug-in (verified in Live 12.4.17 with kHs Compactor). A key picked in Live's own plug-in sidechain panel is hidden from Live's API (VST/AU sidechains, e.g. Pro-C 3, Trackspacer), and Live doesn't line it up either. So PDCFixer finds those keys itself:
- **Sidechain probe** (runs at the end of **PING ALL**, only when a track between its Start and End listeners holds a plug-in whose key is hidden). Every Chain Start plays quiet noise through its chain. Every key track's Chain End sends short loud bursts in the rounds of its own code, and all keys fire at the same time. A chain whose level dips (ducker) or rises (gate) right after the bursts reacted in exactly its key's rounds. Codes are all w-of-L patterns, so 12 tracks need 1 silent warm-up + 6 coded + 1 silent control round (~5.6 s) and 30 tracks need 1 + 7 + 1. A chain that reacts to two keys, misses a round, or reacts in the silent control round is re-tested one candidate per round, or skipped with a warning. The Master's End listener stays silent during the probe, so nothing reaches the speakers. Tracks routed to Ext. Out never burst, and the probe is skipped while a track is soloed in Cue mode. The found key is aligned like an Audio To key: a Sync Point is added in front of the plug-in, and it saves the key as the key track's **Listener ID**, so the result survives reloading the set.
- Limits: the plug-in must actually react (its own external sidechain on, Mix above 0, threshold reachable by the +6 dBFS RMS, 80 ms broadband burst). Listeners from sets saved before v0.2.4 lack the probe parameters: click **AUTO ADD LISTENERS** once to replace them. The raw probe codes and results are written to Live's `Log.txt`. `Pre FX` keys and plug-ins inside racks aren't probed, and with several hidden-key plug-ins on one track the known sidechain names (Pro-C, Trackspacer, Compactor, ...) win, else the first one. Re-run PING ALL after changing a sidechain.
- The Audio To route also works (verified in Live 12.4.17 with kHs Compactor): use a spare audio track for the key (Audio From = key track, Monitor = In, Audio To = the plug-in), so the key track stays in the mix.
- **Not fixable (warned)**: `Pre FX` and rack-chain taps (they are taken before any device that could delay them) and feedback loops (a ducker keyed from its own group).
- Alignment is re-solved every 2 s by the Remote Script itself, so it follows edits even while the Control window is closed.
- Latency changes are reported to Live from the UI thread (never from the audio thread). Listener identities are re-checked on every solve, because Live resets a freshly loaded plug-in once.

## Controls
- **Delay Modes**:
  - `LOCK TO PLAYHEAD` — sample-exact sidechain alignment, no extra bar delay. Tempo-synced duckers after latent devices still drift (the status bar says so).
  - `SNAP TO BAR` — like LOCK, plus every Sync Point in front of a tempo-synced ducker rounds its upstream latency up to a whole bar (following live tempo/time-signature changes), so the ducker's LFO lands exactly on the grid. **Master** stays in Playhead Sync.
- **PING ALL** measures each track's real Start→End latency to catch plug-ins that report it wrong. Return tracks and chains with delays/reverbs are skipped: an impulse can't tell an echo from latency, so they keep Live's own figures (`LOM`). Then it runs the sidechain probe (see above).
- **2×3 Equal-Sized Boxed Grid**:
  - Row 1: `AUTO ADD LISTENERS` | `ADD PRE-FX LISTENERS`
  - Row 2: `PING ALL LISTENERS` | `SCAN`
  - Row 3: `REMOVE ALL LISTENERS` (crimson hover glow) | `STOP` (crimson hover glow)
- **Collapsible Panels, Proportional Scaling, Live `NULL` & Spectrum Diff** *(drag any edge/corner to resize & zoom up to 3×)*:
  - **Proportional UI zoom** — dragging the window larger smoothly scales every button, font, triangle, row, scrollbar, and spectrum plot up to `3×` vector-sharp on macOS and Windows; extra width/height beyond uniform scaling expands the Channels list and Spectrum plot.
  - **`▶ LOG` / `LOG ◀`**, **`▶ CHANNELS` / `CHANNELS ◀`**, and **`▶ DIFF` / `DIFF ◀`** — each panel collapses cleanly (forward triangle + title when closed; title + backwards triangle when open) and automatically resizes the window at your current zoom scale (`288×148` ultra-compact controls-only strip up to `736×172` full workstation view at `1×`). `NULL` and `BYPASS` stay reachable in every state.
  - **`NULL`** — true **same-pass, zero-bypass live null monitor** directly on Master (no loop capture, no replay, no bypass switching). Every `Chain End` listener with unreported latency fixed by `PING ALL` streams its exact live timing difference `g_k · (x_k(t) − x_k(t − unreportedLat_k))` (weighted by Live's real track/group faders and mute/solo state) into `PdcHub`'s lock-free timeline (addressed by Master Control's own sample counter), delayed by exactly the PDC Live adds between that End and the Master, so residuals of tracks with different latencies line up like the mix does; Master consumes it on the **exact same audio pass**. Tracks that never reach the Master (`Ext. Out`, `Sends Only`) are left out. Because both waves come from the same live pass, free-running synths, randomized oscillators, and LFOs cancel to **exact `0.0f` (`-inf dB`)**, letting you audition only the real live PDC timing difference immediately (64-sample click-free fade in/out).
  - **`Track | Type | Latency` sidebar** — full labels (`PING`, `LOM`, `NONE`); click `Latency` to toggle `smp` ↔ `ms`, click `Track`/`Type` to jump straight to that channel, and scroll via either the **draggable scrollbar** (click track to jump, drag thumb to scrub) or **mouse wheel / trackpad**.
  - **`DIFF`** — shows the 4096-pt variable-resolution log-frequency analyzer (`0Hz`–`20k`, `0` to `-80 dBFS` scale, `+4.5 dB/oct` tilt) with 3 toggleable checkmark traces: `✓ ORIG` (White), `✓ FIXED` (Blue), and `✓ DIFF` (Orange).
  - **`BYPASS`** — true 0-PDC A/B bypass (Signal Orange when active).

## Quick Install (Per-User, No Admin Required)
Builds `PDCFixer.vst3` (`PDCFixer Listener` + `PDCFixer Control`), ad-hoc signs/clears quarantine on macOS, installs the VST3 and `JetBrainsMono-Medium.ttf` font into user-only directories, installs the Python Control Surface (`User Library/Remote Scripts/PDCFixer`), and cleans up any legacy M4L files.

### macOS (Apple Silicon + Intel Universal, Command Line Tools only)
```bash
./scripts/install_mac.sh
```
Installed paths:
- VST3: `~/Library/Audio/Plug-Ins/VST3/PDCFixer.vst3`
- Remote Script: `~/Music/Ableton/User Library/Remote Scripts/PDCFixer`

### Windows (Visual Studio 2022, PowerShell)
```powershell
.\scripts\install_win.ps1
```
Installed paths:
- VST3: `%LOCALAPPDATA%\Programs\Common\VST3\PDCFixer.vst3`
- Remote Script: `<Documents>\Ableton\User Library\Remote Scripts\PDCFixer`

> **VST3-only build**: Run `./VST3_Plugin/scripts/build_mac.sh` (macOS) or `.\VST3_Plugin\scripts\build_win.ps1` (Windows).  
> **UI Font**: `JetBrainsMono-Medium.ttf` (SIL OFL 1.1) is installed automatically into your user Fonts folder by the build scripts.  
> **Editor (Zed / VS Code clangd / Pylance)**: configure the build once (`cmake -S VST3_Plugin -B VST3_Plugin/build-mac`) so `.clangd` finds `compile_commands.json` and the Steinberg SDK headers. `pdc_view_win.cpp` is checked against Homebrew's `mingw-w64`; `pyrightconfig.json` and `ruff.toml` keep Live's untyped API from flooding the Problems panel.

## Proof: What Ableton Live's PDC Misses (and Measured A/B Verification)

Ableton Live's built-in Plugin Delay Compensation aligns track *outputs* using only the latency each plug-in **declares** to the host. That leaves three real gaps Live does not fix on its own:
1. **Unreported / misreported plug-in latency** — Live trusts `getLatencySamples()` blindly. Any internal DSP, lookahead, or oversampling latency a plug-in fails to declare (or declares slightly wrong) stays permanently late in the mix and smears drum/bus phase alignment.
2. **Tempo-synced plug-ins after latent devices** — Live feeds plug-ins a host song-position/PPQ clock that ignores upstream track latency, so tempo-synced duckers and LFOs (LFOTool, ShaperBox, Kickstart, VolumeShaper, synced Auto Pan/Filter) fire early by the full upstream latency (e.g. ~209 ms early after a 9,216-sample linear-phase EQ at 44.1 kHz).
3. **Uncompensated sidechain paths** — Sidechain taps carrying unreported latency, or sidechain routes Live's graph does not align, drift relative to the main signal.

### Real-World A/B Benchmark (Ableton Live 12.4.17, 35-Track Set @ 44.1 kHz)
To verify both that **PDCFixer fixes timing errors Live misses** and that it **introduces zero sidechain damage or tonal coloration**, all 32 individual stems of a full 35-track production set (47.4 s, 112 kick hits, 6 sidechained VST3 duckers with 0.4–318 ms of upstream latency) were exported twice with identical settings: **`PDCFixer ON`** vs **`BYPASS`**.

| Metric | Measured Result (`ON` vs `BYPASS`) | What It Proves |
|---|---|---|
| **Drum percussion chain** (`Chorus → EQ → Inflator → LFO → Limiter → Pro-Q 4` + drum bus) | **−78 samples (−1.77 ms)** compensated (`77 + 1` smp unreported) | Live's PDC missed 78 smp; `PING ALL` caught it and pulled groove transients **1.74 ms tighter** to the kick (`+6.73 ms → +4.99 ms`) and **1.50 ms tighter** to the snare (`+5.74 ms → +4.24 ms`). |
| **Guitar / amp chains** (`UADx LA-2A → Showtime 64 → Saturn 2 → Pro-L 2 → Pro-Q 4`) | **−13 samples (−0.29 ms)** compensated | Live's PDC missed 13 smp of real chain latency; `PING ALL` aligned both tracks and their parent groups. |
| **Snare & drum bus chains** | **−1 to −2 samples** compensated | Sub-millisecond bus/snare reporting drift corrected automatically. |
| **6 hidden-panel VST3 sidechains** (`kHs Compactor` / `Pro-C 3`, 112 kick hits) | **0.0 ms envelope lag** (`corr = 0.996–0.9997`), −3 dB dip onset identical (`+1.50–2.00 ms`) | All 6 hidden sidechain keys were auto-discovered by the parallel probe; PDCFixer never breaks or shifts aligned sidechains. |
| **Full spectrum (`20 Hz – 20 kHz`, 31 1/3-octave bands)** | **≤ ±0.1 dB** across all deterministic tracks; unpadded tracks shift **0 samples** and null to **−106 to −186 dB** | Zero EQ coloration, zero phase distortion, and bit-exact passthrough (`0.0f` / `0.0 rad` in `pdc_null_test`). |

> **Reproduce on your own set:** Run the included independent verifier ([`scripts/verify_ab_export.py`](scripts/verify_ab_export.py)) using the third-party protocol below.

## Test Methodology (Third-Party Reproducible)

Every claim above can be independently audited across five verification layers — four automated suites (zero DAW required) plus an end-to-end Ableton Live A/B stem export verifier.

### 1. Core DSP, Hub & Sidechain Probe Unit Tests (`test_pdc_fixer.cpp`)
- **What it checks:** Sample-accurate stereo delay line (exact impulse delay, bit-exact 0-delay passthrough, delay-line fade-in on transitions), Closest-Bar Grid Sync wrap math (`computeClosestBarDelay`), lock-free `PdcHub` channel accounting, and the `SidechainProbe` engine (parallel multi-key coding, ducker dip ≥ 3 dB vs gate rise ≥ 10 dB vs release recovery rejection, baseline wobble adaptation).
- **Run:**
```bash
clang++ -std=c++17 -O2 -Wall -Wextra -IVST3_Plugin/src \
  VST3_Plugin/src/pdc_hub.cpp VST3_Plugin/tests/test_pdc_fixer.cpp -o /tmp/test_pdc_fixer && /tmp/test_pdc_fixer
```

### 2. Full VST3 Null-Audio, Phase-Shift, FFT & State Tests (`pdc_null_test`)
- **What it checks:** Instantiates the compiled VST3 processors and controllers directly via the Steinberg SDK host (`21` tests): `0.0f` bit-exact null and `0.0 rad` phase shift across passthrough / BYPASS / Master Control, exact sample-delayed impulse alignment, Sync Point bar-wrap live tempo tracking, UI-thread `restartComponent(kLatencyChanged)` notification (never from the audio thread), v1–v5 state migration, probe audio burst/muting behavior, FFT analyzer accuracy, `MasterUiController` collapsible panels, proportional `uiScale()` zoom, scrollbar dragging, mouse-wheel scrolling, the sample-locked live **`NULL`** (`FIXED − BYPASS`) monitor (residuals of tracks with different PDC meeting at the Master, `NaN` / clamp guards, no pile-up without Master, history gaps), the ping pick (linear-phase pre-ringing, echoes, pre-ping tails), and the version check (`Listener Version` published on the first block and re-asserted on state restore, footer label and `OLD` rows).
- **Run:**
```bash
cmake --build VST3_Plugin/build-mac --target pdc_null_test && ./VST3_Plugin/build-mac/pdc_null_test
```

### 3. Official Steinberg VST3 Validator (94 Checks)
- **What it checks:** Full VST3 specification compliance (bus arrangements, parameter normalization/string round-trips, thread safety, silence flags, state persistence, editor view lifecycle) for both `PDCFixer Listener` and `PDCFixer Control`.
- **Run:**
```bash
./VST3_Plugin/build-mac/bin/Release/validator VST3_Plugin/build-mac/VST3/Release/PDCFixer.vst3
```

### 4. Ableton Remote Script, Latency-Graph Solver & Probe Tests (`test_remote_script.py`)
- **What it checks (`31` unit tests):** Exact integer pad solver across tracks, groups, nested racks, returns/sends, monitored inputs, `Audio To` routes, feedback-loop rejection, `SNAP TO BAR` scoping (Master pinned to Playhead Sync), constant-weight parallel probe coding/decoding, single-candidate re-testing, unstable/LFO chain rejection, Ext. Out & Cue-solo safety skips, v0.2.4 / v0.3.2 listener upgrades (keeping `Listener ID` / `Probe Key`), plug-in vs Remote Script version warnings, Live 12 fresh-plugin reset regression, and portless IPC.
- **Run:**
```bash
python3 -B Remote_Script/tests/test_remote_script.py
```

### 5. End-to-End Ableton Live A/B Export Protocol (`scripts/verify_ab_export.py`)
Any third party can audit PDCFixer on their own Ableton Live project without trusting any internal meter:
1. **Prepare the set:** Drop `PDCFixer Control` on Main/Master, run **AUTO ADD LISTENERS** and **PING ALL LISTENERS** (wait until idle). Choose a representative 16–32 bar section with kick, bass, drums, and sidechained tracks.
2. **Export `ON`:** **File → Export Audio/Video** → Rendered Track: **All Individual Tracks** (and optionally a second export of **Master**), WAV, 24-bit, project sample rate, **Normalize: Off**, **Dither: No Dither** → save into `ab/on/`.
3. **Export `BYPASS`:** Click **BYPASS** in `PDCFixer Control` (wait for `BYPASS ON`), export the exact same loop range with identical settings → save into `ab/bypass/`.
4. **Verify the measurement script itself (synthetic ground truth):**
```bash
pip install numpy scipy soundfile
python3 scripts/verify_ab_export.py --self-test
```
   *Expected:* detects injected `−78 smp` timing shift (`−205 dB` aligned null), `0 smp` dry null (`< −120 dB`), and `25 ms → 1 ms` sidechain ducking correction (`−24 ms` envelope lag).
5. **Run on your Live exports:**
```bash
python3 scripts/verify_ab_export.py ab/on ab/bypass --key kick --ducked bass synth piano group
```
- **Algorithms used (all open in [`scripts/verify_ab_export.py`](scripts/verify_ab_export.py)):**
  - *Sample-accurate lag:* FFT GCC-PHAT cross-correlation (`ON` relative to `BYPASS`; negative = earlier/compensated) + lag-aligned null residual (`20·log10(RMS(ON_aligned − BYPASS) / RMS(BYPASS))`).
  - *Sidechain timing:* Key transient detection on `--key` stem, full-length smoothed RMS envelope cross-correlation (`1 ms` resolution), plus Hilbert-envelope median gain-reduction curve (`0.5 ms` resolution) reporting exact `−3 dB` and `−10 dB` dip onset times relative to key onset.
  - *Full-spectrum transparency:* 31-band ISO 1/3-octave Welch PSD (`20 Hz – 20 kHz`, `nperseg = 32768`) per stem and on Master, plus 4th-order zero-phase Butterworth `< 120 Hz` low-end RMS/peak comparison.
  - *Controlling for non-deterministic synths:* Synths with free-running oscillators or non-zero phase randomization (e.g., Vital `PHASE RAND > 0%`, analog-modeled VCOs, round-robin samplers, chorus/reverb modulation) differ between any two bounces regardless of PDC. Lock oscillator phase to `0%` (or inspect individual stem spectra and envelopes) when null-testing bass layers.
