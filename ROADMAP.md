# PDCFixer roadmap: what is still missing for full PDC coverage

Status after v0.4.0. Every item says what is wrong, the evidence, the planned fix and the test that will prove it.
"Oracle test" means the simulated-host test in `VST3_Plugin/tests/vst3/test_null_oracle.cpp`, which compares the
plug-in sample by sample against an independent model of Live's compensation.

## Coverage matrix

| PDC case | Status | Notes |
|---|---|---|
| Unreported plug-in latency on audio / MIDI / group / return tracks | Fixed (PING ALL + reported to Live) | Capped at 2048 smp of *hidden* latency |
| Sidechain key later or earlier than main input | Fixed (Sync Point + Chain End pads) | Hidden-key plug-ins found by the parallel probe |
| Tempo-synced devices after latent devices | Fixed (Sync Point, SNAP TO BAR) | Live's own FAQ lists this as uncompensated |
| NULL monitor: direct track to Master path | Exact (oracle test, error < 5e-7) | |
| DIFF analyzer | Exact since v0.3.3 (was a delayed copy of the mix) | |
| Pan, split-stereo pan, crossfader A/B in NULL | Fixed in v0.4.0 | 2×2 stereo matrix in `null_monitor.py` & `PdcHub` |
| Send / return contribution in NULL | Missing | P0-2 |
| Group-bus processing of a child's residual | Approximated | P0-3 |
| Fader / mute / pan automation inside the 2 s poll | Fixed in v0.4.0 | Live LOM listeners push `gains.json` (~35 ms) |
| Host skips `process()` calls (suspended plug-ins) | Missing | P0-5 |
| Freeze / offline export latency | Unverified | P1-1 |
| Latency churn (host restarts plug-in on each change) | Fixed in v0.4.0 | 80 ms settle + 1 s playback cooldown + 1-smp jitter guard |
| Track Delay, negative delay, External Instrument/Effect, Delay Compensation off | Missing | P1-3 |
| Frequency-dependent latency (minimum-phase, oversampling modes) | Fixed in v0.4.0 | 512-smp MLS + split-band GCC-PHAT + `VAR` fail-closed |
| Ping limits (2048 smp, history 4096, null delay 49152) | Limitation | P2-1 |
| `Pre FX` keys, plug-ins inside racks | Not fixable today | P2-2 |

## P0: make NULL / DIFF correct for real mixes

**P0-1 Pan, split pan and crossfader.** `_effective_mix_gain` (`null_monitor.py`) only uses mute/solo/volume. The LOM
exposes `mixer_device.panning`, `panning_mode` (0 stereo, 1 split), `left_split_stereo`, `right_split_stereo`
and `crossfade_assign` (0 A, 1 none, 2 B) plus the master `crossfader`
([Cycling '74 MixerDevice](https://docs.cycling74.com/apiref/lom/mixerdevice/)). A hard-panned track leaks into the
wrong channel of the residual and gets the wrong level. Fix: send a left and a right gain per track (`gainLQ`,
`gainRQ`), store `mixGainL/R` in `ChannelSlot`, apply them per channel in the listener. Read the pan law from
`str_for_value` on the panning parameter instead of assuming one. Test: extend the oracle with per-channel gains and
a hard-panned track; Python test with mock pan values.

**P0-2 Sends and returns.** A track's residual also travels through its sends into return chains (reverbs, delays,
compressors) that are non-linear and time-based, so `x(t) - x(t - U)` at the track End is not what reaches the Master
through that path. Plan: (a) include the send gain and the return's own `nullDelay`, treating the return as linear
when it holds only EQ/gain devices; (b) otherwise flag the channel as "send path not nulled" in the UI so the null
level is never silently wrong; (c) later, tap the return's input listener to null the real wet path. Ableton does not
compensate a return that is routed back into an audio track while its send is active
([Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ)), so that
routing must be detected and warned about. Test: oracle with a linear return (shelving EQ) and a non-linear return.

**P0-3 Group tracks.** The children's residual is summed into the group and then goes through the group's own
devices and fader; the model assumes a direct path. Fix: nulls are exact when the group chain is transparent or
linear; compute a per-group transfer flag in the solver and show a small "approximate" marker on affected rows.
Longer term, run the group's End listener as the single source of truth (null the group output, not the children).
Test: oracle with a nested group whose chain is a gain and one with a saturator.

**P0-4 Fader and automation accuracy.** Gains are read in the 2 s solve loop, so a fader move or automation lane
is wrong for up to 2 s. Fix: `add_value_listener` on volume/pan/mute/solo, push gains immediately (no re-solve),
keep the 2 s loop as a safety net. Test: mock listeners fire, gain reaches the hub within one tick.

**P0-5 Host-skipped blocks.** A host may stop calling `process()` for a plug-in and later resume it (legal per the
[VST3 FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html): `setProcessing(false/true)`
without a `process()` call in between). `procBlock_` only counts calls, so such a gap leaves stale history in the
residual. Fix: use `ProcessContext::continousTimeSamples` (when `kContTimeValid`) to detect gaps, and reset
`unrepFilled_` on `setProcessing`. Test: oracle scenario with a skipped callback for one track.

## P1: host behaviour and Live-specific routing

**P1-1 Freeze and export.** Steinberg's forum records Ableton ignoring a latency change made for offline processing
(frozen track starts late;
[thread](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)). PDCFixer reports its
latency from the UI thread in real time, so verify on Live 11 and 12 that freeze, flatten and Export Audio use the
same compensation as playback. Test: extend `scripts/verify_ab_export.py` with a freeze-vs-live comparison and log
`processMode`. If Live ignores the change offline, keep latency changes out of export by locking the solution.

**P1-2 Latency churn.** Per the Steinberg forum, a `kLatencyChanged` makes the host deactivate and reactivate the
plug-in and rebuild its compensation graph, which can drop audio
([thread](https://forums.steinberg.net/t/reporting-latency-change/201601)). Today every re-solve may change latency.
Fix: hysteresis (change only on a real difference, never in the same second twice), apply while transport is
stopped when possible, and surface "settling" in the status line. Test: Python solver test that a noisy ping never
toggles the pads; C++ test counting `restartComponent` calls.

**P1-3 Track Delay, negative delay, External devices, Delay Compensation off.** Live's FAQ lists these as latency
sources or exceptions: negative Track Delay delays all other tracks, External Instrument / External Audio Effect add
the Overall Latency, tracks monitored with *Reduced Latency When Monitoring* are not compensated, and Track Delay
controls disappear when Delay Compensation is off. None of this is in `LatencyModel`. The LOM documentation found
does not list a Track Delay property, so first verify in Live 12.x what a Remote Script can read; if it is hidden,
detect it with PING ALL (an impulse sees the real chain) and warn when it disagrees with the model. Test: Python
model tests for each routing, plus a manual checklist in `docs/`.

**P1-4 Frequency-dependent latency.** Minimum-phase filters and polyphase IIR oversamplers have a group delay that
varies with frequency, so one integer cannot compensate them
([Pulp latency proof guide](https://www.generouscorp.com/pulp/guides/latency-proof.html)). Fix: add a second
measurement (noise cross-correlation, sweeping candidate delays and accepting only a residual at or below -60 dB,
as in that guide) next to the 1-sample ping, report a confidence value per track, and mark "uncertain" tracks in the
UI instead of printing a confident wrong number. Test: C++ ping test with a minimum-phase biquad, an oversampler
model and a linear-phase FIR.

## P2: limits and structure

**P2-1 Limits.** `kMaxPingUnreported = 2048` smp rejects larger hidden latencies (e.g. a linear-phase EQ in a large
FFT mode), `kUnrepHistSize = 4096` and `kMaxNullDelay = 49152` bound the NULL timeline. Raise them with buffers
allocated off the audio thread (the `DelayBufferService` pattern) and keep the Python and C++ mirrors in sync
(see `AGENTS.md`). Test: oracle with 6000 and 20000 smp hidden latency.

**P2-2 Pre FX keys and rack chains.** Still unfixable by pads because the tap precedes any device that could delay
it. Plan: probe inside racks by loading a listener into the chain, then align at the rack output.

**P2-3 Engineering.**
- `surface.py` is still about 1000 lines; split it by concern (IPC server, auto-insert, ping, probe, solve loop) behind
  the same class, one test module each.
- Add ASan/TSan builds of `pdc_null_test` to CI for the lock-free null bus, and run `ctest` in the workflows.
- Randomised callback-size fuzzing already exists in the oracle test; add random latency sets and gains with a fixed seed list.
- Windows: run the oracle test on the CI runner (it already builds `pdc_null_test`).

## Execution order (remaining)

1. P0-5 (host-skipped callback gap detection via `continousTimeSamples`).
2. P0-2 and P0-3 (flag first, then model send/return & group bus residuals).
3. P1-1 and P1-3 (Live offline freeze verification; Track Delay & External devices).
4. P2 (raise limits with off-thread buffers, rack probing, `surface.py` split, ASan/TSan CI).

## Sources

- Ableton, [Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ)
- Ableton, [How Latency Works](https://help.ableton.com/hc/en-us/articles/360010545559-How-Latency-Works)
- Cycling '74, [MixerDevice](https://docs.cycling74.com/apiref/lom/mixerdevice/) and
  [Live Object Model](https://docs.cycling74.com/apiref/lom/)
- Steinberg, [VST 3 Developer Portal: Processing FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html)
  and [Get Latency Call Sequence](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/Workflow%2BDiagrams/Get+Latency+Call+Sequence.html)
- Steinberg forums: [Reporting latency change](https://forums.steinberg.net/t/reporting-latency-change/201601),
  [Changing latency for offline processing mode](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)
- Pulp, [Proving reported latency](https://www.generouscorp.com/pulp/guides/latency-proof.html)
