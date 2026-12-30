# <img src="VST3_Plugin/resource/icon.png" width="36" align="absmiddle" alt="PDCFixer icon"> PDCFIX (`v0.4.4`) — HL-Plugins

Precision Plugin Delay Compensation (PDC) fixer for **Ableton Live 11 & 12** (Intro, Standard & Suite, **macOS & Windows**) — a zero-JUCE C++17 VST3 bundle (`HL-Plugins`: **`PDCFixer Listener`** + **`PDCFixer Control`**) paired with an in-process **Python MIDI Remote Script** (`Remote_Script/PDCFixer`). Zero Max for Live dependency, zero admin privileges, zero open ports, zero Accessibility prompts.

![PDCFixer Control UI](docs/plugin_ui.png)

| Control | What It Does |
|---|---|
| **`CHANNELS ◀`** | Collapses or expands the middle `Track \| Type \| Latency` sidebar (window resizes automatically at your current zoom up to `3×`). |
| **`DIFF ◀`** | Collapses or expands the right 4096-pt `SPECTRUM [ORIG / FIXED / DIFF]` analyzer panel. |
| **`NULL`** | Same-pass live difference monitor (`FIXED − BYPASS`) directly on Master — auditions only the exact timing residual corrected by `PING ALL` without bypassing or loop capture, so free-running synths/LFOs cancel to `-inf dB`. |
| **`BYPASS`** | True 0-latency, 0-PDC A/B bypass across all listeners for instant before/after comparison. |
| **`MIN LATENCY`** | Sample-exact unreported-latency and sidechain alignment with zero extra bar delay. |
| **`MAX LATENCY`** | Like `MIN LATENCY`, plus rounds upstream latency before tempo-synced duckers (LFOTool, ShaperBox, Kickstart, synced Auto Pan/Filter) up to an exact whole bar so their LFOs land on the grid (Master stays in Min Latency). 2- and 4-bar cycles are snapped to 2 or 4 bars when Live shows the cycle length and the buffer can hold it (adding that much latency); others can still be offset by whole bars; if the wrap doesn't fit the 262,143-sample buffer (e.g. 96 kHz under ~88 BPM) the ducker is left as is, with a warning. |
| **`AUTO ADD LISTENERS`** | Inserts (and upgrades older) `PDCFixer Listener` devices across tracks, groups, returns, and Master (`Chain End`, `Chain Start` on tracks with effects when `ADD PRE-FX LISTENERS` is on, and `Sync Point` before sidechained/tempo-synced devices; skips bare 0-effect audio tracks unless needed as a sidechain key), then automatically runs `PING ALL` + sidechain probing. |
| **`ADD PRE-FX LISTENERS`** | On by default. Controls whether `AUTO ADD LISTENERS` places `Chain Start` listeners before FX chains so `PING ALL` can measure real unreported latency and probe hidden VST/AU sidechains. |
| **`PING ALL LISTENERS`** | Measures every pingable track's true Start→End latency via broadband MLS GCC-PHAT to catch unreported latency, then runs the muted parallel probe to discover hidden VST/AU sidechain keys. Tracks with automated effects are measured where in the arrangement those are most open: the spot is looked up in the saved `.als` (save your set first; otherwise the playhead steps through the song for a few seconds), and the playhead returns to where it was. |
| **`SCAN`** | Immediately re-scans the Live set, refreshes the `CHANNELS` table, and re-solves all sidechain alignment pads. |
| **`REMOVE ALL LISTENERS`** | Removes every `PDCFixer Listener` from the set and stops the background 2 s auto-solve loop. |
| **`STOP`** | Cancels an in-progress `AUTO ADD` or `PING ALL` / sidechain probe operation immediately. |
| **`LOG ◀`** | Collapses or expands the multi-line word-wrapped status log (`On / Miss / Max`, full unwrapped warnings/hover explanations for `MIN LATENCY` / `MAX LATENCY`, live `NULL` RMS difference, and live audio buffer-size notice — warns in orange below `256 smp`). |
| **`READ .ALS`** | Off by default (unticked). Tick it to let PDCFIX read your saved set, on your computer only and without changing it, for what Live hides from scripts. While unticked, the file is never opened. See [Privacy](#privacy). |
| **Channels Table** | Click any track row to jump to it in Live; click `Latency` to toggle `smp` ↔ `ms`. Badges: `PING` (measured), `LOM` (Live-reported), `VAR` (orange — bulk latency fixed, `LOG`/hover shows which frequency range is still late; **click `VAR`** to align every frequency with `Phase Fix`), `FIX` (blue — every frequency aligned; click to undo; dim — on, nothing to correct), `LONG` (orange — the track is later than Live knows by more than 2048 samples: **click it** if that is a slow plug-in, not an echo; blue — fixed, click to undo), `OLD` (orange — upgrade via `AUTO ADD`), `~` suffix (timing is fixed, but `NULL` / `DIFF` are approximate because of group FX, hidden latency inside a rack, or a reverb / delay return; hover to read why). |
| **`✓ ORIG` / `✓ FIXED` / `✓ DIFF`** & **`METERING MODE`** | Toggle the three analyzer traces: **ORIG** (white — uncompensated Live mix `FIXED − NULL`), **FIXED** (blue — live compensated Master mix), and **DIFF** (orange — exact spectrum of the audible `NULL` residual), with a centered **`METERING MODE`** (`RMS` / `TP` / `LUFS`) selector underneath (`+12 dB` over-0 headroom) and a bottom-left live readout tracking `FIXED`, `DIFF` (when `DIFF`/`NULL` is selected or clicked), or `ORIG` (when bypassed or `FIXED == ORIG`). |

## Quick Install & Setup

**You need two plug-ins, and one file holds both:** `PDCFixer.vst3` contains `PDCFixer Control` (Master track) and `PDCFixer Listener` (added to your tracks by `AUTO ADD LISTENERS`). The `PDCFixer` Remote Script is needed too.

```bash
# macOS (Apple Silicon + Intel Universal, Command Line Tools only)
./scripts/install_mac.sh         # VST3
./scripts/install_mac.sh --au    # or the Audio Unit (use one format, not both)
```
```powershell
# Windows (Visual Studio 2022, PowerShell)
.\scripts\install_win.ps1
```

Installs into user-only directories: VST3 (`~/Library/Audio/Plug-Ins/VST3/PDCFixer.vst3` or `%LOCALAPPDATA%\Programs\Common\VST3\PDCFixer.vst3`), UI font (`JetBrainsMono-Medium.ttf`), and Remote Script (`User Library/Remote Scripts/PDCFixer`).

1. In Ableton Live **Settings → Audio**, use a buffer size of **`256`–`512+` samples** (`512` recommended; low-latency buffers below `256` samples show a warning in the plugin UI).
2. In Ableton Live **Settings → Link, Tempo & MIDI → Control Surface**, select **`PDCFixer`** (Input/Output: `None`).
3. Drop **Plug-Ins → VST3 → HL-Plugins → `PDCFixer Control`** onto your **Master** track.
4. Click **`AUTO ADD LISTENERS`** (automatically inserts listeners, runs `PING ALL`, and probes hidden sidechains).

## macOS blocks it the first time

Apple has not checked (notarized) this free plug-in. If a warning appears, click **Done**, then **Allow Anyway** (or **Open Anyway**) under System Settings → Privacy & Security, or run `sudo xattr -dr com.apple.quarantine <path to PDCFixer.vst3 or .component>`. A copy you build yourself with the install script is not blocked.

## Privacy

PDCFIX runs only on your computer. It needs no internet connection to run, collects nothing about you and sends nothing to anyone.

### Reading your saved set (off by default)

Some of the fixes can use things that Live doesn't show to scripts, but writes into the set file (`.als`). **`READ .ALS` is off (unticked) by default**, so your `.als` is never opened unless you tick it in `PDCFixer Control` (at the right end of the `LOG` bar). When enabled, the Remote Script reads the `.als` of the set that is open: after you open or save it, and during `PING ALL`. No other file of yours is opened.

- **It never changes the file.** It is opened for reading only.
- **Nothing leaves your computer.** What is found is used to set the delays, and is forgotten when Live is closed or another set is opened. The delays, and which track a sidechain listens to, are kept in the listeners' own settings in your set.
- **Your clips are skipped.** The part of the file with the notes and audio clips is passed over, and the rest is only searched for what the table below lists. Your samples and other files are never opened.
- **Opt-in (`READ .ALS`):** unticked by default. Tick or untick `READ .ALS` in `PDCFixer Control` at any time — your choice persists across sets and restarts, and while unticked the file is never touched. Hover over the box to read what it does.

| What is read | What for | With `READ .ALS` off |
|---|---|---|
| Sidechain source of each plug-in | Lines up hidden sidechains right after a set is opened | `PING ALL` finds most of them with its silent test |
| Where inside a rack a sidechain listens | Puts the delay in the right chain | Goes by the names Live shows; chains with the same name can't be told apart |
| Automation of filters, switches and macros | `PING ALL` measures where the effects are open | `PING ALL` moves the playhead through the stopped song to find that place, and puts it back |
| Track Delays, pre-fader sends | Exact `NULL` / `DIFF` | `NULL` / `DIFF` treat them as 0 and post-fader |
| Sends that are switched off | Knows which returns wait for each other | Every send between returns that is turned up counts as on |

The code is short: [`setfile.py`](Remote_Script/PDCFixer/setfile.py) reads the file, [`settings.py`](Remote_Script/PDCFixer/settings.py) holds your choice, and nothing else may open it. A test checks that the file is never opened while the box is off.

### Small files it writes

The plug-in and the Remote Script talk through small files (track names, delays, mixer levels) in `~/Library/Caches/PDCFixer` (Windows: `%LOCALAPPDATA%\PDCFixer`), and the script writes status lines to Live's log. If you change `READ .ALS`, your choice is kept in `~/Library/Application Support/PDCFixer/settings.json` (Windows: `%APPDATA%\PDCFixer\settings.json`).

## How the Fix Works

Ableton Live compensates track *outputs* using only each plug-in's *declared* latency. That leaves three real timing errors Live does not fix:

1. **Unreported / misreported plug-in latency** — Live trusts `getLatencySamples()` blindly; hidden DSP/oversampling/lookahead latency stays late and smears bus phase.
   - **Fix (`PING ALL`)**: Every track's `Chain Start` sends a 512-sample broadband MLS burst (`-12 dBFS` flat spectrum) to `Chain End`. Zero-allocation regularized GCC-PHAT (`ping_correlator.h`) finds the exact integer sample lag through linear-phase pre-ringing, saturators, polarity-inverted chains, and quiet `-30 dB` paths, while a 4-band dispersion check (`120 Hz–14 kHz`) still compensates the bulk passband latency on minimum-phase/IIR chains and highlights the specific lagging frequency range (`VAR`) in `LOG`. Clicking `VAR` turns on **`Phase Fix`** for that track: the track is measured twice, and the measured phase becomes one short all-pass FIR (`phase_align.h`) that gives every frequency the same delay at an unchanged level (no crossover notches). It adds the latency shown before you click (typically 2–10 ms, reported to Live), is saved with the set, and is refused on chains that keep moving (phaser, chorus) or are too distorted to measure. An EQ's or filter's own phase shift is straightened too, so use it where phase against other tracks matters. Unreported latency (`measured − declared`) is reported to Live from the UI thread with settle/cooldown hysteresis so playback never glitches. Return tracks and time-based chains (delays/reverbs) keep Live's `LOM` latency.
   - **Long hidden latency (`LONG`)**: up to 2048 samples are fixed by themselves. Something that arrives later could also be an echo or a 100% wet delay, so it is only shown, in orange, with its length. Click **`LONG`** if it is real latency (a linear-phase EQ in a large FFT mode, for example) and it is fixed, up to 32768 samples (0.74 s at 44.1 kHz). Click again to undo. It is saved with the set, a longer arrival than the one you confirmed is asked about again, and it is forgotten when a later `PING ALL` finds the latency gone.
   - **Effects that automation switches on and off**: latency a plug-in hides is gone while it is off, so the track would play early. `PING ALL` measures each on/off combination in the song (up to four), reports the longest to Live, and the `Chain End` holds the track back by the difference while a shorter one is active (a 5 ms crossfade, up to about 0.1 s after the switch). The results are saved with the set. Switched an effect by hand? Run `PING ALL` again. Tracks with `Phase Fix` on are not covered.
2. **Uncompensated sidechains & tempo-synced duckers** — Live does not align a sidechain key with the main input of the device it feeds, and feeds plug-ins a song-position clock that ignores upstream track latency (so LFOTool, ShaperBox, Kickstart, VolumeShaper, or synced Auto Pan/Filter fire early by their upstream latency).
   - **Fix (Latency-Graph Solver + Sidechain Probe)**: The Remote Script models the full set (tracks, groups, returns/sends, monitored inputs, rack chains, `Audio To → device` routes) and solves exact integer sample pads every 2 s (even with the UI closed):
     - A **Sync Point** listener right before a sidechained/tempo-synced device delays the main input when the key is later, and in **`MAX LATENCY`** rounds upstream latency up to an exact whole bar (following live tempo/time-signature changes; Master stays in Min Latency).
     - The key track's **Chain End** delays `Post FX` / `Post Mixer` keys when the main signal is later.
     - **Parallel Sidechain Probe**: For VST/AU plug-ins whose sidechain key is picked in Live's hidden sidechain panel (Pro-C 3, Trackspacer, kHs Compactor), `PING ALL` runs a muted constant-weight coded burst probe (`1` warm-up + `6` coded + `1` control round for 12 tracks) to identify each hidden key automatically and persist it via `Listener ID` / `Probe Key`.
     - **Routing from the saved set** (opt-in, [off by default](#reading-your-saved-set-off-by-default)): when `READ .ALS` is ticked, right after a set is opened or saved the script reads its `.als` (read-only) for what Live doesn't show to scripts: the sidechain source of every plug-in, the exact chain inside nested racks a sidechain listens at, Track Delays and pre-fader sends. So hidden sidechains are lined up without a `PING ALL`; one you change later is found by `PING ALL` or the next save.
     - **Inside racks**: populated chains inside an Instrument Rack or Drum Rack that have post-instrument devices that can hide latency (plug-ins, Max for Live, External Audio Effect, or `Shifter`) get their own `Chain Start` + `Chain End` pair (when `ADD PRE-FX LISTENERS` is on), while empty pads and stock-only drum kits are left alone. `PING ALL` measures each chain's hidden latency and Live lines the chains up with each other as well as with the rest of the set (`NULL` is marked `~`). A key tapped in a rack chain (the kick of a Drum Rack) gets a listener at the end of that chain, which delays only what the sidechain hears. Compressors in parallel chains of a rack each get their own `Sync Point`.
     - *Not fixable (warned, with the number of samples)*: `Pre FX` keys of a track that nothing plays into, a ducker behind latency on a return or the Main (Live makes those wait for the key's track too), a key from a return when there is latency behind the ducker or on the return, and feedback loops.
3. **Live `NULL` Monitor & Matched `DIFF` Spectrum** — Both run on the **same audio pass** (zero bypass, zero loop capture, so free-running synths/LFOs cancel to exact `0.0f` / `-inf dB`).
   - Every `Chain End` fixing unreported latency writes its 2×2 stereo-weighted residual (`M · (x(t) − x(t − unreported))`, tracking volume, stereo/split pan, mute/solo, groups, and A/B crossfader live via LOM listeners) into `PdcHub`'s lock-free 131072-frame timeline, shifted ahead by the exact PDC delay (`nullDelay`) Live adds between that track and Master.
   - `PDCFixer Control` drains the timeline on Master: **`NULL`** auditions that exact residual (64-sample click-free fade), and **`DIFF`** feeds both the live mix (`FIXED`) and the residual (`NULL`) into its 4096-pt analyzer so `ORIG = FIXED − NULL` and the orange **`DIFF`** curve matches what you hear in **`NULL`** bin-for-bin.

> **Known gaps & planned edge-case fixes** (non-linear send/return mixes, effects on groups in `NULL`, hidden latency above 32768 samples): see **[`ROADMAP.md`](ROADMAP.md)**.

## Codebase Layout

```text
VST3_Plugin/
  src/
    pdc_entry.cpp         VST3 factory (HL-Plugins: Listener + Control)
    core/                 pdc_hub, delay_line, ping_correlator, ping_pick, long_ping, phase_align,
                          switch_delay, sidechain_probe, ids, version
    listener/             PDCFixer Listener processor & controller
    master/               PDCFixer Control processor, controller, UI, spectrum/FFT, IPC client
    platform/             native Cocoa (macOS) & GDI+ (Windows) resizable views
  tests/{core,vst3}/      pdc_core_test & pdc_null_test (incl. simulated-host NULL/DIFF oracle)
Remote_Script/PDCFixer/   Live 11/12 Control Surface package (constants, ipc, lom, params,
                          timing, sidechain, layout, model, null_monitor, spots, setfile, routes, switches,
                          surface and its parts: server, mixer_watch, auto_insert, pinging,
                          spot_search, probe)
scripts/                  install_mac.sh, install_win.ps1, release.sh, verify_ab_export.py
web/                      the plug-in's UI as a web preview, with made-up tracks
```

## Proof & Test Methodology (Third-Party Reproducible)

### Real-World A/B Benchmark (Ableton Live 12.4.17, 35-Track Set @ 44.1 kHz)
All 32 stems of a 35-track production set (47.4 s, 112 kick hits, 6 sidechained VST3 duckers with 0.4–318 ms upstream latency) were exported twice with identical settings: **`PDCFixer ON`** vs **`BYPASS`**.

| Metric | Measured Result (`ON` vs `BYPASS`) | What It Proves |
|---|---|---|
| **Drum percussion chain** (`Chorus → EQ → Inflator → LFO → Limiter → Pro-Q 4` + drum bus) | **−78 smp (−1.77 ms)** compensated (`77 + 1` smp unreported) | Live missed 78 smp; `PING ALL` pulled transients **1.74 ms tighter** to kick and **1.50 ms tighter** to snare. |
| **Guitar / amp chains** (`UADx LA-2A → Showtime 64 → Saturn 2 → Pro-L 2 → Pro-Q 4`) | **−13 smp (−0.29 ms)** compensated | Live missed 13 smp of chain latency; `PING ALL` aligned tracks and parent groups. |
| **Snare & drum bus chains** | **−1 to −2 smp** compensated | Sub-millisecond bus reporting drift corrected automatically. |
| **6 hidden-panel VST3 sidechains** (`kHs Compactor` / `Pro-C 3`, 112 kick hits) | **0.0 ms envelope lag** (`corr = 0.996–0.9997`), identical −3 dB dip onset | Parallel probe discovered all 6 hidden keys with zero sidechain damage. |
| **Full spectrum (`20 Hz – 20 kHz`, 31 1/3-oct bands)** | **≤ ±0.1 dB**; unpadded tracks shift **0 smp** and null to **−106 to −186 dB** | Zero tonal coloration, zero phase shift (`0.0f` / `0.0 rad` in `pdc_null_test`). |

### Five-Layer Verification Protocol

**[`docs/TESTING.md`](docs/TESTING.md) explains every test**: what it does, what it proves and what it can't, how Live's own timing was measured, and which test signals `PING ALL` sends (you don't hear them: every `Chain End` stays silent until the effects have rung out).

Run Layers 1, 2, and 4 together via CTest:
```bash
cmake -S VST3_Plugin -B VST3_Plugin/build-mac -DCMAKE_BUILD_TYPE=Release
cmake --build VST3_Plugin/build-mac --target PDCFixer pdc_core_test pdc_null_test
ctest --test-dir VST3_Plugin/build-mac -j4 --output-on-failure
```

1. **Core DSP, Hub & Probe Unit Tests (`pdc_core_test` — `VST3_Plugin/tests/core/test_core.cpp`)**
   - Checks sample-accurate `StereoDelayLine`, closest-bar wrap math (`computeClosestBarDelay`), lock-free `PdcHub`, `PingCorrelator` (GCC-PHAT on pure delay, linear-phase FIR, heavy saturator + polarity invert, frequency-dependent 16-stage all-pass bulk lag + dispersion check), the `Phase Fix` filter (residual below -30 dB against the dry signal, noise refused), `PingPick`, and `SidechainProbe`.
2. **Host-Level VST3 & Simulated-Host NULL/DIFF Oracle (`pdc_null_test` — `VST3_Plugin/tests/vst3/`)**
   - Instantiates compiled VST3 processors and controllers directly through the Steinberg SDK host: `0.0f` bit-exact null and `0.0 rad` phase shift across passthrough/BYPASS/Master, Sync Point bar-wrap live tempo tracking, UI-thread `restartComponent(kLatencyChanged)` with burst-coalescing & playback-cooldown hysteresis, end-to-end MLS GCC-PHAT ping, v1–v6 state migration, probe audio/muting, collapsible/scaled UI & version checks, and the **independent simulated-host NULL/DIFF oracle** (`test_null_oracle.cpp`) verifying sample-exact residuals (`< 5e-7`) across randomized callback sizes (`1` to `20000` samples), mixed latencies, 2×2 stereo/split pan, live `gains.json` fast-path updates, rapid toggling, oversized-block recovery, and `ORIG = FIXED − NULL` spectrum ring alignment.
3. **Official Steinberg VST3 Validator (94 Spec Checks)**
   ```bash
   ./VST3_Plugin/build-mac/bin/Release/validator VST3_Plugin/build-mac/VST3/Release/PDCFixer.vst3
   ```
   - Validates bus arrangements, parameter normalization/string round-trips, thread safety, silence flags, state persistence, and view lifecycle for both plugins.
4. **Remote Script Solver, Probe, Mixer & Null-Delay Suite (`Remote_Script/tests/`, one file per topic)**
   ```bash
   python3 -B -m unittest discover -s Remote_Script/tests
   python3 -B Remote_Script/tests/test_solver.py    # or a single topic
   ```
   - Tests the integer pad solver across groups, racks, returns/sends, monitored inputs, `Audio To` routes, feedback rejection, `MAX LATENCY` scoping, constant-weight probe coding/decoding/re-testing/Cue-solo/Ext-Out safety, `nullDelay` calculation, listener version upgrades, portless IPC, and where `PING ALL` measures automated tracks (reading the saved `.als`, and the fallback when it is out of date), and hidden latency of effects that automation switches.
   - `test_wiring.py` checks 400 random sets (groups, returns, racks in racks, every kind of tap) against an independent stand-in for Live's delay compensation: every sidechain is sample-exact or warned about with the right number.
5. **End-to-End Ableton Live A/B Export Verifier ([`scripts/verify_ab_export.py`](scripts/verify_ab_export.py))**
   - Export a 16–32 bar section of **All Individual Tracks** (24-bit WAV, Normalize Off, No Dither) twice: once **`ON`** (`ab/on/`) and once **`BYPASS`** (`ab/bypass/`).
   ```bash
   pip install numpy scipy soundfile
   python3 scripts/verify_ab_export.py --self-test
   python3 scripts/verify_ab_export.py ab/on ab/bypass --key kick --ducked bass synth piano group
   python3 scripts/verify_ab_export.py --pair recorded.wav export.wav freeze.wav
   ```
   - Uses FFT GCC-PHAT cross-correlation (sample-accurate lag + lag-aligned null residual), Hilbert-envelope median gain-reduction curves (`0.5 ms` dip onset timing), 31-band ISO 1/3-octave Welch PSD (`20 Hz–20 kHz`), and `< 120 Hz` zero-phase Butterworth RMS/peak checks. Lock free-running synth oscillator phase (`PHASE RAND = 0%`) when nulling bass stems.

## Contributing and Making Your Own Version

Fork it. Fixes and ideas are welcome as pull requests **to the `develop` branch**: `main` holds the released version, `develop` the next one. [`CONTRIBUTING.md`](CONTRIBUTING.md) has the steps, and [`ROADMAP.md`](ROADMAP.md) starts with a list of what is still open.

You can also publish your own version. The [Apache License 2.0](LICENSE) asks you to:
- keep the `LICENSE` file, and the credit in [`NOTICE`](NOTICE): PDCFIX by Harel Lesnick (HL-Plugins), with a link to this project;
- say which files you changed.

Pull requests are accepted under the same license. Versions up to 0.3.2 were released under the MIT License.
