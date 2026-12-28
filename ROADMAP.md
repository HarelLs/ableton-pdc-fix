# PDCFixer roadmap: where it stands and what is still open

State at v0.4.0. Finished work is recorded in [`CHANGELOG.md`](CHANGELOG.md). Every open item says what is wrong, the
planned fix and, where it applies, the test that will prove it. "Oracle test" means the simulated-host test in
`VST3_Plugin/tests/vst3/test_null_oracle.cpp`, which compares the plug-in sample by sample against an independent model
of Live's compensation.

## Coverage matrix

| PDC case | Status | Notes |
|---|---|---|
| Unreported plug-in latency on audio / MIDI / group / return tracks | Fixed (PING ALL + reported to Live) | Capped at 2048 smp of *hidden* latency |
| Sidechain key later or earlier than main input | Fixed (Sync Point + Chain End pads) | Hidden-key plug-ins found by the parallel probe |
| Tempo-synced devices after latent devices | Fixed (Sync Point, SNAP TO BAR) | Live's own FAQ lists this as uncompensated |
| NULL monitor: direct track to Master path | Exact (oracle test, error < 5e-7) | |
| DIFF analyzer | Exact | |
| Pan, split-stereo pan, crossfader A/B, group fader and pan in NULL | Fixed | |
| Fader / mute / pan moves while running | Fixed | Live listeners, about 35 ms |
| Latency churn (host restarts plug-in on each change) | Fixed | Settle time, playback cooldown, 1-smp jitter guard |
| Frequency-dependent latency (minimum-phase, oversampling) | Detected, not corrected | Shows `VAR` and keeps Live's value (P1-4) |
| Send / return contribution in NULL | Missing | P0-2 |
| Devices on a group bus in NULL | Approximated | P0-3 |
| Host skips `process()` calls (suspended plug-ins) | Missing | P0-5 |
| Freeze / offline export latency | Unverified | P1-1 |
| Track Delay, negative delay, External Instrument/Effect, Delay Compensation off | Missing | P1-3 |
| Ping limits (2048 smp, history 4096, null delay about 1 s) | Limitation | P2-1 |
| `Pre FX` keys, plug-ins inside racks | Not fixable today | P2-2 |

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

**P0-2 Sends and returns.** A track's residual also travels through its sends into return chains (reverbs, delays,
compressors) that are non-linear and time-based, so `x(t) - x(t - U)` at the track End is not what reaches the Master
through that path. `null_monitor.py` handles `Sends Only` routing but not the sends themselves. Plan: (a) include the
send gain and the return's own `nullDelay`, treating the return as linear when it holds only EQ/gain devices;
(b) otherwise flag the channel as "send path not nulled" in the UI so the null level is never silently wrong;
(c) later, tap the return's input listener to null the real wet path. Ableton does not compensate a return that is
routed back into an audio track while its send is active
([Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ)), so that
routing must be detected and warned about. Test: oracle with a linear return (shelving EQ) and a non-linear return.

**P0-3 Devices on group tracks.** Group mute, solo, fader, pan and crossfader are applied to each child, but the
group's own devices are not: the model assumes a direct path. Nulls stay exact when the group chain is transparent.
Plan: compute a per-group transfer flag in the solver and show a small "approximate" marker on affected rows; longer
term, null the group output instead of its children. Test: oracle with a nested group holding a gain, and one holding
a saturator.

**P0-5 Host-skipped blocks.** A host may stop calling `process()` for a plug-in and later resume it (legal per the
[VST3 FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html)). `procBlock_` only counts calls,
so such a gap is not seen and the residual reads stale history. Fix: use `ProcessContext::continousTimeSamples` (when
`kContTimeValid`) to detect gaps, and reset `unrepFilled_` on `setProcessing`. Test: oracle scenario with a skipped
callback for one track.

## P1: host behaviour and Live-specific routing

**P1-1 Freeze and export.** Steinberg's forum records Ableton ignoring a latency change made for offline processing
([thread](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)). Verify on Live 11 and 12
that freeze, flatten and Export Audio use the same compensation as playback. Test: extend `scripts/verify_ab_export.py`
with a freeze-vs-live comparison and log `processMode`. If Live ignores the change offline, lock the solution during
export.

**P1-3 Track Delay, negative delay, External devices, Delay Compensation off.** Live's FAQ lists these as latency
sources or exceptions, and none of them is in `LatencyModel`. The LOM documentation found does not list a Track Delay
property, so first verify in Live 12.x what a Remote Script can read; if it is hidden, detect it with PING ALL and warn
when it disagrees with the model. Test: Python model tests for each routing, plus a manual checklist in `docs/`.

**P1-4 Frequency-dependent latency.** Minimum-phase filters and IIR oversamplers delay different frequencies by
different amounts, so one integer cannot compensate them
([Pulp latency proof guide](https://www.generouscorp.com/pulp/guides/latency-proof.html)). PING ALL detects this and
fails closed (`VAR`). Idea: let the user pick which band to align on a `VAR` track.

## P2: limits and structure

**P2-1 Limits.** `kMaxPingUnreported = 2048` smp rejects larger hidden latencies (for example a linear-phase EQ in a
large FFT mode), and `kUnrepHistSize = 4096` and `kMaxNullDelay` bound the NULL timeline. Raise them with buffers
allocated off the audio thread (the `DelayBufferService` pattern) and keep the Python and C++ mirrors in sync (see
`AGENTS.md`). Test: oracle with 6000 and 20000 smp hidden latency.

**P2-2 Pre FX keys and rack chains.** Still unfixable by pads because the tap precedes any device that could delay it.
Plan: probe inside racks by loading a listener into the chain, then align at the rack output.

**P2-3 Engineering.**
- `surface.py` is about 1270 lines; split it by concern (IPC server, auto-insert, ping, probe, solve loop) behind the
  same class, one test module each.
- Add ASan/TSan builds of `pdc_null_test` to CI for the lock-free null bus.
- Add random latency sets and gains with a fixed seed list to the oracle test (callback sizes are already random).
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
