# PDCFixer roadmap: where it stands and what is still open

State at v0.4.4. Finished work is recorded in [`CHANGELOG.md`](CHANGELOG.md). Every open item says what is wrong, the
planned fix and, where it applies, the test that will prove it. "Oracle test" means the simulated-host test in
`VST3_Plugin/tests/vst3/test_null_oracle.cpp`, which compares the plug-in sample by sample against an independent model
of Live's compensation.

## Still open at a glance

In the order they should be done. Details are under the same name below.

| Item | What is missing | Needs |
|---|---|---|
| **R-2** | Try the Windows build and the Audio Unit inside Live | Live on Windows; Live with the Audio Unit |
| **R-4** | Check the disk image on a second Mac | Another Mac |
| **R-1**, **R-5** | Publish the first release; create the plugins page repository and its key | The owner |
| **V-4** | Listen to the correction for switched effects inside Live once more; `Phase Fix` on automated filters | Live, then code |
| **P2-1** | Try `LONG` (hidden latency above 2048 samples) with a real slow plug-in | Live |
| **P1-1** | Do freeze, flatten and export use the same timing as playback? | Live, then maybe code |
| **P1-3** | Track Delay is read from the saved set for `NULL`: does it also move what a sidechain hears? Do groups wait only for their own tracks? | Live |
| **P0-2**, **P0-3** | Exact `NULL` through reverb / compressor returns and effects on groups (marked `~` today; timing itself is fixed) | A second copy of those effects: hard |
| **P2-2** | Try hidden-latency measurement inside instrument and drum racks in Live; `Pre FX` keys of a track that nothing plays into | Live |
| **R-3** | Notarize for macOS | Apple Developer Program (paid) |

## Coverage matrix

| PDC case | Status | Notes |
|---|---|---|
| Unreported plug-in latency on audio / MIDI / group / return tracks and inside Instrument / Drum Racks | Fixed (PING ALL + reported to Live) | Up to 2048 smp of *hidden* latency by itself, up to 32768 after a click on `LONG` |
| Sidechain key later or earlier than main input | Fixed (Sync Point + Chain End pads) | Hidden-key plug-ins found by the parallel probe |
| Tempo-synced devices after latent devices | Fixed (Sync Point, MAX LATENCY) | Live's own FAQ lists this as uncompensated |
| NULL monitor: direct track to Master path | Exact (oracle test, error < 5e-7) | |
| DIFF analyzer | Exact | |
| Pan, split-stereo pan, crossfader A/B, group fader and pan in NULL | Fixed | |
| Fader / mute / pan moves while running | Fixed | Live listeners, about 35 ms |
| Latency churn (host restarts plug-in on each change) | Fixed | Settle time, playback cooldown, 1-smp jitter guard |
| Frequency-dependent latency (minimum-phase, oversampling) | Fixed (opt-in per track: `Phase Fix`) | `VAR` until clicked, then `FIX`; moving or heavily distorted chains keep the bulk fix (P1-4) |
| Send / return contribution in NULL | Linear sends fixed; non-linear flagged | P0-2 (wet-path tap open) |
| Devices on a group bus in NULL | Approximate marker (`~`) + warning | P0-3 (group output null open) |
| Host skips `process()` calls (suspended plug-ins) | Fixed (oracle test) | P0-5 |
| Freeze / offline export latency | Unverified | P1-1 |
| Track Delay, negative delay, External Instrument/Effect, Delay Compensation off | External & Delay Comp off warned; Track Delay read from the saved set | P1-3 |
| Hidden latency above 32768 smp, `NULL` delays above 114688 smp | Limitation | P2-1 |
| `Pre FX` keys, keys from inside racks | Lined up with a listener in the tapped chain (racks, incl. hidden latency inside instrument / drum racks) or on a track in front (groups); other `Pre FX` keys only when the ducked track is early, else warned | P2-2 |

## Open from the v0.4.1 review

**V-1 Long LFO cycles — Fixed where Live shows the length.** `MAX LATENCY` wraps to 2 or 4 bars when the synced
device's rate reads as that many bars and the wrap fits `kMaxDelaySamples` (4 bars need about 176 BPM at 48 kHz),
otherwise to one bar with a warning. Checked in Live 12.4.17 with Auto Pan-Tremolo at 2 bars (`LFO Mode` "Synced",
`LFO Synced` "2"). The names of all six modes were
read from Auto Pan-Tremolo and the new Auto Filter. Still open: third-party duckers don't show their pattern length to
Live.

**V-2 Control window closed — Fixed.** The Control's controller posts `Bypass` / `Delay Mode` itself once the host
plays audio (`PdcMasterController::pollPendingState`). Checked in Live 12.4.17: an automated `Bypass` reaches every listener, also in a set
opened with the window closed.

**V-4 Automated effects — Built, measures right in Live (0 / 446 smp); a compressor behind the effect ducked early, fixed, to be heard again.** Reported latency stays when a device is switched off (Live
12.4.17, Limiter in a rack: `latency_in_samples` and the ping both stay at 131 smp), so it moves nothing in time. Latency
a plug-in *hides* goes away with it: Shifter with a 10 ms delay read 758 smp while on, and nothing of it was left on
another track where it was off. `PING ALL` therefore measures each on/off combination, and the `Switch Delay` of the
first Sync Point behind the effect, or of the Chain End,
makes up the difference (`switches.py`). It measures filters and levels where automation leaves them most open
(`spots.py`, looked up in the saved `.als` by `setfile.py`). Still open: third-party filters whose type can't be read and
automation in Session clips are not searched, the correction follows a switch by up to 0.1 s, effects switched by hand
need a new `PING ALL`, and `Phase Fix` on automated filters is only warned about.

**V-3 Analyzer edge cases — Fixed.** Frames copied across a sample-rate reset are dropped; only one
`PDCFixer Control` owns the null timeline and the analyzer (`PdcHub::ownsMaster`). Sync switches are matched by parameter
name: Auto Pan-Tremolo's and the older Auto Filter's (`LFO Sync`) were checked in Live 12.4.17, and so was the
new Auto Filter's (`LFO Mode`, Live 12.2+).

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

**P0-2 Sends and returns (partial).** Linear gain/EQ returns now include the send gain and the return's own `nullDelay` in `PdcHub::ChannelSlot::sendRoutes_` (supporting `Sends Only` too), non-linear/time-based return sends flag the track (`~` + warning `"send path not nulled"`), and Return-to-audio loops with active sends are warned about (Ableton disables PDC on that loop). Still open: (c) null the real wet/filtered path (shelving EQ / reverb / compressor). A tap at the return's input is not enough: the residual would have to pass through a second copy of the return's effects.

**P0-3 Devices on group tracks (flagged).** Tracks with unreported latency inside a group holding enabled non-transparent audio FX (and those group rows) are flagged approximate (`~` badge + warning in `LOG`) while transparent/Utility groups remain exact. Longer term: null the group output instead of its children (needs the group effects run a second time on the unfixed mix, like P0-2c).

**P0-5 Host-skipped blocks — Fixed.** `PdcFixerProcessor` monitors `ProcessContext::continousTimeSamples` (`kContTimeValid`) for host-skipped callbacks and resets `unrepFilled_` in `setProcessing()`, verified in `test_null_oracle.cpp`.

## P1: host behaviour and Live-specific routing

**P1-1 Freeze and export.** Steinberg's forum records Ableton ignoring a latency change made for offline processing
([thread](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)). Verify on Live 11 and 12
that freeze, flatten and Export Audio use the same compensation as playback. Test: extend `scripts/verify_ab_export.py`
with a freeze-vs-live comparison and log `processMode`. If Live ignores the change offline, lock the solution during
export.

**P1-3 Track Delay, negative delay, External devices, Delay Compensation off (partial).** Live's `delay_compensation = False` and 0-latency `External Instrument` / `External Audio Effect` devices are now detected and warned about. Track Delay is not in the documented Live Object Model (Track and MixerDevice pages, checked 2026-12-29), and `PING ALL` measures inside a track, before the mixer's delay. It is now read from the saved set
(`routes.py`) and counted in the `NULL` timeline. Still open: whether Live's sidechains hear a track before or after its Track Delay.

**P1-4 Frequency-dependent latency — Fixed (try it inside Live).** Minimum-phase filters and IIR oversamplers delay
different frequencies by different amounts, so one integer cannot align every band
([Pulp latency proof guide](https://www.generouscorp.com/pulp/guides/latency-proof.html)). Per-band delays were
dropped: they notch the signal at every crossover. `Phase Fix` (click `VAR`) turns the phase the ping measured into one
all-pass FIR instead (`PingCorrelator::designPhaseFir`, `phase_align.h`), verified in `test_core.cpp` and
`test_ping_probe.cpp`. Limits: one filter for both channels (measured on L+R); steep phase below about 90 Hz is only
followed as far as 1024 samples allow; chains whose two pings disagree are refused; a filter that is automated later is only warned about. Tried in Live 12.4.17
(Rain Or Shine demo set) on 2026-12-29. A nearly closed filter (below about 60 Hz), or a closed one into a hard-working
compressor, still falls back to the peak picker and can read its phase shift as latency; for filters that automation
opens, `PING ALL` now finds the open spot by itself (V-4).

## P2: limits and structure

**P2-1 Long hidden latency — Built, to try in Live.** Up to 2048 smp (`kMaxPingUnreported`) are applied by themselves, as
before. When nothing arrives within that, the ping goes on in overlapping windows up to 32768 smp (`long_ping.h`) and the
track shows `LONG`: only a click applies it, because a 100% wet delay looks the same. The confirmed amount is a listener
parameter (`Long Latency`); the long buffers are allocated off the audio thread. Tested with up to 32768 smp in
`test_ping_probe.cpp` and the oracle. Left: try it in Live with a real slow plug-in; latency above 32768 smp is not measured.

**P2-2 Pre FX keys and rack chains — Built; a kick inside a nested Drum Rack works in Live 12.4.17 (its chain is held 446 smp, 5 of 5 sidechains exact, the same in three pings).** `AUTO ADD LISTENERS` puts listeners into rack chains: at
the end of a chain that a sidechain listens at, and in front of duckers that one `Sync Point` before the rack can't serve.
The solver follows Live's rules as measured in 12.4 (top of `model.py`), and `test_wiring.py` checks it on random sets.
What no delay can fix is warned about with the number of samples: `Pre FX` of a track that nothing plays into, a ducker
behind latency on a return or the Main, a key from a return with latency behind the ducker. A way out of those would be
a silent extra chain at the end of the key's track whose listener delays without telling Live, with the sidechain
switched to that chain; it changes the user's routing, so only on request. With `ADD PRE-FX LISTENERS` on, chains inside
instrument and drum racks that hold effects after their instrument now get their own `Chain Start` + `Chain End` pair
and `PdcHub` channel (`NULL` suppressed on rack-chain Ends, track marked `~`), so Live aligns the chains with each
other and with every sidechain; left to try inside Live.

**P2-3 Engineering — Done.**
- `surface.py` is split by topic (server, mixer_watch, auto_insert, pinging, spot_search, probe), and so are its tests.
- ASan/UBSan and TSan builds of `pdc_core_test` and `pdc_null_test` added to CI (`sanitizer-tests` in `.github/workflows/build.yml`).
- Randomized latency sets and stereo gains with a fixed seed list added to `test_null_oracle.cpp`.
- The Audio Unit also builds with the Xcode generator; CI builds it that way and checks the finished component.

## Sources

- Ableton, [Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ)
- Ableton, [How Latency Works](https://help.ableton.com/hc/en-us/articles/360010545559-How-Latency-Works)
- Cycling '74, [Live Object Model](https://docs.cycling74.com/apiref/lom/)
- Steinberg, [VST 3 Developer Portal: Processing FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html)
- Steinberg forums,
  [Changing latency for offline processing mode](https://forums.steinberg.net/t/changing-latency-for-offline-processing-mode/911554)
- Pulp, [Proving reported latency](https://www.generouscorp.com/pulp/guides/latency-proof.html)
