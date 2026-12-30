# Changelog

## v0.4.4 (2026-12-29)

### Fixes from a last bug check
- The web preview of the window centres again after `CHANNELS` or `DIFF` closes or opens it, and on a phone it starts with both closed so it can be read.
- `STOP` followed by a new `PING ALL` no longer lets steps of the stopped run carry on beside the new one, and a ping trigger is not left switched on.
- Deleting a track or device while `PING ALL` or the sidechain probe runs ends it with a message instead of leaving the script busy.
- A second `PING ALL` stops following automated effect switches first, so it measures the chain as it is. Falling back to stepping through the song keeps what was already measured.
- A grouped track set to `Sends Only`, `Ext. Out` or a sidechain input is no longer counted as part of its group.
- A renamed Main track no longer disables the sidechain probe or marks `NULL` approximate.
- A sidechain read from the saved set whose key track was deleted since no longer breaks every scan.
- A listener that can't be moved into its rack chain during an upgrade no longer takes the old listener with it.
- A request sent while the script reads the previous one is no longer lost.
- Confirming `LONG` on one track unwraps every bar-long Sync Point first, like a full `PING ALL`.
- Listener: the declared latency is fixed for the length of a ping, so a change during it can't stall it.
- Control: a mono output keeps the left channel.
- The sidechain probe looks inside Audio Effect Racks and finds the plug-in that is keyed there.
- The 127-track limit is gone: up to 4095 tracks and rack chains have their own channel. Should a set ever have more, the rest are not measured, are left out of `NULL`, and `LOG` says so.
- A second `PING ALL` leaves the latency reported to Live as it was until the new result is there.
- Control: the spectrum and meters drop a frame the audio thread overtook instead of showing torn data.

### README picture
- `docs/plugin_ui.png` shows the current Control window (no `VAR` row any more).

### Hidden latency inside instrument and drum racks (P2-2)
- Chains inside an Instrument Rack or Drum Rack that have a sound loaded and post-instrument devices that can hide latency (VST/AU plug-ins, Max for Live devices, External Audio Effect, or `Shifter`) could hide latency that no track-level ping reaches. With `ADD PRE-FX LISTENERS` on, `AUTO ADD LISTENERS` now puts a `Chain Start` right after the chain's instrument and a `Chain End` at the end of the chain, on its own channel. Empty pads / racks, stock-only pads, reverb / delay chains and rack return chains are left alone.
- Bare 0-effect audio tracks need no listeners (unless they key a sidechain, feed a `Pre FX`-tapped bus, or an unresolved hidden sidechain still needs probing when `READ .ALS` is off or the set isn't saved yet), and tracks with 0 post-instrument / track effects skip `Chain Start`.
- The chain's `Chain End` reports what it measured to Live, so Live lines the chains of the rack up with each other as well as with the rest of the set. Tapped-chain sidechains, `Sync Points`, automated filters, effects switched by automation, `LONG` and the hidden-sidechain probe all work inside those chains too.
- Rack-chain `Chain Ends` never write to the `NULL` / `DIFF` timeline; tracks with hidden latency inside a rack are marked approximate (`~`).

### Hidden latency above 2048 samples (P2-1)
- A track that arrives more than 2048 samples later than Live knows was ignored. Now `PING ALL` keeps listening, up to 32768 samples, and the track shows an orange `LONG` with the length. Click it if it is real latency (a linear-phase EQ, for example) and not an echo: the track is measured again and fixed. Click the blue `LONG` to undo. Nothing this long is ever applied without that click.
- The choice is saved with the set. A longer arrival than the confirmed one is asked about again, and the choice is forgotten when a later `PING ALL` finds the latency gone.
- `NULL` / `DIFF` and effects switched by automation work with the longer delays. The `NULL` timeline is twice as long; the extra buffers in a listener are only made for a track that needs them.
- A ping that gets no answer now takes up to about 0.7 s longer (at 44.1 kHz).
- Listeners from older sets don't have the new parameter: `AUTO ADD LISTENERS` upgrades them.

### `READ .ALS`: opt-in reading of your saved set (off by default)
- Some fixes can read the saved set (`.als`) for what Live doesn't show to scripts: sidechain sources, automation, Track Delays and sends. The Privacy notes now explain this clearly, in the README, the install notes and in `PDCFixer Control` itself (hover over the box).
- The new checkbox `READ .ALS` at the right end of the `LOG` bar is **off (unticked) by default**. While off, the `.als` is never opened, nor its date looked at, in any set and after a restart. The fixes still work without it: `PING ALL` finds hidden sidechains with its silent test and looks for the open place of a filter by moving the playhead. Tick `READ .ALS` to opt in; untick it at any time to forget what was read.
- As before, the file is never changed and nothing leaves the computer.

### Pure transparent PDC (`Phase Fix` / `VAR` moved out)
- Removed `Phase Fix` (`phase_align.h` FIR phase linearizer) and the `VAR` / `FIX` badges so `PDCFixer` stays 100% bit-exact transparent (pure integer PDC only — never altering filter phase or adding pre-ringing to user EQs/filters). Cepstral filter-phase removal stays in `PingCorrelator` so complex IIR/FIR filters still measure their exact integer latency. Legacy v6 sets saved with `Phase Fix` load cleanly without errors.

### Engineering (P2-3)
- The Remote Script tests are one file per topic (`Remote_Script/tests/test_*.py`) on a shared stand-in for Live (`live_mock.py`). `ctest` runs every file as its own test, so `ctest -j4` runs them side by side.
- The Audio Unit also builds with the Xcode generator (it looked for the VST3 under the wrong name). CI builds it that way and checks the finished component.
- `scripts/verify_ab_export.py --pair` compares recorded playback with an exported or frozen file sample by sample (P1-1).

## v0.4.3 (2026-12-29)

### Effects switched by automation keep their track in time (V-4)
- Latency that a plug-in hides from Live is gone while the plug-in is switched off, so its track played early whenever automation turned it off. `PING ALL` now measures such a track in each on/off combination that occurs in the song (up to four). The longest one is reported to Live, and while a shorter one is active the `Chain End` holds the track back by the difference.
- The change is a 5 ms crossfade, at most about 0.1 s after the switch, and the latency reported to Live stays the same, so playback isn't interrupted. `NULL` / `DIFF` take it into account.
- The measurements are saved with the set. They are dropped when the track's chain or latency changes, until the next `PING ALL`. A ping that found nothing no longer counts as "no latency".
- Not covered: effects you switch by hand (run `PING ALL` again) and tracks with `Phase Fix` on.
- Listeners from older sets don't have the new parameter: `AUTO ADD LISTENERS` upgrades them.

### The whole wiring of the set is followed
- Right after a set is opened or saved, the script reads its `.als` (read-only) for the wiring that Live doesn't show to scripts:
  - the sidechain source of every plug-in (and of Glue, Gate, Multiband Dynamics and Auto Filter), so `AUTO ADD LISTENERS` puts a `Sync Point` in front of any keyed plug-in and lines it up without a `PING ALL`;
  - the exact chain a sidechain listens at inside nested racks, also when several chains have the same name;
  - Track Delays and pre-fader sends, for `NULL` / `DIFF`.
- Tracks on monitoring `Auto` that are armed count as playing their `Audio From` input.

### Compressors behind hidden latency duck in time
- When a plug-in with hidden latency sat in front of a compressor keyed from another track, the compressor ducked too early by that latency: only the whole chain was measured. `Sync Points` now measure the ping as well, so the key (or the track) is delayed by the right amount, and tempo-synced effects snap to the right place in the bar.
- While automation has such a plug-in switched off, the track is held back at the first `Sync Point` behind it, so the compressor stays in time then too.

### Sidechains line up wherever they are wired
- The latency model now follows Live's own rules, measured sample by sample in Live 12.4:
  - returns and the Main start as late as the slowest track of the whole set, also when it doesn't send there. Compressors on returns were off when a slower track didn't send to them;
  - a return waits for every return with an enabled send to it. A disabled one (Live's default between returns) plays nothing even with its knob up; the saved set tells which is which;
  - `Pre FX` on a track or chain with an instrument is heard behind the instrument, with its latency.
- **Keys from inside a rack** (the kick of a Drum Rack): `AUTO ADD LISTENERS` puts a listener at the end of the chain the sidechain listens at. It delays only that chain, so such a key can now be lined up like any other.
- **Compressors inside racks**: when one delay in front of the rack can't serve all of them, each gets its own `Sync Point` in its chain, also inside instrument and drum racks. Behind a plug-in it also measures that plug-in's hidden latency.
- A key from another chain of the same rack or track (the kick of a kit ducking its bass) is lined up instead of being refused as feedback.
- `Pre FX` of a group or bus is lined up by delaying a track that plays into it.
- A compressor keyed from a return, or on a return behind latency, no longer makes the delays grow. It gets the closest delay possible and a warning with the samples that remain and what to do about them.

### `PING ALL` is silent to the end
- The test signals themselves were muted, but each `Chain End` opened again the moment they stopped, so what still rang in a reverb, a delay or a resonant filter could come out loudly, the lows longest. Now every `Chain End` stays silent until its chain has rung out (at most 10 s, at once when you press play).
- When `PING ALL` stopped playback, it starts again 2 s after the last measurement.
- [`docs/TESTING.md`](docs/TESTING.md) explains every test, the test signals and how Live's own timing was measured.

### `PING ALL` measures at the right moment
- Live hands a plug-in its parameters later by all the latency in front of it. With `MAX LATENCY` on, a ping behind a `Sync Point` that waits for whole bars (and every ping on the Main) started seconds late, when the next track was already being measured or the playhead was elsewhere. Nothing waits for a bar any more while `PING ALL` and the sidechain probe measure; the wait is set again right after.
- `PING ALL` now waits for each result to arrive instead of a fixed time: usually shorter, and longer where a chain needs it.
- Each on/off combination of a switched effect is measured until two pings in a row agree.

## v0.4.2 (2026-12-29)

### Phase Fix: align every frequency of a `VAR` track (P1-4)
- Click `VAR` in the track list: the track is measured twice and an all-pass filter built from its measured phase gives every frequency the same delay, without changing the level or adding crossover notches. The row turns to a blue `FIX`; click it to undo.
- The extra latency is shown before you click, reported to Live, counted in sidechain alignment, and included in `NULL` / `DIFF`. The setting and the filter are saved with the set.
- The filter is sized on what is audible in the chain: noise in the range a high-pass or band-pass removed no longer makes it longer than needed, different on every ping, or refused as "keeps moving".
- Chains that keep moving (phaser, chorus) or are too distorted to measure are refused with a reason; their bulk latency stays fixed.
- Not offered on the Main (it has nothing to line up with, and would delay the whole set). A track whose effects are automated gets a warning: the filter only fits the setting it was measured at.
- The badge shows `...` while a clicked track is measured, and a dim `FIX` when Phase Fix is on with nothing to correct. Hovering `PING~` / `FIX~` explains the `~`.
- Listeners from sets saved before v0.4.2 don't have the new parameter: `AUTO ADD LISTENERS` upgrades them.

### More fixes
- **Filters no longer count as latency**: `PING ALL` took the phase shift of a closed low-pass or an EQ for real delay (a 90 Hz Auto Filter read 117 smp), so an automated filter gave a different result on every ping and put the track early once it opened. The ping now removes the phase that belongs to the chain's level curve when that explains the measurement better; linear-phase filters and real plug-in delay read as before.
- **Automated tracks are pinged where their effects are open**: a ping can't get through a low-pass that automation has closed (below about 60 Hz it could read wrong). `PING ALL` now reads the automation lines from the saved `.als` (read-only), finds where each track's automated filters and levels are most open, jumps there for the ping, and puts the playhead and start marker back. If the set was never saved, or Live's values don't match the file at the playhead or at the spot, it steps the stopped playhead through the arrangement instead. An effect that is switched by automation is measured in the state it has for most of the song. Tracks without automation, or already open where you are, are pinged in place; so is Phase Fix, which fits the setting at the playhead. Places where `Bypass` is automated on are skipped.
- **Effects are woken before a ping**: Live suspends silent effects, and a gain or LFO then glides to its place on the first samples it hears, which bent the measurement. `Chain Start` now sends 50 ms of noise at -90 dBFS first (the outputs are muted while pinging).
- **Auto Pan-Tremolo (Live 12.2+)**: its new `LFO Mode` (synced, triplet, dotted, 16th) is recognised, so `MAX LATENCY` aligns it like the older Auto Pan.
- **Long LFO cycles (V-1)**: `MAX LATENCY` snaps a synced device to 2 or 4 bars when Live shows that its cycle is that long and the delay buffer can hold it; otherwise to one bar, now with a warning.
- **Control window closed (V-2)**: automating `Bypass` / `Delay Mode`, or opening a set, reaches the Remote Script without opening the window.
- **Two Controls (V-3)**: a second `PDCFixer Control` passes audio through untouched instead of eating half of the `NULL` / `DIFF` signal, takes over if the first is removed or switched off, and is warned about.
- **Analyzer (V-3)**: a sample-rate change can't show a frame that is half old, half new audio.

### Tests
- `pdc_core_test` compiled all of its checks out in Release and sanitizer builds (`NDEBUG`), so it always passed. The checks now run everywhere; two of them were out of date and are corrected (no plug-in bug behind either).

## v0.4.1 (2026-12-29)

### Bug fixes from a full code review
- **Ping results**: each Chain End now keeps its own measurement, so adding, deleting or moving tracks can't hand one track another's result; a restored set no longer applies a ping to a chain that has since changed; a ping can no longer mute every track for good when its End is missing or switched off; the capture window holds a whole probe at the largest plausible latency; a second `PING ALL` is ignored while one runs.
- **Routing**: tracks sent `Audio To` another track's input now count towards that bus (latency, `NULL` mix, group-FX flag); send residuals use the sending track's delay (they were early); two tracks that sidechain each other are warned about instead of growing their pads.
- **Sidechains and duckers**: keyed compressors and racks named "Sidechain" or "Duck" are no longer treated as tempo-synced; synced Auto Pan's `LFO Type` switch is recognised; more tempo-synced plug-ins; MIDI effects are skipped; rack-chain taps are no longer counted as fixable; `PING ALL` re-tests previously found keys (a new answer replaces the old one) and probes even when nothing can be pinged.
- **Safety**: the sidechain probe stays silent on any track that reaches `Ext. Out` through a group, bus or send.
- **Reverbs and delays**: more third-party names (Valhalla, plates, chambers, springs, Lexicon, EMT) keep Live's own latency instead of being pinged.
- **MAX LATENCY**: a bar wrap that doesn't fit the delay buffer is skipped with a warning (it used to apply a partial bar, which lines up with nothing).
- **Stability**: fixed a deleted track stalling the Remote Script, live `NULL` glitching on every Control refresh, older `resp.json` gains overwriting fader moves, a delay-buffer allocation race, a click when a delay drops to zero, and crashes on empty audio buses.
- **Display and install**: RMS / True Peak cover the whole refresh interval at 96/192 kHz; bold text can't vanish on Windows without a bold font; `install_mac.sh --au` finds the Audio Unit and keeps the installed copy if the build is missing.

### New since v0.4.0
- **`MIN LATENCY` / `MAX LATENCY`, Full Unwrapped `LOG` Messages & Larger Default UI (`pdc_master_ui.*`, `pdc_master_controller.cpp`, `pdc_controller.cpp`, `pdc_ids.h`, `surface.py`, `model.py`)**:
  - Renamed `LOCK TO PLAYHEAD` and `SNAP TO BAR` to `MIN LATENCY` and `MAX LATENCY` (keeping parameter IDs and state values backwards-compatible) and added `LOG` hover explanations for both mode buttons.
  - Added word-wrapped multi-line rendering in the `LOG` box (`wrapLogText`) so full status messages, warnings, and mode explanations display completely without trailing `...` truncation.
  - Increased the default `PDCFixer Control` window scale to `1.5×` (`792 × 258` default, `1104 × 258` with `DIFF` open; still resizable down to `1×` or up to `3×`).
- **Calibrated `DIFF` Spectrum & `RMS / TP / LUFS` Selector (`pdc_fft.h`, `pdc_master_spectrum.h`, `pdc_master_ui.*`, `pdc_master_processor.*`, `pdc_master_controller.cpp`, `pdc_ids.h`)**:
  - Removed the arbitrary `+4.5 dB/oct` tilt in favor of calibrated `RMS` (`-3.01 dB` for a `0 dBFS` sine), `TP` (ITU-R BS.1770 4× oversampled True Peak `dBTP`), and `LUFS` (BS.1770-4 K-weighted 400 ms Momentary `LUFS` & K-weighted spectrum) modes with **`METERING MODE`** (`RMS | TP | LUFS`) and `ORIG / FIXED / DIFF` controls aligned to the inner FFT plot frame, `+12 dB` over-0 dB spectrum headroom (meters up to `+24 dB`), and a live color-coded readout in the bottom-left corner of the FFT frame tracking `FIXED`, `DIFF` (when `DIFF` / `NULL` is selected or clicked), or `ORIG` (when `BYPASS` is on or `FIXED == ORIG`), persisted in Master state v2.
- **Low-latency buffer detection & notice (`pdc_master_spectrum.h`, `pdc_master_processor.*`, `pdc_master_ui.*`)**:
  - `PdcMasterProcessor` tracks the rolling max audio block size (immune to occasional loop-wrap split blocks) and `MasterUiController` displays a buffer-size notice in the `LOG` header (`Use 256-512+ smp buffer` / `Buf: N smp (256+ OK)`), turning bright orange (`LOW BUF N smp! Use 256-512+` + status warning) whenever the host buffer is below `256` samples.
- **Auto-ping & sidechain probe after `AUTO ADD LISTENERS` (`surface.py`, `sidechain.py`, `pdc_master_ui.h`, `pdc_master_processor.h`, `pdc_master_controller.cpp`)**:
  - `ADD PRE-FX LISTENERS` now defaults to `ON` so `Chain Start` listeners are inserted out of the box, and `AUTO ADD LISTENERS` automatically launches `PING ALL LISTENERS` (latency ping + parallel hidden-sidechain probe + `Sync Point` insertion) once all listeners finish loading.
- **Roadmap items**:
  - **P0-5 (Host-skipped blocks)**: `PdcFixerProcessor` monitors `ProcessContext::continousTimeSamples` (`kContTimeValid`) and resets `unrepFilled_` on `setProcessing()` so suspended/resumed tracks never emit stale-history residuals.
  - **P0-2 & P0-3 (Sends/returns & group devices in `NULL`)**: `ChannelSlot::sendRoutes_` adds linear return send residuals at each return's `nullDelay` (supporting `Sends Only`); non-linear/time-based sends and non-transparent group FX flag affected rows with an orange `~` badge and warning; Return-to-audio loops with active sends are detected and warned about.
  - **P1-3 (Delay Compensation & External devices)**: Warns when Live's `delay_compensation` is off or 0-latency External Instrument/Audio Effect devices lack ping coverage.
  - **P1-4 (`VAR` bulk PDC + dispersed frequency range display)**: `PingCorrelator` enforces at least `28` bins per sub-band (with main-lobe-aware PSR guards and dynamic Hz bounds across `22.05–384 kHz`) and compensates the earliest passband bulk latency instead of discarding `VAR` chains to LOM, while showing the exact lagging frequency range and sample offset in `LOG` (and on row hover).
  - **P2-3 (Oracle seeds & sanitizer CI)**: Added randomized multi-seed latency/gain oracle sweeps to `test_null_oracle.cpp` and an ASan/UBSan + TSan job to `.github/workflows/build.yml`.

## v0.4.0 (2026-12-27)
- **Audio Unit (macOS)**: `PDCFixer.component` with both `PDCFixer Listener` and `PDCFixer Control`, built from the same code through Steinberg's VST3-to-AU wrapper (`VST3_Plugin/cmake/PDCFixerAU.cmake`). Included in the disk image; `scripts/install_mac.sh --au` installs it from source.
- **License**: now Apache-2.0 with a `NOTICE` credit file (versions up to 0.3.2 were MIT).
- **Broadband MLS + GCC-PHAT Ping & Frequency-Dependent Latency Detection (P1-4 — `ping_correlator.h`, `pdc_processor.*`, `pdc_hub.*`, `pdc_master_ui.cpp`)**:
  - Upgraded `PING ALL` from a single 1-sample spike to a deterministic 512-sample maximal-length sequence (`-12 dBFS` RMS/peak, 0 dB crest factor so limiters stay linear and gates open reliably) analyzed with zero-allocation regularized GCC-PHAT (`4096`-pt FFT) on `Chain End`.
  - Measures exact integer latency across linear-phase FIR pre-ringing, saturators, polarity-inverted chains, and quiet `-30 dB` paths (with automatic `PingPick` fallback for legacy/synthetic spikes).
  - Split-band dispersion check (`120–1200 Hz` vs `2–14 kHz`) computes a `0–100%` confidence score and fails closed (keeps Live's `LOM` latency and shows an orange **`VAR`** badge in the `CHANNELS` table) on frequency-dependent minimum-phase / IIR chains (`≥ 3` smp band spread) instead of applying a wrong single-integer delay.
- **Latency-Change Hysteresis & Churn Prevention (P1-2 — `pdc_controller.*`, `pdc_hub.h`, `pdc_processor.cpp`, `Remote_Script/PDCFixer/surface.py`)**:
  - `PdcFixerController::pollLatency()` now coalesces rapid parameter bursts (`80 ms` settle window), cancels pending restarts when latency bounces back to the committed value, and enforces a `1000 ms` playback cooldown (`2000 ms` for `±1` sample jitter) so Live never glitches from repeated PDC graph rebuilds mid-playback.
  - Added `±1` sample ping readout jitter suppression between 2 s solves in the Remote Script (cleared on every fresh `PING ALL`).
- **Stereo Pan, Split-Stereo Pan & Crossfader A/B in Live `NULL` / `DIFF` (P0-1 — `null_monitor.py`, `pdc_hub.*`, `pdc_processor.cpp`, `pdc_remote_client.*`)**:
  - Upgraded per-channel null weights from scalar `mixGain` to a full 2×2 stereo matrix (`mixGainL/R`, `mixCrossLR/RL`) composing Live's mute/solo, volume fader, stereo balance pan, constant-power split-stereo pan, nested group panning, and A/B crossfader.
- **Live Mixer Listeners (P0-4 — `surface.py`, `pdc_remote_client.*`)**:
  - Attached Live LOM listeners (`volume`, `panning`, `left/right_split_stereo`, `panning_mode`, `mute`, `solo`, `crossfade_assign`, Master `crossfader`) that push a lightweight `gains.json` immediately (`~35 ms` polling) without waiting for the 2 s solve loop, and cleanly detach on `disconnect()`.
- **Tests**: Added unit and simulated-host oracle coverage for MLS GCC-PHAT (linear-phase FIR, `-30 dB` quiet saturated chains, polarity inversion, 16-stage all-pass fail-closed), latency-change burst coalescing & playback cooldown, 2×2 stereo/split-pan/crossfader nulling, live mixer listener `gains.json` push/detach, and 1-sample jitter suppression (`34` Remote Script tests + `pdc_core_test` + `pdc_null_test`).

## v0.3.3 (2026-12-27)
- **Fixed `DIFF` spectrum analyzer to match live `NULL` audio (`pdc_hub.*`, `pdc_master_spectrum.h`, `pdc_master_processor.cpp`, `pdc_master_ui.*`, `pdc_processor.cpp`)**:
  - Previously, the `DIFF` viewer synthesized `ORIG` by delaying the entire Master mix by `cachedSnap_.maxLat`, producing an artificial comb-filter spectrum that did not match what the **`NULL`** button played (and showed a huge diff even with 0 unreported latency).
  - `MasterSpectrumRing` now records both the live Master mix (`FIXED`) and the exact live `NULL` timeline residual (`NULL`) in one audio-thread pass, computing `ORIG = FIXED − NULL`. Opening the `DIFF` panel activates track residual writes (`PdcHub::nullAnalysisEnabled()`, paused automatically under `BYPASS`) without changing Master audio, so the orange `DIFF` spectrum matches the audible `NULL` residual bin-for-bin.
- **Hardened live `NULL` timeline for oversized callbacks (`pdc_processor.cpp`, `pdc_master_processor.cpp`)**:
  - Callbacks larger than `PdcHub::kMaxNullBlock` (16,384 samples, e.g. large offline bounce buffers) now mark the timeline stale instead of leaving undrained residuals behind that would resurface after wrapping around the 65,536-sample ring.
- **Rigorous simulated-host `NULL`/`DIFF` oracle test (`VST3_Plugin/tests/vst3/test_null_oracle.cpp`)**:
  - Added an independent simulated-host oracle verifying exact sample-by-sample residuals (`< 5e-7`), bit-exact passthrough, and `DIFF` ring `ORIG = FIXED − NULL` across randomized callback sizes (`1` to `20,000` samples), mixed declared/unreported latencies, fader gains, mutes, rapid `NULL`/`DIFF` toggling, and oversized-block recovery (mutation-tested).
- **Cleaned up codebase hierarchy & CI (`VST3_Plugin/`, `Remote_Script/PDCFixer/`, `CMakeLists.txt`, `scripts/`, `.github/workflows/build.yml`)**:
  - Organized `VST3_Plugin/src/` into `core/`, `listener/`, `master/`, and `platform/`, and split tests into `VST3_Plugin/tests/core/` (`pdc_core_test`) and modular `VST3_Plugin/tests/vst3/` (`pdc_null_test`), wired into CTest (`core`, `vst3`, `remote_script`) and CI.
  - Split the 2,230-line `Remote_Script/PDCFixer/__init__.py` into focused modules (`constants.py`, `ipc.py`, `lom.py`, `params.py`, `timing.py`, `sidechain.py`, `layout.py`, `model.py`, `null_monitor.py`, `surface.py`) and updated macOS/Windows installers to copy the full package.
- **Docs & Roadmap (`README.md`, `ROADMAP.md`, `AGENT.md`)**:
  - Streamlined `README.md` to roughly half length while preserving the full fix explanation, real-world A/B benchmark, and 5-layer reproducible test methodology.
  - Added `ROADMAP.md` documenting researched Ableton/VST3 PDC & NULL edge cases and a prioritized fix plan.

## v0.3.2 (2026-12-27)
- **Version label next to the credits (`pdc_master_ui.*`)**:
  - `PDCFixer Control`'s footer now shows its version (`fixed by HL  v0.3.2`). It turns orange and says what doesn't match when the Remote Script is from another install (`Remote Script v…: run the installer`) or some tracks still run listeners from an older version (`N tracks with old listeners`); those tracks show `OLD` in the `Type` column.
- **Control checks every listener's version (`pdc_ids.h`, `pdc_controller.cpp`, `pdc_processor.*`, `pdc_remote_client.*`, `Remote_Script/PDCFixer/__init__.py`)**:
  - Each listener has a new `Listener Version` parameter. It always shows the running build: the controller re-asserts it when Live restores a set, and the processor sends it back to Live on its first audio block and after any write. The Remote Script puts its own version in every response and each track's lowest listener version in its row, and the status line warns about mismatches.
  - Live restores saved plug-ins with the parameters they had when the set was saved, so a listener from before v0.3.2 has no `Listener Version`: **`AUTO ADD LISTENERS`** replaces it in place. The new listener keeps the old one's `Listener ID` and `Probe Key`, so the sidechain keys found by the probe stay aligned without probing again.
  - A listener that does report a version, but a different one, means the plug-in and the Remote Script come from different installs: the warning asks you to run the installer again rather than replacing the listener.
- **Bundle `Info.plist` and a single version source (`pdc_version.h`, `CMakeLists.txt`, `resource/Info.plist.in`, `pdc_entry.cpp`)**:
  - The VST3 SDK fills a bundle's `Info.plist` only for the Xcode generator, so Makefile/Ninja builds shipped one with no version, no identifier and the wrong package type. Non-Xcode builds now use a template with `CFBundleShortVersionString`, `com.hl-plugins.pdcfixer` and `BNDL`.
  - The version now lives only in `pdc_version.h` (`PDCFIXER_VERSION_STR`). CMake reads its `project()` version from there (it still said `0.3.0`), and the factory and both plug-in classes use it. The Remote Script's `VERSION` must match; a unit test checks that.

## v0.3.1 (2026-12-27)
- **Same-Pass Live `NULL` Monitor (`pdc_hub.*`, `pdc_processor.*`, `pdc_master_processor.cpp`, `pdc_master_ui.*`, `pdc_remote_client.*`, `Remote_Script/PDCFixer/__init__.py`)**:
  - Added a one-click **`NULL`** button next to `BYPASS` that auditions the exact live timing difference **on the same audio pass with zero bypass switching and zero loop capture**—so free-running synths, randomized oscillators, and LFOs cancel cleanly to `0.0f` (`-inf dB`). Each `Chain End` listener with unreported latency caught by `PING ALL` emits `mixGain * (in(t) - in(t - unreportedLat))` into `PdcHub`'s lock-free fixed-point timeline (addressed by `PDCFixer Control`'s own sample counter, weighted by Live's real track/group fader & mute/solo state), and `PDCFixer Control` on Master monitors it live with 64-sample click-free crossfades and an active channel/RMS diff readout.
- **Proportional UI Scaling (`pdc_master_ui.*`, `pdc_view_mac.mm`, `pdc_view_win.cpp`)**:
  - Dragging the window larger now scales the entire UI (buttons, vector fonts, triangle toggles, channels rows, scrollbar, and spectrum plot) smoothly up to `3×` via CoreGraphics `CGContextScaleCTM` on macOS and GDI+ `ScaleTransform` on Windows, preserving your current zoom scale when toggling collapsible panels and expanding the Channels/Spectrum areas into any extra non-uniform space.
- **Live `NULL`: residuals line up across tracks like the mix does (`pdc_hub.*`, `pdc_processor.*`, `pdc_master_processor.cpp`, `pdc_remote_client.*`, `Remote_Script/PDCFixer/__init__.py`)**:
  - Each track's residual used to land in the slot of its position inside the current audio block, ignoring the delay Live's PDC adds after that track, so tracks with different latencies were summed out of line. The null bus is now a 65536-sample timeline addressed by Master Control's sample counter: the Remote Script sends every channel its `nullDelay` (how long Live delays that Chain End's input before the Master, relative to the latest track) and each End writes that far ahead. The End's own pad / bar wrap cancels out (it is delayed and reported on its output).
  - A delay change, or Master Control skipping a block, marks the timeline stale and Master clears it before reading, so leftover residuals never come out misaligned (worst case: one silent block). A track that gets a second block before Master runs writes nothing rather than overwrite.
- **Ping detector: linear-phase pre-ringing no longer ends a ping early (`ping_pick.h`, `pdc_processor.*`)**:
  - A Chain End used to stop at the FIRST sample above the threshold, so a linear-phase EQ's pre-ringing (Pro-Q 4 linear phase in a `9478 smp` chain measured `7508 smp`, `1970 smp` early) hid the chain's real `+77 smp` of unreported latency. The End now keeps listening up to the declared latency `+ 2048 smp` and reports the first sample reaching half of the strongest arrival; arrivals before the declared latency count half, so pre-ringing and pre-ping tails only win when at least as loud as the impulse. A dry hit still beats a slightly louder echo, and a plug-in that over-reports its latency is still measured.
- **Live `NULL` safety fixes (`pdc_hub.*`, `pdc_processor.*`, `pdc_master_processor.*`, `pdc_master_ui.cpp`)**:
  - A `NaN` or huge residual could become a full-scale spike (`lround(NaN)`, `int32` wrap with two hot tracks): residuals are finite-checked, clamped to `±8` (`+18 dBFS`) and summed in 64-bit lock-free atomics.
  - With `PDCFixer Control` inactive or removed while `NULL` was on, tracks kept adding residuals that piled up and burst out later. Master drains its block on every callback and advances a heartbeat; tracks only write while Master keeps consuming. The UI thread no longer clears the bus while audio threads write to it.
  - After a gap in a track's input history (A/B bypass, ping, probe) the first `unreportedLat` samples were differenced against pre-gap audio (a click): a track now waits for `unreportedLat` fresh samples.
  - Leaving `NULL` cut the residual instantly (a step): the last residual sample now ramps out over the same 64 samples.
  - `BYPASS` set by automation or a preset (not the button) now also turns `NULL` off.
- **Remote Script**: a track's `NULL` weight walks every enclosing group directly (a group missing from the scan no longer skips its fader / mute), and tracks whose output never reaches the Master (`Ext. Out`, `Sends Only`) are left out. Removed unused variables.
- **Editor setup (`.clangd`, `pyrightconfig.json`, `ruff.toml`)**: clangd now reads the CMake compile database in `VST3_Plugin/build-mac` (the Steinberg SDK headers used to be unresolved, so every open C++ file showed hundreds of errors), checks the Windows-only view against the mingw-w64 headers and skips `old ver/`; basedpyright uses basic checking for Live's untyped API (Python 3.11); ruff lints for bugs only (`E4/E7/E9/F`, Python 3.7 target). Zed's clangd, basedpyright and ruff report 0 diagnostics.
- **Tests**: `pdc_null_test` 18 (ping pick: pre-ring, dry + echo, pre-ping tails, over-reported latency, zero latency), 19 (`NaN` / clamp, no pile-up without Master, history gap) and 20 (two tracks with different PDC meet at the Master; a delay change drops old residuals); `test_pdc_fixer` ping-pick cases; `test_remote_script` null delays (groups, an End's own key pad). Each new guard was mutation-checked (removing it fails its test).

## v0.3.0 (2026-12-27)
- **Collapsible UI panels (`pdc_master_ui.*`, `pdc_master_controller.cpp`)**:
  - Added collapsible **`LOG`**, **`CHANNELS`**, and **`DIFF`** panels with geometric triangle toggles (`▶ TITLE` when collapsed, `TITLE ◀` when open) that dynamically resize the plugin window (`288×148` controls-only strip up to `736×172` full view) while keeping `BYPASS` and all toggles accessible in every state.
  - Collapsed `LOG` bar keeps a compact at-a-glance `On / Miss / Max` readout on the right.
- **Interactive Channels Scrollbar & Smooth Mouse/Trackpad Scroll (`pdc_master_ui.*`, `pdc_view_mac.mm`, `pdc_view_win.cpp`)**:
  - Upgraded the `Track | Type | Latency` sidebar scrollbar (`12 px` wide with hover/drag highlights) to support click-to-jump and click-and-drag thumb scrubbing across macOS (`mouseDragged:`/`mouseUp:`) and Windows (`WM_LBUTTONUP`/`SetCapture`/`ReleaseCapture`).
  - Added smooth fractional accumulation in `onMouseWheel` so macOS trackpads (`hasPreciseScrollingDeltas`) and Windows precision touchpads scroll smoothly while discrete mouse wheels step cleanly per notch.
- **Version bump to `0.3.0`** across VST3 factory (`pdc_entry.cpp`), `CMakeLists.txt`, Remote Script bridge, and docs, plus automated UI unit test (#16 in `test_null_audio.cpp`).

## v0.2.4 (2026-12-27)
- **Sidechain probe: finds keys picked in Live's plug-in sidechain panel** (any VST/AU, e.g. Pro-C 3, kHs Compactor, Trackspacer). Live's API hides those keys and Live doesn't line them up (checked in v0.2.3), so PING ALL now finds them by listening:
  - **Listener (`sidechain_probe.h`, `pdc_processor.*`, `pdc_controller.cpp`, `pdc_ids.h`)**: new `Probe Rounds` / `Probe Code` / `Probe Result` / `Listener ID` / `Probe Key` parameters (state v5; v1–v4 sets load unchanged). During a probe a Chain Start replaces its input with −18 dBFS noise. A Chain End sends an 80 ms broadband burst (+6 dBFS RMS, so it crosses even a 0 dB threshold and gets through sidechain EQ/HPF) in its coded rounds, is silent otherwise (so the Master's End keeps the speakers quiet), and reports in which rounds its input level dipped by ≥ 3 dB (ducker) or rose by ≥ 10 dB (gate; a ducker's release recovery stays below that). Both thresholds widen on chains whose level wobbles. Rounds are 0.7 s, every listener runs them on its own sample clock, and the measuring windows tolerate start jitter of a few blocks. Real-time safe: no allocation, locks or I/O.
  - **Parallel test (`Remote_Script/PDCFixer/__init__.py`)**: every key track gets a different constant-weight code, so all keys are tested in the same rounds (12 tracks: 1 silent warm-up + 6 coded + 1 control round, ~5.6 s, instead of 12+). The warm-up round lets chains settle on the test noise and reverbs fill up before anything is measured. Results are collected on a wall-clock deadline (Live's ticks drift), and the raw codes/results are written to Live's Log.txt. Unclear chains (two keys, a missed or extra reaction) are re-tested one candidate per round; chains that also react in the silent control round (LFOs) are skipped with a warning. A dip from a key the track already uses (Live's Compressor, Audio To) isn't blamed on another plug-in. Tracks routed to Ext. Out never burst (they'd be heard), and the probe is skipped while a track is soloed in Cue mode (the bursts could reach the headphones).
  - The found key is aligned like an Audio To key, a missing Sync Point is added automatically, and the Sync Point saves the key track's Listener ID, so the result survives reloading the set. Duplicated tracks get fresh Listener IDs, and IDs Live resets on a fresh listener are re-asserted.
- **Third-party A/B verification (`scripts/verify_ab_export.py`, `README.md`)**: Added a standalone Python A/B stem verification CLI (`--self-test` ground-truth check + GCC-PHAT sample lag, aligned null test, 31-band ISO 1/3-octave spectrum `20 Hz–20 kHz`, and `0.5 ms` Hilbert-envelope sidechain dip timing), along with full 5-layer test methodology and real-world Ableton Live 12.4.17 35-track A/B benchmark results in `README.md`.
- **Tests**: probe engine simulation (two keys bursting in the same rounds, a keyed ducker reports exactly its key's code), decision rule, processor-level probe audio and v5 state round trip (`test_pdc_fixer.cpp`, `test_null_audio.cpp`). Remote Script: codes and decoding, finding a panel key and restoring it after a reload, re-testing an unclear chain, skipping an unstable chain, not blaming a dip from a known key on another plug-in, no bursts from Ext. Out tracks, skipping during a Cue-mode solo, upgrading pre-v0.2.4 listeners via AUTO ADD, and no probe without hidden keys.

## v0.2.3 (2026-12-27)
- **Track Listener Rename**: Renamed `PDCListen` to **`PDCFixer Listener`** (under vendor tag **`HL-Plugins`**, paired with **`PDCFixer Control`**) across the VST3 factory, Remote Script browser lookup, docs, and install scripts.
- **Sidechain & Ducker Alignment, rebuilt**. The previous attempt moved the End listener before the ducker, which changed nothing: in LOCK the End listener applies no delay, and SNAP only bar-shifted the track. Groups and returns were also forced out of SNAP. Replaced with an exact, general solution:
  - **Latency-graph solver (`Remote_Script/PDCFixer/__init__.py`)**: Models groups (max child output), returns (senders via sends), master, monitored inputs and rack chains. It reads each ducker's key from `input_routing_type` / `input_routing_channel` (`Pre FX` / `Post FX` / `Post Mixer` / rack-chain taps), `MaxDevice.audio_inputs`, and the source track's `Audio To → device` routing, then solves integer pads by fixed-point iteration. A **Sync Point** pads the main input when the key is later; the key track's **Chain End** pads `Post FX` / `Post Mixer` keys when the main signal is later. Unfixable `Pre FX` / rack-chain taps, feedback keys, hidden VST3 sidechains and missing listeners are reported in the status bar.
  - **Sync Point listeners**: `AUTO ADD LISTENERS` places one immediately before every external-sidechain or tempo-synced device. Layout is `[Instrument][Start] … [Sync][Ducker] … [End]`, and legacy v0.2.x layouts are migrated automatically.
  - **SNAP TO BAR, done right**: Only Sync Points before tempo-synced duckers (LFOTool, ShaperBox, Kickstart, VolumeShaper, synced Auto Pan/Filter) wrap their upstream latency to a whole bar, live with host tempo. The plug-in formula is mirrored in Python (`closest_bar_delay`) so downstream pads stay exact. Ends no longer wrap, and Master stays in Playhead Sync.
  - **Self-driven re-solve**: The Remote Script re-solves every 2 s with the last mode/bypass from `PDCFixer Control`, so pads follow edits while the Control window is closed. It stops after `REMOVE ALL LISTENERS`.
  - **VST3 (`pdc_processor.*`, `delay_line.h`, `pdc_hub.*`, `pdc_controller.cpp`, `pdc_ids.h`)**: New persisted `Position` parameter (`Chain End` / `Chain Start` / `Sync Point`, state v4). `Align Delay` is now an applied exact delay and is reported as latency. Sync Points pass audio through untouched while pings are in flight and never register as End. Delay buffers are allocated lazily by a background `DelayBufferService`, so the audio thread never allocates (0 delay is reported until the buffer is ready). Pre-v4 states drop the stale `Align Delay`. Removed the cross-track master-mode override, so each listener uses the mode the Remote Script sets.
  - **Parameter precision**: Normalized parameter writes now use a `1e-7` tolerance. The old `1e-5` silently dropped 1–2-sample changes.
  - **Stale-Ping Protection & Ping Reliability (`pdc_hub.*`, `pdc_processor.cpp`, `__init__.py`)**: `manualAtPing` / `preAtPing` snapshots, `0.05f` impulse threshold, and `PING ALL` waits scaled to chain latency.
- **Found by testing in Live 12.4.17** (Factory Pack set "Vibrations – Rain Or Shine", 5 sidechained Compressors keyed from a Drum Rack chain):
  - **Listener latency never reached Live (`pdc_processor.*`, `pdc_controller.*`, `pdc_hub.*`)**. `process()` allocated an `IMessage` and the controller called `restartComponent(kLatencyChanged)` from the audio thread. That breaks the real-time rule, and Live ignored it: Sync Points showed `Align Delay 131` but a device latency of 0. Now the audio thread only sets a lock-free `LatencyMailbox` flag. The processor hands the mailbox to its controller over `IConnectionPoint` (non-RT `connect`), and a 20 ms UI-thread `Steinberg::Timer` in the controller calls `restartComponent` on the correct thread.
  - **Live resets a freshly loaded listener**. The next load on the same track reset the previous listener's parameters to defaults, so 4 of 11 tracks lost their Start and it was re-tagged as a spare Sync Point. The Remote Script now keeps each listener's identity for the session, classifies from that, and re-writes any parameter Live resets on the next solve.
  - **`Measured Latency` was invisible to the Remote Script**. Live hides read-only plug-in parameters from the LOM, so ping results (unreported latency) were never used in the alignment. The parameter is no longer read-only, and the processor still ignores host writes to it.
  - **PING ALL measured echoes as latency**. An impulse can't tell latency from a 100%-wet delay or reverb: the Delay return "measured" 11025 smp and the Reverb return 1034 smp. Once latency reporting worked, that would have pushed the whole set ~250 ms late. Return tracks and chains with time-based effects (Live's Delay/Echo/Reverb/Hybrid Reverb/Grain & Filter Delay/Beat Repeat/Spectral Time/Looper/Align Delay, and plug-ins named like delays/reverbs) are no longer pinged (only devices between the Start and End count, so an instrument rack with reverb pads before the Start doesn't block it). They keep Live's own latency, shown as `LOM`, and their Start is set to passthrough so stale pings saved in a set are ignored. As a safety net, the plug-in and the Remote Script ignore any ping claiming more than 2048 smp of unreported latency (`kMaxPingUnreported`), and the status bar reports it.
  - **Checked: Live doesn't line up sidechain keys** (with the Drums 131 smp late, keyed from Drums Post FX). A ping between the Start and End listeners showed no main-signal delay for Live's Compressor or for FabFilter Pro-C 3 keyed in Live's plug-in sidechain panel, after a reload and after re-picking the source live. So the Sync Points are needed, and panel-picked plug-in keys (hidden from the API) keep the "use Audio To" warning. The Audio To route works for third-party plug-ins: kHs Compactor got a Sync Point of +131, and Live reports 131.
  - Return tracks auto-named by Live after their devices no longer show "PDCFixer Listener" in the table.
  - New read-only `describe` bridge command (device chains with raw listener parameters) for diagnostics, plus log lines when an insert can't find its new listener.
- **Bug fixes (PDCFixer Control / bridge)**:
  - The host sample rate is now sent with every bridge request and always tracked by the UI. Before, the ms display and bar math assumed 48 kHz unless SHOW DIFF was open.
  - UI edits now update the controller model. Before, the next host parameter change reverted toggles and the `smp`/`ms` unit.
  - Added `terminate()`, which drops the UI callback that captured the controller.
  - View attach/detach is reference counted and the resize callback is owned per view, so closing a stale editor no longer stops the bridge or the resize handling of a newer one.
  - Windows: the window class is registered with the plug-in DLL's `HINSTANCE` (not the host EXE's) and unregistered on close. GDI+ is started/stopped by the views instead of from `DllMain`.
  - JSON parser: UTF-16 surrogate pairs (emoji track names), `\b` / `\f`, rejects a bare `-`, tolerates floats/exponents, and skips mistyped values instead of desyncing.
  - IPC temp files are unique per write (several Control instances in one host), temp files are cleaned up on failure, and Windows `MoveFileExW` retries on sharing violations.
  - Spectrum: no re-analysis of an empty ring, re-analysis on resize while paused, write headroom for long visual delays, and zero-delta mouse-wheel events are ignored.
  - Scripts/CI: `build_mac.sh` fails cleanly if the bundle is missing (and no longer risks SIGPIPE under `pipefail`). `build_win.ps1` uses `-LiteralPath` and creates the per-user Fonts registry key if needed. The CI Windows step checks `$LASTEXITCODE`, and artifacts use `if-no-files-found: error`.
- **Tests**: New lazy-allocation, Sync Point, Align Delay, v3→v4 state-migration, Sync bar-wrap and UI-thread latency-notification tests (`test_pdc_fixer.cpp`, `test_null_audio.cpp`; the null test now links the controller and the SDK `HostApplication`). Also a `LiveQuirkTests` regression that reproduces the Live 12 reset. The Remote Script suite was rewritten for the solver: Post FX / Post Mixer padding, Pre FX warning, one key with many consumers, group bus + rack prefix, SNAP on synced duckers, Audio To routing, hidden sidechains, legacy migration, bypass/ping, feedback, Master in Playhead Sync, and background re-solve.

## v0.2.2 (2026-12-27)
- **`HL-Plugins` Rebrand & Renames**: Replaced `OpenSourceAudio` vendor tags with **`HL-Plugins`**, renamed the track listener VST3 to **`PDCListen`** and the Master controller VST3 to **`PDCFixer Control`**, added `"fixed by HL"` + `"HL-Plugins"` footer text along the bottom of the plugin window, and updated repository URLs to `HarelLs/ableton-pdc-fix`.
- **Legacy Cleanup & Archive (`old ver/deprecated/`)**: Archived working historical snapshots (`v0.1.4`, `v0.1.7`, `v0.1.9`, `v0.1.13`, `v0.2.1`) with per-version usage READMEs under `old ver/deprecated/`, removed obsolete root M4L/duplicate CI files, relocated `JetBrainsMono-Medium.ttf` to `VST3_Plugin/fonts/`, and stripped legacy aliases from `Remote_Script/PDCFixer/__init__.py`.

## v0.2.1 (2026-12-27)
- **Snap to Bar Analyzer Timing Fix**: Forced the Master bus `PDCFixer` listener to remain in `Playhead Sync` (`mode = 0`, 0 extra audio delay) when `SNAP TO BAR` is active so Master output and the analyzer never lag 1 bar behind Live's playhead/beat; also updated the FFT analyzer (`pdc_fft.h` & `pdc_diff_ui.js`) to use a latest-2048-sample Hann window zero-padded to 4096 points, cutting transient visual lag in half (~21 ms) while keeping the 11.7 Hz frequency grid.
- **Freely Resizable `PDCFixer Master` VST3 Window**: Replaced fixed `checkSizeConstraint` lock with minimum-size constraints (`500×172` collapsed / `680×172` expanded) across both macOS (`NSView`/`CoreGraphics`) and Windows (`HWND`/`GDI+` + `IPlugViewContentScaleSupport`), dynamically scaling the scrollable `Track | Type | Latency` table rows, status panel, and live spectrum analyzer width & height.

## v0.2.0 (2026-12-27)
- **M4L-Agnostic `PDCFixer Master` VST3 Plugin**: Added a second VST3 component (`PDCFixer Master`, alongside headless `PDCFixer` track listeners in the single `PDCFixer.vst3` binary) with a native zero-JUCE C++17 GUI (`CoreGraphics/Cocoa` on macOS, double-buffered `GDI+` with `IPlugViewContentScaleSupport` HiDPI on Windows). Provides complete UI parity: boxed `LOCK TO PLAYHEAD` / `SNAP TO BAR`, `AUTO ADD LISTENERS`, `ADD PRE-FX LISTENERS`, `PING ALL LISTENERS`, `SCAN`, crimson-hover `REMOVE ALL LISTENERS` / `STOP`, `BYPASS`, scrollable clickable `Track | Type | Latency` table, and expandable (`528 px` ↔ `736 px`) 4096-pt variable-resolution `ORIG / FIXED / DIFF` spectrum analyzer (`0` latency, bit-exact `0.0f` passthrough via lock-free `MasterSpectrumRing`).
- **Zero-Port, Zero-Permission Auto-Add (`Remote_Script/PDCFixer`)**: Replaced fragile UI `Cmd+C` / `Cmd+V` keystrokes (`osascript` Accessibility / Windows `SendKeys`) and avoided opening any TCP/UDP sockets by communicating over per-user `0700` atomic file IPC (`~/Library/Caches/PDCFixer/ipc` on macOS, `%LOCALAPPDATA%\PDCFixer\ipc` on Windows) into Live's Python `Application.browser.load_item()` + `song.move_device()`. Requires **no** admin/sudo, **no** firewall/network ports, **no** macOS Accessibility permissions, **no** Track 1 seed listener, and **no** Max for Live.
- **macOS Ad-Hoc Signing & Clean Install**: Added `codesign --force --deep --sign -` + `xattr -cr` in `build_mac.sh` and per-user-only installs across macOS and Windows.
- **Rust Evaluation**: Evaluated `nih-plug` + `egui` vs C++17 `steinbergmedia/vst3sdk`; retained C++17 to preserve 100% `v0.1.x` `.als` project compatibility (`kProcessorUID`, `ParamID 100..108`, `'PDCF'` v3 state), lock-free `PdcHub`, small zero-dependency binaries, and native GDI+/CoreGraphics rendering.
- **CI**: Updated `scripts/install_mac.sh`, `scripts/install_win.ps1`, and `.github/workflows/build.yml` to install `Remote_Script/PDCFixer` and run `pdc_null_test` + `Remote_Script/tests/test_remote_script.py` on macOS, Windows, and Linux.

## v0.1.13 (2026-12-27)
- **Spectrum Analyzer Fix (`pdc_diff_ui.js`)**: Fixed a cascading hall-of-mirrors rendering bug in Max `jsui` caused by calling unsupported `mgraphics.clip()` inside `drawCurve()` between `save()` and `restore()`, which threw before `restore()` and compounded Max's transform matrix on every frame. Removed `save()`/`clip()`/`restore()`, switched all calls directly to `mgraphics.*` with `identity_matrix()` + `new_path()`, and clamped curve coordinates cleanly inside the plot frame bounds (`[plotY + 0.5, plotY + plotH - 0.5]`).
- **True Null Residual Scaling**: Updated the `DIFF` FFT trace (`magDiff`) to compute `FIXED - ORIG` directly (unscaled) so spectral phase/comb differences stand out clearly at unity scale against `ORIG` and `FIXED`.

## v0.1.12 (2026-12-27)
- **Pro-Q-Style 3-Trace Spectrum Diff Analyzer (`pdc_diff_ui.js`)**: Replaced `spectroscope~` with a custom `jsui` (`mgraphics`) 4096-pt Hann-windowed FFT analyzer over a `---diffbuf` ring buffer (`buffer~`, `count~`, `poke~`, `qmetro 33`, `snapshot~`). Uses interpolated low-end bins for high bass resolution, 1/12-octave RMS smoothing in the highs, `+4.5 dB/oct` tilt around 1 kHz, a left `0` to `-80 dBFS` scale, and a bottom `0Hz`–`20k` log-frequency scale.
- **3 Trace Checkmarks**: Added `✓ ORIG` (White), `✓ FIXED` (Blue), and `✓ DIFF` (Orange) boxed toggle checkmarks directly beneath the analyzer.
- **Install Scripts**: Updated `scripts/install_mac.sh` and `scripts/install_win.ps1` to deploy `pdc_diff_ui.js` alongside `.amxd`.
- **Branch Protection**: Added `.github/CODEOWNERS` (`* @HarelLs`) and enabled `main` branch protection requiring owner PR approval, stale review dismissal, conversation resolution, and blocking force-pushes/deletions.

## v0.1.11 (2026-12-27)
- **Null Audio & Phase-Shift Test Suite (`pdc_null_test`)**: Added `VST3_Plugin/tests/test_null_audio.cpp` (wired in `VST3_Plugin/CMakeLists.txt`) verifying bit-exact `0.0f` null passthrough (`out == in`) and `0.0 rad` phase shift across 20 Hz–19 kHz in `Role::End` Mode 0 (`LOCK TO PLAYHEAD`), `Role::Start`, `Role::Master` (Bypass + transitions), and host-PDC-compensated `Role::End` Mode 1 (`SNAP TO BAR`). Updated `README.md`.

## v0.1.10 (2026-12-27)
- **Spectrum Diff Analyzer (`SHOW DIFF >`)**: Replaced the slow 250 ms time-domain `scope~` overlay with a 60 fps (`interval: 16`) log-frequency `spectroscope~` overlay (`obj-spec-diff` in Signal Orange over `obj-spec-fixed` in Bone White) computing `(FIXED - delay~(FIXED, scanMaxLat)) * 0.5` to highlight the spectral/transient difference between Ableton's uncompensated timing and `PDCFixer` (dropping to zero when `BYPASS` is ON). Renamed toggle to `SHOW DIFF >` / `< HIDE DIFF`.

## v0.1.9 (2026-12-27)
- **Bugfix (`AUTO ADD LISTENERS`)**: Fixed `finishScan()` in `pdc_hybrid_master.js` calling nonexistent `findPdcDevicesOnTrack()`, which threw inside `try/catch` and kept `AUTO ADD LISTENERS` permanently disabled (`active 0`). Replaced with `countPdcOnTrack(tIds[0]) > 0` and enabled the button whenever Track 1 or any scanned track has a listener.
- **Sharp Boxed Buttons**: Converted all 5 momentary `live.text` buttons (`AUTO ADD LISTENERS`, `PING ALL LISTENERS`, `SCAN`, `REMOVE ALL LISTENERS`, `STOP`) from `mode: 0` (which hardcodes pill corners in `live.guilib`) to `mode: 1` with `rounded: 0.0`, `outputmode: 0`, `parameter_invisible: 2`, and `sel 1 -> delay 90 -> set 0` flash reset so every button renders as a sharp 90° bordered box.
- **Cross-Platform Install Scripts**: Added `scripts/install_mac.sh` and `scripts/install_win.ps1` to build `PDCFixer.vst3`, repackage `PDC_Master_Companion.amxd`, delete stale `.amxd` copies in Ableton's User Library, and deploy the fresh `MaxForLive_Master/` bundle; hardened `VST3_Plugin/scripts/build_win.ps1` with `$LASTEXITCODE` checks and bundle lookup fallback.
- **Docs**: Updated `README.md` and added `AGENT.md` repository rules.

## v0.1.8 (2026-12-27)
- **Wave View Fix**: Reordered `obj-scope-fixed` (transparent overlay) in front of `obj-scope-orig` (opaque dark obsidian) so the white `FIXED` waveform is no longer occluded, switched both `scope~` objects from independent `trigger 1` to synced `trigger 0` (`calccount 64`, `bufsize 188`), added a boxed `panel` border (`obj-wave-box`), split `obj-bg` / `obj-bg-wave` for complete 4-sided borders at both `528 px` and `736 px`, and synced `live.thisdevice` width on load via `outputvalue`.
- **Uniform Boxed Buttons & Hover Fix**: Applied consistent card fills (`#1A1C20`) and midnight navy borders (`#2A579D`) across `ADD PRE-FX LISTENERS`, `REMOVE ALL LISTENERS`, `STOP`, `SHOW WAVE >`, and `BYPASS`, matched `obj-msg-red-off` / `obj-msg-stop-off` reset colors, and fixed `[hover @mode 1]` exit routing (outlet `2` instead of dumpout outlet `1`) so red hover highlights clear on mouse leave.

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
