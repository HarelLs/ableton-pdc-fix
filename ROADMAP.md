# PDCFixer roadmap: where it stands and what is still open

State at v0.4.1. Finished work is recorded in [`CHANGELOG.md`](CHANGELOG.md). Every open item says what is wrong, the
planned fix and, where it applies, the test that will prove it. "Oracle test" means the simulated-host test in
`VST3_Plugin/tests/vst3/test_null_oracle.cpp`, which compares the plug-in sample by sample against an independent model
of Live's compensation.

## Coverage matrix

| PDC case | Status | Notes |
|---|---|---|
| Unreported plug-in latency on audio / MIDI / group / return tracks | Fixed (PING ALL + reported to Live) | Capped at 2048 smp of *hidden* latency |
| Sidechain key later or earlier than main input | Fixed (Sync Point + Chain End pads) | Hidden-key plug-ins found by the parallel probe |
| Tempo-synced devices after latent devices | Fixed (Sync Point, MAX LATENCY) | Live's own FAQ lists this as uncompensated |
| NULL monitor: direct track to Master path | Exact (oracle test, error < 5e-7) | |
| DIFF analyzer | Exact | |
| Pan, split-stereo pan, crossfader A/B, group fader and pan in NULL | Fixed | |
| Fader / mute / pan moves while running | Fixed | Live listeners, about 35 ms |
| Latency churn (host restarts plug-in on each change) | Fixed | Settle time, playback cooldown, 1-smp jitter guard |
| Frequency-dependent latency (minimum-phase, oversampling) | Bulk latency fixed; dispersed band shown (`VAR`) | Shows `VAR` + affected freq range in `LOG` (P1-4) |
| Send / return contribution in NULL | Linear sends fixed; non-linear flagged | P0-2 (wet-path tap open) |
| Devices on a group bus in NULL | Approximate marker (`~`) + warning | P0-3 (group output null open) |
| Host skips `process()` calls (suspended plug-ins) | Fixed (oracle test) | P0-5 |
| Freeze / offline export latency | Unverified | P1-1 |
| Track Delay, negative delay, External Instrument/Effect, Delay Compensation off | External & Delay Comp off warned; Track Delay open | P1-3 |
| Ping limits (2048 smp, history 4096, null delay about 1 s) | Limitation | P2-1 |
| `Pre FX` keys, plug-ins inside racks | Not fixable today | P2-2 |

## Open from the v0.4.1 review

**V-1 Long LFO cycles.** `MAX LATENCY` wraps to one bar, so a 2- or 4-bar ducker shape can still be a whole number of
bars off. Where one bar doesn't fit `kMaxDelaySamples` (high sample rate, slow tempo) nothing is snapped.

**V-2 Control window closed.** Automating `Bypass` / `Delay Mode`, or opening a set, reaches the Remote Script only once
the Control window has been opened.

**V-3 Analyzer edge cases.** A sample-rate change can tear one analyzer frame; two `PDCFixer Control` instances share one
ring. Auto Filter's and Auto Pan's sync switches are matched by parameter name and need checking inside Live.

## Release and distribution

**R-1 First download.** No GitHub release has been published yet.

**R-2 Try it inside Live.** The Audio Unit passes Apple's `auval` but has not been tried inside Ableton Live. Windows
builds and passes the tests on CI, but no test inside Live on Windows is recorded.

**R-3 Notarization.** macOS blocks the plug-in the first time it is used. Fix: join the Apple Developer Program, sign
with a Developer ID and notarize in `.github/workflows/release.yml`.

**R-4 Disk image on another Mac.** The "Ableton User Library" shortcut and the window layout of the disk image have
not been checked on a second Mac.

**R-5 Plugins page updates.** Publishing a release runs `web-preview.yml`, which pushes the new preview to
`HarelLs/plugins`. That repository and the `PLUGINS_DEPLOY_KEY` secret do not exist yet, so the run fails until they do.

## P0: make NULL / DIFF correct for real mixes

**P0-2 Sends and returns (partial).** Linear gain/EQ returns now include the send gain and the return's own `nullDelay` in `PdcHub::ChannelSlot::sendRoutes_` (supporting `Sends Only` too), non-linear/time-based return sends flag the track (`~` + warning `"send path not nulled"`), and Return-to-audio loops with active sends are warned about (Ableton disables PDC on that loop). Still open: (c) tap the return's input listener to null the real wet/filtered path (shelving EQ / reverb / compressor).

**P0-3 Devices on group tracks (flagged).** Tracks with unreported latency inside a group holding enabled non-transparent audio FX (and those group rows) are flagged approximate (`~` badge + warning in `LOG`) while transparent/Utility groups remain exact. Longer term: null the group output instead of its children.

**P0-5 Host-skipped blocks — Fixed.** `PdcFixerProcessor` monitors `ProcessContext::continousTimeSamples` (`kContTimeValid`) for host-skipped callbacks and resets `unrepFilled_` in `setProcessing()`, verified in `test_null_oracle.cpp`.

## P1: host behaviour and Live-specific routing

**P1-1 Freeze and export.** Steinberg's forum records Ableton ignoring a latency change made for offline processing
([thread](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)). Verify on Live 11 and 12
that freeze, flatten and Export Audio use the same compensation as playback. Test: extend `scripts/verify_ab_export.py`
with a freeze-vs-live comparison and log `processMode`. If Live ignores the change offline, lock the solution during
export.

**P1-3 Track Delay, negative delay, External devices, Delay Compensation off (partial).** Live's `delay_compensation = False` and 0-latency `External Instrument` / `External Audio Effect` devices are now detected and warned about. Still open: verify in Live 12.x whether Track Delay is exposed anywhere in LOM and detect discrepancies via `PING ALL`.

**P1-4 Frequency-dependent latency (bulk fixed + band display).** Minimum-phase filters and IIR oversamplers delay
different frequencies by different amounts, so one integer cannot align every band identically
([Pulp latency proof guide](https://www.generouscorp.com/pulp/guides/latency-proof.html)). `PingCorrelator` now
compensates the bulk passband latency (`minBandLag`) instead of discarding the measurement, flags the track **`VAR`**,
and displays the specific lagging frequency range (`120Hz–14kHz`) in `LOG`. Still open: optional per-band alignment
override on `VAR` tracks.

## P2: limits and structure

**P2-1 Limits.** `kMaxPingUnreported = 2048` smp rejects larger hidden latencies (for example a linear-phase EQ in a
large FFT mode), and `kUnrepHistSize = 4096` and `kMaxNullDelay` bound the NULL timeline. Raise them with buffers
allocated off the audio thread (the `DelayBufferService` pattern) and keep the Python and C++ mirrors in sync (see
`AGENTS.md`). Test: oracle with 6000 and 20000 smp hidden latency.

**P2-2 Pre FX keys and rack chains.** Still unfixable by pads because the tap precedes any device that could delay it.
Plan: probe inside racks by loading a listener into the chain, then align at the rack output.

**P2-3 Engineering.**
- `surface.py` is about 1300 lines; split it by concern (IPC server, auto-insert, ping, probe, solve loop) behind the
  same class, one test module each.
- ASan/UBSan and TSan builds of `pdc_core_test` and `pdc_null_test` added to CI (`sanitizer-tests` in `.github/workflows/build.yml`).
- Randomized latency sets and stereo gains with a fixed seed list added to `test_null_oracle.cpp`.
- The Audio Unit target only builds with the Makefile or Ninja generators: under Xcode it looks for the VST3 as
  `PDCFixer.bundle`.

## Execution order

1. R-2 and R-4, before the first release is published.
2. P0-5.
3. P0-2 and P0-3 (flag first, then model the send/return and group bus residuals).
4. P1-1 and P1-3.
5. R-3, P2 and P1-4.

## Sources

- Ableton, [Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ)
- Ableton, [How Latency Works](https://help.ableton.com/hc/en-us/articles/360010545559-How-Latency-Works)
- Cycling '74, [Live Object Model](https://docs.cycling74.com/apiref/lom/)
- Steinberg, [VST 3 Developer Portal: Processing FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html)
- Steinberg forums,
  [Changing latency for offline processing mode](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)
- Pulp, [Proving reported latency](https://www.generouscorp.com/pulp/guides/latency-proof.html)
