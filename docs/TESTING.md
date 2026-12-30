# How PDCFIX is tested

Every way PDCFIX is checked, what each check does, what it proves and what it can't. The commands are for macOS; on
Windows `VST3_Plugin/scripts/build_win.ps1` builds and runs the same tests.

- [What you hear while it measures](#what-you-hear-while-it-measures)
- [Run the tests](#run-the-tests)
- [1. Core tests](#1-core-tests) · [2. Plug-in tests](#2-plug-in-tests) · [3. Steinberg validator](#3-steinberg-validator) · [4. Remote Script tests](#4-remote-script-tests) · [5. Wiring tests](#5-wiring-tests) · [6. Memory and thread checks](#6-memory-and-thread-checks)
- [7. Measuring Live itself](#7-measuring-live-itself) · [8. Trying a build in Live](#8-trying-a-build-in-live) · [9. Export comparison](#9-export-comparison)

## What you hear while it measures

Nothing. `PING ALL` sends real test signals through your effects, but every `Chain End` is silent while it runs.

| Signal | Sent by | Level | Length | For |
|---|---|---|---|---|
| Wake-up noise | `Chain Start` | -90 dBFS | 50 ms before each ping | Wakes effects that Live put to sleep |
| Ping | `Chain Start` | -12 dBFS, all frequencies | 512 samples (about 11 ms) per measurement | Latency of the chain |
| Probe noise | `Chain Start` | -18 dBFS | up to 16 rounds of 0.7 s | Something for a compressor to duck |
| Probe bursts | `Chain End` of the tracks that could be the key | +6 dBFS | 80 ms, once per round it takes part in | Which track a hidden sidechain listens to |

How it stays silent:
- While any ping or probe runs, every `Chain End`, the one on the Main included, puts out silence. A `Chain End` sends probe bursts only in its own rounds, and they end at the silent Main.
- Afterwards each `Chain End` stays silent until its own chain has rung out: at least 1 s, then until the input was below -60 dBFS for 0.1 s, or no louder than before the test. After 10 s it opens anyway, so an effect that oscillates by itself can't keep a track off.
- Pressing play after the test opens it at once. If `PING ALL` stopped playback itself, it waits 2 s before it starts again.
- The probe doesn't run when there is no up-to-date listener on the Main, and tracks that reach `Ext. Out` never send bursts. While a track is soloed in Cue mode it doesn't run at all.

What isn't covered: a track without a `Chain End`, in a set without one on the Main. Use `AUTO ADD LISTENERS` first.

## Run the tests

```bash
cmake -S VST3_Plugin -B VST3_Plugin/build-mac -DCMAKE_BUILD_TYPE=Release
cmake --build VST3_Plugin/build-mac --target PDCFixer pdc_core_test pdc_null_test
ctest --test-dir VST3_Plugin/build-mac -j4 --output-on-failure     # 1, 2, 4 and 5
```

(Without Xcode the first command stops at the SDK: run `VST3_Plugin/scripts/build_mac.sh` once, it works around that.)

None of these makes a sound or needs Live. GitHub runs them on macOS and Windows for every pull request.
With Live open, set `PDCFIXER_IPC_DIR` to another folder before running the validator, or its plug-in talks to your set.

A fix comes with a test that fails without it. A test is only changed when the behaviour it describes is meant to change.

## 1. Core tests

`pdc_core_test`, in `VST3_Plugin/tests/core/test_core.cpp`. Only our own code, without the VST3 SDK.

| Test | How |
|---|---|
| Delay line | Sends numbered samples through and compares each one with the sample from N earlier. Checks that it never allocates memory on the audio thread |
| Bar wrap | Compares the wait for the next bar with values worked out by hand, in 4/4 and 3/4, for 1, 2 and 4 bars. A wait that doesn't fit the buffer has to be 0, never part of a bar |
| Hub | Start and End on one channel find each other; copying or moving a track never erases another one's result; BYPASS keeps results |
| Ping measurement | Runs the test signal through known chains: a plain delay, a linear-phase filter, heavy distortion with inverted polarity, all-pass and minimum-phase filters. The measured delay has to match the known one |
| Phase Fix | Builds the filter for a chain with frequency-dependent delay. What is left against the dry signal has to be below -30 dB. Noise and moving chains have to be refused |
| Sidechain probe | Two keys burst in coded rounds, and a simulated compressor listens to one of them. The answer has to spell the right key |
| Switch Delay | A change of delay has to be a crossfade without a gap or click |

Proves the maths. Says nothing about how a host calls it.

## 2. Plug-in tests

`pdc_null_test`, in `VST3_Plugin/tests/vst3/`. Loads the real plug-in classes and calls them block by block, as Live does.
"Null" means: subtract what comes out from what should come out. Bit-exact means the difference is 0 in every sample.

| File | What it checks |
|---|---|
| `test_listener_audio.cpp` | Audio passes bit-exact in every role. Sines from 20 Hz to 19 kHz keep level and phase. Delays are exactly what the script asked for and what is reported to Live. Switching BYPASS and back leaves nothing behind |
| `test_ping_probe.cpp` | A whole ping from Start to End, also quiet ones, with pre-ringing, or without an answer. Results stay with their track. A lost ping doesn't mute a set for good. **Silence until the chain has rung out** (7a): feeds a 40 Hz tail after a ping and after the probe, and nothing above -60 dBFS may come out. Also covers a synth played while the set is stopped, an effect that never gets quiet, and pressing play. **Long hidden latency** (7d): arrivals at the edges of the search windows with several block sizes, a quiet chain, a Sync Point, what counts before and after `LONG` is confirmed, saving and loading, a linear-phase EQ with ringing, and a long effect that is switched off |
| `test_state_latency.cpp` | Settings from every older version still load. Many quick latency changes reach Live as one |
| `test_live_null.cpp` | `NULL` is the exact difference between corrected and uncorrected mix, stays safe with broken input (not-a-number, huge values) or a missing Control, and ignores rack-chain `Chain Ends` (also after reloading saved state) |
| `test_null_oracle.cpp` | A small host written only for this test mixes random tracks with random latencies, pans and block sizes (1 to 20000 samples), once with and once without the fix, also with 6000, 20000 and 32768 samples of confirmed hidden latency. The plug-in's `NULL` and `DIFF` have to match its result within 5e-7 |
| `test_master_ui.cpp` | The Control window: layout at every size, the analyzer, meters, version check, saved settings, the `LONG` badge, and `READ .ALS`: its explanations, and a click that goes to a stand-in for the script and back |

Proves the plug-in keeps its promises to a host that follows the rules. Live has rules of its own: see 7.

## 3. Steinberg validator

```bash
PDCFIXER_IPC_DIR=/tmp/pdcfixer-tests-ipc \
  ./VST3_Plugin/build-mac/bin/Release/validator VST3_Plugin/build-mac/VST3/Release/PDCFixer.vst3
```

Steinberg's own test program: 94 checks of the VST3 rules (busses, parameters, saving and loading, threads, windows).

## 4. Remote Script tests

`Remote_Script/tests/`, one file per topic. `live_mock.py`, a stand-in for Live's Python objects (tracks, racks, sends,
routings, the browser), lets the real script run without Live, also with odd behaviour seen in Live, such as resetting a new plug-in.

```bash
python3 -B -m unittest discover -s Remote_Script/tests     # all
python3 -B Remote_Script/tests/test_solver.py              # one topic
```

| Topic | What it checks | File |
|---|---|---|
| Listeners | They go to the right places, skip bare 0-effect audio tracks (unless keying a sidechain or needed to probe an unresolved hidden key) and 0-post-FX `Chain Start`s, survive edits, are upgraded without losing their state, and are removed completely | `test_solver.py`, `test_probe.py` |
| Delays | Worked-out examples for keys, groups, racks, `Audio To`, feedback and tracks that sidechain each other | `test_solver.py` |
| `MAX LATENCY` | Tempo-synced effects land on a bar line, LFO cycles of several bars too. Nothing waits for a bar while measuring | `test_solver.py` |
| `PING ALL` | Order, waiting for each result, repeated and missed pings, automated effects, restoring the playhead, and starting playback again only after the effects have rung out | `test_automation.py`, `test_solver.py` |
| Sidechain probe | Finds the key behind a hidden sidechain with every number of tracks, repeats unclear answers, never uses a track that reaches `Ext. Out` | `test_probe.py` |
| Saved set | Reads automation, sidechains, Track Delays and sends from an `.als`, and ignores a file that doesn't match the open set | `test_automation.py`, `test_routes.py` |
| `READ .ALS` | Off by default; while off, no `.als` is opened or even looked at, by the reader, `PING ALL` or after a restart; a file being read is closed at once when switched off; a choice that can't be read counts as off | `test_routes.py`, `test_automation.py` |
| `LONG` | Shown but not used until confirmed, measured again after the click, undone without a ping, forgotten when the latency is gone, the upgrade of older listeners | `test_solver.py`, `test_automation.py` |
| `NULL` data | Volume, pan, mute, solo, crossfader and sends as sent to the listeners | `test_null.py` |

## 5. Wiring tests

`Remote_Script/tests/test_wiring.py`. Holds a second, separate description of Live's delay compensation (`LiveTiming`),
which shares no code with the solver and looks only at the devices, the wiring and the delays that were set.

- **Named cases**: a kick in a Drum Rack as the key, hidden latency inside populated Drum Rack and Instrument Rack chains (skipping empty pads and stock-only chains, including `Sync Points` and `LONG`), compressors in parallel chains, ducked returns, keys from returns, sends between returns, `Pre FX` of groups and instruments, chains of the same name, and Live refusing to move a listener.
- **400 random sets** with groups, returns, racks in racks and every kind of tap. Each compressor has to be sample-exact, or have a warning with exactly the number of samples that remain.
- **Brute force**: in small random sets where the solver leaves something over, every combination of small delays is tried. If one of them lines everything up, the solver has failed.

Proves the solver is right if Live's rules are as described. Those come from 7.

## 6. Memory and thread checks

The programs of 1 and 2, built with the compiler's own checks. Run after every change to the C++ code, and after a
normal build, whose copy of the VST3 SDK they use.

```bash
for s in address,undefined thread; do
  cmake -S VST3_Plugin -B "/tmp/pdc-$s" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DFETCHCONTENT_SOURCE_DIR_VST3SDK="$PWD/VST3_Plugin/build-mac/_deps/vst3sdk-src" \
    -DCMAKE_CXX_FLAGS="-fsanitize=$s" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=$s"
  cmake --build "/tmp/pdc-$s" -j4 --target pdc_core_test pdc_null_test
  "/tmp/pdc-$s/pdc_core_test" && "/tmp/pdc-$s/pdc_null_test"
done
```

They find reads and writes outside of memory, undefined arithmetic, and two threads touching the same data unprotected.

## 7. Measuring Live itself

Ableton doesn't document how delay compensation treats sidechains, so it was measured in Live 12.4.17 at 44.1 kHz.

Method:
1. In a copy of a set, put a `PDCFixer Listener` as `Chain Start` on the source track, and more listeners set to known delays (150, 300, 400, 900 samples) where latency is wanted.
2. On another track, add a Compressor keyed from the source with **S/C Listen** on: its output is then the sidechain signal itself. A `Chain End` follows it.
3. Ping. The result is how late the sidechain hears the source at that tap.
4. Change one delay, routing or tap, and ping again.

| Question | Result |
|---|---|
| Is a sidechain tap compensated? | No. It hears the source as late as the source is at that point |
| `Post FX` or `Post Mixer`? | Same time. `Post Mixer` is silent when the track is |
| A tap inside a rack | Only the latency up to that place in that chain. The chains are level only behind the rack |
| `Pre FX` with an instrument | Behind the instrument, with its latency |
| When does a return start? | With the slowest track of the whole set, whether it sends there, is muted, or goes elsewhere |
| A send between returns | Counts once `Enable Send` is on, at any knob position. Silent before that |
| A track others play into with `Audio To` | Starts with the slowest of those tracks |
| Not measured yet | Groups, Track Delay, freeze and flatten |

> **This is not muted.** Here the test signal is meant to pass the Compressor, and nothing holds back what it leaves in a
> reverb. Turn the Main volume all the way down first, and don't do it with headphones on.

## 8. Trying a build in Live

By hand, on a copy of a set, for every change of what happens in Live:
1. Quit Live, run `./scripts/install_mac.sh`, open the copy, click `AUTO ADD LISTENERS`, then `PING ALL`.
2. It stays silent from the first ping until the status says it is done, also with reverbs and delays in the set. To see that instead of hearing it, save the copy with the Main volume all the way down and read the tracks' meters with the script's `meters` request.
3. The latencies are the known ones of the plug-ins, and a second `PING ALL` gives the same.
4. `LOG` shows no warning that isn't explained by the set. Live's `Log.txt` has no `RemoteScriptError`.
5. Play, and switch `BYPASS` on and off: ducking and drums stay tight with the fix on, without clicks.
6. `REMOVE ALL`, and look for listeners left behind, also inside racks.

## 9. Export comparison

[`scripts/verify_ab_export.py`](../scripts/verify_ab_export.py) compares two exports of *All Individual Tracks* from Live,
one with PDCFIX on and one with `BYPASS`:

```bash
pip install numpy scipy soundfile
python3 scripts/verify_ab_export.py --self-test
python3 scripts/verify_ab_export.py ab/on ab/bypass --key kick --ducked bass synth piano group
```

It measures how far each track moved, what is left after lining the two up, when the ducking starts after each kick
(in 0.5 ms steps), and the spectrum in 31 bands. The results in the [README](../README.md#proof--test-methodology-third-party-reproducible) come from it.
Synths whose oscillators start at a random phase never null, and need their phase locked.

### Freeze, flatten and export against playback (P1-1, not run yet)

On a copy of a set with one track of short clicks or drum hits through a plug-in that hides latency, after `PING ALL`:
1. Record the track's playback on a second audio track (`Audio From` that track, `Post Mixer`, monitoring `Off`), from 1.1.1.
2. Export that track from 1.1.1, then freeze it and take the file from the project's `Samples/Processed/Freeze` folder.
3. `python3 scripts/verify_ab_export.py --pair recorded.wav export.wav freeze.wav`

A lag of 0 means freeze and export use the same timing as playback. Any other number is how far they are off.
