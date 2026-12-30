# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""Reading a set, placing listeners, and the delays the solver gives them."""
import json
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    LISTENER, MockParam, MockRoutingType, MockRoutingChannel, MockChain, MockDevice, param, pval, psamples, listeners,
    by_pos, MockTrack, MockSong, MockBrowser, SurfaceCase, kick_bass_song)
import PDCFixer  # noqa: E402
from PDCFixer import constants, layout, null_monitor, params, sidechain, timing  # noqa: E402


class RemoteScriptTests(SurfaceCase):
    def test_portless_ipc_auto_insert_and_scan(self):
        surf = self.surface()
        ping = self.rpc({"cmd": "ping_bridge"})
        self.assertTrue(ping["ok"])
        self.assertEqual(ping["seq"], self._seq)

        self.insert(with_start=True)
        song = surf._mock_song
        self.assertEqual([d.name for d in song.tracks[0].devices], [LISTENER, "Compressor", LISTENER])
        self.assertEqual([d.name for d in song.tracks[1].devices], ["Operator", LISTENER, "Reverb", LISTENER])
        self.assertIn("PDCFixer Control", [d.name for d in song.master_track.devices])

        # Identity is persisted on the plug-in (Position param), not inferred from order
        self.assertEqual(pval(song.tracks[1].devices[1], "Position"), 0.5)
        self.assertEqual(pval(song.tracks[1].devices[3], "Position"), 0.0)

        scan = self.scan()
        self.assertEqual(scan["onCount"], 3)
        self.assertEqual(scan["pingCount"], 2)  # Synth has a Reverb: an impulse ping would measure its tail
        self.assertEqual([r["type"] for r in scan["rows"] if r["name"] == "Synth"], ["LOM"])
        self.assertEqual(pval(song.tracks[1].devices[1], "Role"), 1.0)  # passthrough Start: End ignores pings
        self.assertEqual(pval(song.tracks[0].devices[0], "Role"), 0.5)
        self.assertEqual(scan["missCount"], 0)
        self.assertEqual(scan["maxLat"], 320)
        self.assertEqual(psamples(song.tracks[1].devices[3], "Manual Latency"), 320)
        self.assertEqual(psamples(song.tracks[1].devices[3], "Pre-Start Latency"), 64)

        # No sidechain / synced devices: Snap to Bar adds NO delay anywhere (no blanket bar latency)
        self.scan(mode=1)
        for tr in song.tracks + [song.master_track]:
            for d in listeners(tr):
                self.assertEqual(pval(d, "Mode"), 0.0)
                self.assertEqual(psamples(d, "Align Delay"), 0)

        rem = self.rpc({"cmd": "remove_all"})
        self.assertEqual(rem["onCount"], 0)
        self.assertEqual([d.name for d in song.master_track.devices], ["PDCFixer Control"])

    def test_main_later_than_key_pads_post_fx_key(self):
        # Bass: Pro-Q (512) BEFORE a Compressor keyed from Kick Post FX -> duck would be 512 smp early.
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Pro-Q 3", latency=512),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k, sc_tap="Post FX"),
            MockDevice("Limiter", latency=128),
        ])
        self.surface(song)
        self.insert()
        self.assertEqual([d.name for d in bass.devices],
                         ["Serum", "Pro-Q 3", LISTENER, "Compressor", "Limiter", LISTENER])
        res = self.scan()
        sync = bass.devices[2]
        self.assertEqual(pval(sync, "Position"), 1.0)
        self.assertEqual(psamples(sync, "Align Delay"), 0)
        self.assertEqual(psamples(sync, "Manual Latency"), 512)
        kick_end = listeners(kick)[-1]
        self.assertEqual(psamples(kick_end, "Align Delay"), 512)  # key delayed to meet the main input
        self.assertEqual(psamples(bass.devices[-1], "Manual Latency"), 640)
        self.assertEqual(res["scAligned"], 1)
        self.assertIn("sidechain key(s) sample-aligned", res["status"])
        self.assertTrue(any("ALIGN +512" in r["name"] for r in res["rows"]))

    def test_key_later_than_main_pads_main_input(self):
        song, kick, bass = kick_bass_song(
            lambda k: [MockDevice("Serum", dev_type=1),
                       MockDevice("Compressor", class_name="CompressorDevice", sc_source=k, sc_tap="Post Mixer")],
            kick_devices=[MockDevice("Simpler", dev_type=1), MockDevice("Linear EQ", latency=1024)])
        self.surface(song)
        self.insert()
        self.scan()
        sync = by_pos(bass, 1.0)[0]
        self.assertEqual(psamples(sync, "Align Delay"), 1024)
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 0)

    def test_pre_fx_tap_cannot_be_delayed_warns(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Saturator", latency=300),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k, sc_tap="Pre FX"),
        ], kick_devices=[MockDevice("Simpler", dev_type=1), MockDevice("Clipper", latency=40)])
        self.surface(song)
        self.insert()
        res = self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 0)
        self.assertTrue(any("Pre FX" in w for w in res["warnings"]))

    def test_one_key_many_consumers(self):
        pad = MockTrack(13, "Pad", has_midi=True, has_audio=False)
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Pro-Q 3", latency=512),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k),
        ], extra=[pad])
        pad.devices = [MockDevice("Wavetable", dev_type=1), MockDevice("Chorus", latency=100),
                       MockDevice("Compressor", class_name="CompressorDevice", sc_source=kick)]
        self.surface(song)
        self.insert()
        res = self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 512)
        self.assertEqual(psamples(by_pos(pad, 1.0)[0], "Align Delay"), 412)
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 0)
        self.assertEqual(res["scAligned"], 2)

    def test_group_bus_input_latency_and_rack_prefix(self):
        grp = MockTrack(20, "Music", is_foldable=True)
        song, kick, bass = kick_bass_song(lambda k: [MockDevice("Serum", dev_type=1),
                                                     MockDevice("OTT", latency=300)], extra=[grp])
        bass.group_track = grp
        rack = MockDevice("Audio Effect Rack", class_name="AudioEffectGroupDevice", chains=[
            MockChain("Duck", [MockDevice("EQ Eight", class_name="Eq8", latency=100),
                               MockDevice("Compressor", class_name="CompressorDevice", sc_source=kick)]),
            MockChain("Dry", []),
        ])
        grp.devices = [rack]
        self.surface(song)
        self.insert()
        self.assertEqual([d.name for d in grp.devices], [LISTENER, "Audio Effect Rack", LISTENER])
        self.scan()
        # main = group input (Bass 300) + EQ inside the rack chain (100) = 400 -> Kick key padded by 400
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 400)

    def test_snap_to_bar_wraps_tempo_synced_ducker_only(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Pro-Q 3", latency=512),
            MockDevice("LFOTool", latency=0),
        ])
        self.surface(song)
        self.insert()
        res_lock = self.scan(mode=0)
        sync = by_pos(bass, 1.0)[0]
        self.assertEqual(pval(sync, "Mode"), 0.0)
        self.assertIn("MAX LATENCY", res_lock["status"])

        res = self.scan(mode=1)
        self.assertEqual(pval(sync, "Mode"), 1.0)            # plug-in wraps live with host tempo
        self.assertEqual(psamples(sync, "Manual Latency"), 512)
        self.assertEqual(psamples(sync, "Pre-Start Latency"), 0)
        self.assertEqual(psamples(sync, "Align Delay"), 0)
        self.assertEqual(res["maxLat"], 96000)                # 512 + 95488 = exactly 1 bar @ 120 BPM
        self.assertEqual(pval(listeners(kick)[-1], "Mode"), 0.0)
        self.assertEqual(timing.closest_bar_delay(512, 120.0, 48000.0, 4, 4), 95488)

    def test_nothing_waits_for_a_bar_while_measuring(self):
        song, _kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1), MockDevice("Pro-Q 3", latency=512), MockDevice("LFOTool")])
        surf = self.surface(song)
        self.insert(with_start=True)
        self.scan(mode=1)
        sync = by_pos(bass, 1.0)[0]
        self.assertEqual(pval(sync, "Mode"), 1.0)
        steps = 0
        self.rpc({"cmd": "ping_all", "mode": 1, "bypass": 0})
        while surf._scheduled and surf._is_pinging:
            self.assertEqual(pval(sync, "Mode"), 0.0)
            if steps == 5:
                self.scan(mode=1)  # the Control asks for the list now and then
            surf._scheduled.pop(0)()
            steps += 1
        self.assertGreater(steps, 10)
        self.assertEqual(pval(sync, "Mode"), 1.0)

        self.rpc({"cmd": "ping_all", "mode": 1, "bypass": 0})
        self.assertEqual(pval(sync, "Mode"), 0.0)
        self.rpc({"cmd": "stop"})
        surf.update_display()
        self.assertEqual(pval(sync, "Mode"), 1.0)

    def synced_pan(self, shown):
        pan = MockDevice("Auto Pan", class_name="AutoPan", params={"Amount": 1.0, "LFO Type": 1.0, "Sync Rate": 0.5})
        param(pan, "Sync Rate").str_for_value = lambda _v: shown
        return pan

    def test_max_latency_follows_long_lfo_cycles(self):
        for shown, tempo, grid, total, warns in (
                ("1/4", 120.0, 0.5, 96000, False), ("1 Bar", 120.0, 0.5, 96000, False),
                ("2 Bars", 120.0, 0.75, 192000, False), ("2", 120.0, 0.75, 192000, False),
                ("4 Bars", 200.0, 1.0, 230400, False),    # 4 bars fit the delay buffer at 200 BPM
                ("4 Bars", 120.0, 1.0, 96000, True),      # not at 120: one bar and a warning
                ("8 Bars", 120.0, 0.5, 96000, True)):
            song, _kick, bass = kick_bass_song(lambda k, s=shown: [
                MockDevice("Serum", dev_type=1), MockDevice("Pro-Q 3", latency=512), self.synced_pan(s)])
            song.tempo = tempo
            self.surface(song)
            self.insert()
            res = self.scan(mode=1)
            sync = by_pos(bass, 1.0)[0]
            self.assertEqual((shown, pval(sync, "Grid"), res["maxLat"]), (shown, grid, total))
            self.assertEqual(any("only snapped to one bar" in w for w in res["warnings"]), warns, shown)
            self.assertFalse(any("can't be snapped" in w for w in res["warnings"]), shown)
            self.scan(mode=0)
            self.assertEqual((pval(sync, "Mode"), pval(sync, "Grid")), (0.0, 0.5))
            self._surf.disconnect()

    def test_auto_pan_tremolo_modes(self):  # names as Live 12.4 shows them
        def device(mode, synced="2", sixteenth="16  / 16", amount=0.5):
            pan = MockDevice("Auto Pan-Tremolo", class_name="AutoPan2", params={
                "Mode": 0.0, "LFO Amount": amount, "LFO Mode": 0.4, "LFO Synced": 0.9, "LFO 16th": 0.9, "LFO Freq": 0.5})
            for name, shown in (("LFO Mode", mode), ("LFO Synced", synced), ("LFO 16th", sixteenth)):
                param(pan, name).str_for_value = lambda _v, s=shown: s
            return pan
        for args, synced, bars in (
                (("Synced",), True, 2), (("Synced", "1/16"), True, 1), (("Synced", "8"), True, 8),
                (("Triplet", "1/8"), True, 1), (("Triplet", "4"), True, 8), (("Dotted", "1/4"), True, 3),
                (("16th", "2", "16  / 16"), True, 1), (("16th", "2", "3  / 16"), True, 3),
                (("Frequency",), False, 1), (("Time",), False, 1)):
            dev = device(*args)
            self.assertEqual((args, sidechain._is_synced_ducker(dev), sidechain._cycle_bars(dev)), (args, synced, bars))
        self.assertFalse(sidechain._is_synced_ducker(device("Synced", amount=0.0)))
        song, _kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1), MockDevice("Pro-Q 3", latency=512), device("Synced")])
        self.surface(song)
        self.insert()
        self.assertEqual(self.scan(mode=1)["maxLat"], 192000)
        self.assertEqual(pval(by_pos(bass, 1.0)[0], "Grid"), 0.75)

    def test_bar_wrap_mirrors_the_plugin(self):  # same numbers as test_core.cpp
        w = timing.closest_bar_delay
        self.assertEqual(w(2048, 120.0, 48000.0, bars=2), 192000 - 2048)
        self.assertEqual(w(192000, 120.0, 48000.0, bars=2), 0)
        self.assertEqual(w(96000, 120.0, 48000.0, bars=2), 96000)
        self.assertEqual(w(2048, 120.0, 48000.0, bars=4), 93952)
        self.assertEqual(w(2048, 174.0, 44100.0, bars=4), 243310 - 2048)

    def test_state_sent_without_a_window(self):
        surf = self.surface()
        now = time.time() * 1000
        self.rpc({"cmd": "scan", "mode": 1, "bypass": 1, "ts": now - 3600 * 1000})  # left over from another session
        self.assertIsNone(surf._auto_state)
        self.rpc({"cmd": "scan", "mode": 1, "bypass": 1, "ts": now})
        self.assertEqual(surf._auto_state, (1, 1))

    def test_two_controls_are_warned_about(self):
        song, _kick, bass = kick_bass_song(lambda k: [MockDevice("Serum", dev_type=1)])
        self.surface(song)
        self.assertFalse(any("More than one" in w for w in self.scan()["warnings"]))
        bass.devices.append(MockDevice("PDCFixer Control"))
        self.assertTrue(any("More than one" in w for w in self.scan()["warnings"]))

    def test_master_sync_point_stays_in_playhead_sync(self):
        song, kick, bass = kick_bass_song(lambda k: [MockDevice("Serum", dev_type=1)])
        song.master_track.devices = [MockDevice("Pro-L 2", latency=300), MockDevice("LFOTool"),
                                     MockDevice("PDCFixer Control")]
        self.surface(song)
        self.insert()
        res = self.scan(mode=1)
        for d in listeners(song.master_track):
            self.assertEqual(pval(d, "Mode"), 0.0)
        self.assertTrue(any("Master stays in Min Latency" in w for w in res["warnings"]))

    def test_audio_to_device_sidechain_and_hidden_routing_warning(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Pro-Q 3", latency=256),
            MockDevice("Pro-C 2", latency=0),
        ])
        kick.output_routing_type = MockRoutingType("Bass", bass)
        kick.output_routing_channel = MockRoutingChannel("Pro-C 2 | Sidechain")
        hidden = MockTrack(14, "Vox", devices=[MockDevice("Trackspacer 2.5")])
        song.tracks.append(hidden)
        self.surface(song)
        self.insert()
        res = self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 256)
        self.assertTrue(any("Trackspacer" in w and "hidden" in w for w in res["warnings"]))

    def test_legacy_layout_migrates_and_bypass_covers_sync_points(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice(LISTENER),
            MockDevice("Pro-Q 3", latency=200),
            MockDevice(LISTENER),  # v0.2.3 put the End right before the ducker
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k),
        ])
        self.surface(song)
        res = self.scan()
        self.assertEqual([d.name for d in bass.devices], ["Serum", LISTENER, "Pro-Q 3", "Compressor", LISTENER])
        self.assertTrue(any("AUTO ADD" in w for w in res["warnings"]))
        self.insert(with_start=True)
        self.assertEqual([d.name for d in bass.devices],
                         ["Serum", LISTENER, "Pro-Q 3", LISTENER, "Compressor", LISTENER])
        self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 200)

        self.rpc({"cmd": "set_bypass", "bypass": 1, "mode": 0})
        for d in listeners(bass) + listeners(kick):
            self.assertEqual(pval(d, "Role"), 1.0)
        self.rpc({"cmd": "set_bypass", "bypass": 0, "mode": 0})
        roles = [pval(d, "Role") for d in listeners(bass)]
        self.assertEqual(roles, [0.5, 0.0, 0.0])

        ping = self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertTrue(ping["ok"])
        self._surf.pump()
        with open(os.path.join(self._tmp.name, "resp.json"), "r", encoding="utf-8") as f:
            after = json.load(f)
        self.assertFalse(after["busy"])

    def test_describe_is_read_only_diagnostics(self):
        surf = self.surface()
        self.insert()
        surf._auto_state = None
        res = self.rpc({"cmd": "describe"})
        self.assertTrue(res["ok"])
        synth = [t for t in res["tracks"] if t["name"] == "Synth"][0]
        names = [d["name"] for d in synth["devices"]]
        self.assertEqual(names, ["Operator", "Reverb", LISTENER])
        self.assertIn("Position", synth["devices"][-1]["params"])
        self.assertIsNone(surf._auto_state)  # describe carries no mode/bypass: it must not arm auto re-solve

    def test_ping_results_used_only_when_plausible(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k),
        ], kick_devices=[MockDevice("Simpler", dev_type=1), MockDevice("Saturator", latency=100)])
        ret = MockTrack(30, "A-Delay", devices=[MockDevice("Delay", class_name="Delay")])
        song.return_tracks = [ret]
        surf = self.surface(song)
        self.insert(with_start=True)
        kick_end = listeners(kick)[-1]
        # Ping found 40 smp the Saturator doesn't report: used for the key latency (140 -> pad the main by 140)
        T_meas = [p for p in kick_end.parameters if p.name == "Measured Latency"][0]
        T_meas.value = 140.0 / constants.MAX_MANUAL_LAT
        self.scan()
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 140)
        # An echo-sized "latency" (first repeat of a delay) is rejected and reported
        T_meas.value = (100.0 + 12000.0) / constants.MAX_MANUAL_LAT
        res = self.scan()
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 100)
        self.assertTrue(any("not used" in w for w in res["warnings"]))
        # Returns are never pinged; their Start is passthrough
        self.assertEqual(pval(listeners(ret)[0], "Role"), 1.0)
        ping = self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertIn("keep Live's timing", ping["status"])
        surf.pump()

    def phase_song(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k),
        ], kick_devices=[MockDevice("Simpler", dev_type=1), MockDevice("Tape", latency=100)])
        surf = self.surface(song)
        self.insert(with_start=True)
        return surf, song, kick, bass

    def test_phase_fix_measures_its_track_twice_and_nothing_else(self):
        surf, song, kick, _bass = self.phase_song()
        end = listeners(kick)[-1]
        pinged = []
        orig = surf._run_next_ping_step

        def step():
            if surf._ping_devices and surf._ping_stage == 0:
                pinged.append(surf._ping_devices[0][0])
            orig()

        surf._run_next_ping_step = step
        surf._probe_begin = lambda: self.fail("measuring one track must not start the sidechain probe")
        tid = layout._obj_key(kick)
        res = self.rpc({"cmd": "set_phase_fix", "track_id": tid, "on": True, "mode": 0, "bypass": 0})
        self.assertTrue(res["busy"])
        self.assertEqual(pval(end, "Phase Fix"), 1.0)
        self.assertFalse(self.rpc({"cmd": "set_phase_fix", "track_id": tid, "on": False})["ok"])  # still measuring
        surf.pump()
        self.assertEqual(pinged, [end, end])
        rows = dict((r["name"].split("  ")[0], r) for r in self.scan()["rows"])
        self.assertTrue(rows["Kick"]["phaseFix"])
        self.assertNotIn("phaseFix", rows["Bass"])
        # Off again: no new ping needed
        self.assertTrue(self.rpc({"cmd": "set_phase_fix", "track_id": tid, "on": False})["ok"])
        self.assertEqual(pval(end, "Phase Fix"), 0.0)
        self.assertFalse(surf._is_pinging)

    def test_phase_fix_is_not_for_the_main_and_warns_about_automation(self):
        surf, song, kick, _bass = self.phase_song()
        main_end = listeners(song.master_track)[-1]
        res = self.rpc({"cmd": "set_phase_fix", "track_id": layout._obj_key(song.master_track), "on": True})
        self.assertIn("Main", res["status"])
        self.assertEqual(pval(main_end, "Phase Fix"), 0.0)
        self.assertFalse(surf._is_pinging)
        # one that is already on (older set) can be switched off
        param(main_end, "Phase Fix").value = 1.0
        self.assertTrue(self.rpc({"cmd": "set_phase_fix", "track_id": layout._obj_key(song.master_track), "on": False})["ok"])
        self.assertEqual(pval(main_end, "Phase Fix"), 0.0)

        cutoff = MockParam("Frequency", 0.0, 1.0, 0.5)
        cutoff.automation_state = 1
        tape = [d for d in kick.devices if d.name == "Tape"][0]
        tape.parameters = list(tape.parameters) + [cutoff]
        self.assertFalse(any("automated" in w for w in self.scan()["warnings"]))
        param(listeners(kick)[-1], "Phase Fix").value = 1.0
        self.assertTrue(any("'Tape' is automated" in w for w in self.scan()["warnings"]))

    def test_phase_fix_delay_counts_as_track_latency(self):
        _surf, _song, kick, bass = self.phase_song()
        end = listeners(kick)[-1]
        # hidden 2000 smp + 900 smp the phase filter adds: over the ping limit alone, fine with Phase Fix on
        param(end, "Measured Latency").value = (100.0 + 2900.0) / constants.MAX_MANUAL_LAT
        self.assertTrue(any("not used" in w for w in self.scan()["warnings"]))
        param(end, "Phase Fix").value = 1.0
        self.assertFalse(any("not used" in w for w in self.scan()["warnings"]))
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 3000)

    def test_long_hidden_latency_counts_once_confirmed(self):
        surf, _song, kick, bass = self.phase_song()
        tid, end, sync = layout._obj_key(kick), listeners(kick)[-1], by_pos(bass, 1.0)[0]
        measured = param(end, "Measured Latency")
        measured.value = 6100.0 / constants.MAX_MANUAL_LAT  # 100 reported, 6000 hidden

        def row():
            return next(r for r in self.scan()["rows"] if r["trackId"] == tid)
        self.assertEqual((row()["long"], row().get("longOn")), (6000, None))
        self.assertEqual(psamples(sync, "Align Delay"), 100)
        res = self.rpc({"cmd": "set_long_latency", "track_id": tid, "samples": 6000, "mode": 0, "bypass": 0})
        self.assertTrue(res["busy"])  # measures it again
        self.assertFalse(self.rpc({"cmd": "set_long_latency", "track_id": tid, "samples": 0})["ok"])
        surf.pump()
        self.assertEqual((row()["long"], row()["longOn"]), (6000, True))
        self.assertFalse(any("not used" in w for w in self.scan()["warnings"]))
        self.assertEqual(psamples(sync, "Align Delay"), 6100)
        # A little more is still the same thing, much more has to be confirmed again
        for hidden, used in ((6000 + constants.LONG_TOLERANCE, True), (6001 + constants.LONG_TOLERANCE, False)):
            measured.value = (100.0 + hidden) / constants.MAX_MANUAL_LAT
            self.assertEqual((row()["long"], row().get("longOn", False)), (hidden, used))
        measured.value = 6100.0 / constants.MAX_MANUAL_LAT
        # Taken back: no new ping, Live's timing again, and the question is asked again
        self.assertTrue(self.rpc({"cmd": "set_long_latency", "track_id": tid, "samples": 0})["ok"])
        self.assertFalse(surf._is_pinging)
        self.assertEqual((row()["long"], row().get("longOn")), (6000, None))
        self.assertEqual(psamples(sync, "Align Delay"), 100)

    def test_confirmed_long_latency_is_forgotten_when_it_is_gone(self):
        for arrives, left in ((True, 0), (False, 6000)):  # a ping that finds nothing says nothing about it
            surf, _song, kick, _bass = self.phase_song()
            end = listeners(kick)[-1]
            allowed = param(end, "Long Latency")
            allowed.value = 6000.0 / constants.MAX_LONG_UNREPORTED
            orig = surf._run_next_ping_step

            def step():
                if arrives and surf._ping_devices and surf._ping_devices[0][0] is end and surf._ping_stage == 3:
                    param(end, "Measured Latency").value = 140.0 / constants.MAX_MANUAL_LAT
                    param(end, "Match Count").value += 1.0 / constants.MAX_MATCH_COUNT
                orig()
            surf._run_next_ping_step = step
            self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
            surf.pump()
            self.assertEqual(int(round(pval(end, "Long Latency") * constants.MAX_LONG_UNREPORTED)), left)
            surf.disconnect()

    def test_long_latency_needs_a_listener_that_has_it(self):
        _surf, _song, kick, _bass = self.phase_song()
        end = listeners(kick)[-1]
        param(end, "Phase Fix").value = 1.0
        end.parameters = [p for p in end.parameters if p.name != "Long Latency"]  # set saved before v0.4.4
        param(end, "Measured Latency").value = 2900.0 / constants.MAX_MANUAL_LAT
        # (over 2048 only because of what Phase Fix adds: that is no LONG)
        self.assertNotIn("long", next(r for r in self.scan()["rows"] if r["trackId"] == layout._obj_key(kick)))
        res = self.rpc({"cmd": "set_long_latency", "track_id": layout._obj_key(kick), "samples": 6000})
        self.assertIn("AUTO ADD LISTENERS", res["status"])
        self.insert()
        self.assertNotIn(end, kick.devices)

    def test_phase_fix_needs_a_listener_that_has_it(self):
        _surf, _song, kick, _bass = self.phase_song()
        end = listeners(kick)[-1]
        end.parameters = [p for p in end.parameters if p.name != "Phase Fix"]  # set saved before v0.4.2
        res = self.rpc({"cmd": "set_phase_fix", "track_id": layout._obj_key(kick), "on": True})
        self.assertIn("AUTO ADD LISTENERS", res["status"])
        self.insert()
        self.assertNotIn(end, kick.devices)
        self.assertEqual(pval(by_pos(kick, 0.0)[0], "Phase Fix"), 0.0)

    def test_instrument_rack_with_reverb_before_start_is_still_pinged(self):
        rack = MockDevice("Drum Rack", dev_type=1, class_name="DrumGroupDevice", latency=131, chains=[
            MockChain("Clap", [MockDevice("Simpler", dev_type=1), MockDevice("Reverb", class_name="Reverb")])])
        drums = MockTrack(4, "Drums", has_midi=True, has_audio=False,
                          devices=[rack, MockDevice("EQ Eight", class_name="Eq8")])
        song = MockSong([drums])
        self.surface(song)
        self.insert(with_start=True)
        res = self.scan()
        self.assertEqual([r["type"] for r in res["rows"] if r["name"] == "Drums"], ["PING"])
        self.assertEqual(pval(listeners(drums)[0], "Role"), 0.5)

    def test_sample_accurate_param_writes(self):
        p = MockParam("Align Delay", 0.0, 1.0, 100.0 / constants.MAX_DELAY_SAMPLES)
        params._set_samples(p, 101, constants.MAX_DELAY_SAMPLES)
        self.assertEqual(int(round(p.value * constants.MAX_DELAY_SAMPLES)), 101)

    def test_alignment_follows_edits_without_control_window(self):
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k),
        ])
        surf = self.surface(song)
        self.insert()
        self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 0)
        # User adds a latent EQ before the ducker while the Control UI is closed (no more requests)
        bass.devices.insert(1, MockDevice("Pro-Q 3", latency=700))
        surf._last_solve_ts = 0.0
        surf.update_display()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 700)
        # After REMOVE ALL the script stops touching the set
        self.rpc({"cmd": "remove_all", "mode": 0, "bypass": 0})
        self.assertIsNone(surf._auto_state)

    def test_feedback_key_is_skipped(self):
        grp = MockTrack(30, "Drums", is_foldable=True)
        song, kick, bass = kick_bass_song(lambda k: [MockDevice("Serum", dev_type=1)], extra=[grp])
        kick.group_track = grp
        kick.devices.append(MockDevice("Compressor", class_name="CompressorDevice", sc_source=grp))
        self.surface(song)
        self.insert()
        res = self.scan()
        self.assertTrue(any("feedback" in w for w in res["warnings"]))


class LiveQuirkTests(SurfaceCase):
    """Regression for what Live 12.4 did to a real set (Vibrations - Rain Or Shine): inserting a Sync Point
    reset the Start listener created one step earlier on the same track, which then got re-tagged as a
    spare Sync Point and the track lost its Start."""

    def setUp(self):
        super().setUp()
        MockBrowser.live_quirks = True

    def tearDown(self):
        MockBrowser.live_quirks = False
        super().tearDown()

    def test_fresh_listener_reset_by_live_keeps_its_role(self):
        drums = MockTrack(4, "Drums", has_midi=True, has_audio=False,
                          devices=[MockDevice("Drum Rack", dev_type=1, latency=131)])
        amb = MockTrack(0, "Ambience", devices=[
            MockDevice("Quick EQ", class_name="AudioEffectGroupDevice"), MockDevice("Auto Filter"),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=drums)])
        amb.view.selected_device = amb.devices[-1]
        song = MockSong([amb, drums])
        surf = self.surface(song)
        self.insert(with_start=True)
        self.assertEqual([d.name for d in amb.devices],
                         [LISTENER, "Quick EQ", "Auto Filter", LISTENER, "Compressor", LISTENER])
        self.assertEqual([pval(d, "Position") for d in listeners(amb)], [0.5, 1.0, 0.0])
        self.assertEqual([pval(d, "Role") for d in listeners(amb)], [0.5, 0.0, 0.0])
        self.assertEqual(psamples(listeners(amb)[1], "Align Delay"), 131)
        res = self.scan()
        self.assertEqual(res["pingCount"], 2)  # Ambience, Master (Drums has 0 post-instrument FX: End only)
        self.assertEqual(len(listeners(drums)), 1)
        # Live resets the freshest listener again on a later edit: the background re-solve repairs it.
        for prm in listeners(amb)[-1].parameters:
            prm.value = 0.0
        listeners(amb)[0].parameters[0].value = 0.0  # Role of the Start reset too
        surf._last_solve_ts = 0.0
        surf.update_display()
        self.assertEqual([pval(d, "Role") for d in listeners(amb)], [0.5, 0.0, 0.0])
        self.assertEqual([pval(d, "Position") for d in listeners(amb)], [0.5, 1.0, 0.0])


class RoadmapEdgeCaseTests(SurfaceCase):
    """P0-2 (send/return nulling & Return->Audio uncompensated loop warning),
    P0-3 (group device approximate null flag), and P1-3 (Delay Comp off & External devices)."""

    def test_linear_and_nonlinear_returns_and_return_loop_warning(self):
        ret_lin = MockTrack(30, "A-EQ", devices=[MockDevice("EQ Eight", class_name="Eq8", latency=100)])
        ret_verb = MockTrack(31, "B-Verb", devices=[MockDevice("Reverb", class_name="Reverb", latency=200)])
        tr1 = MockTrack(1, "Synth", devices=[MockDevice("Comp", latency=500)])
        tr1.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, 1.0), MockParam("Send B", 0.0, 1.0, 0.0)]
        tr2 = MockTrack(2, "Pad", devices=[MockDevice("Comp", latency=100)])
        tr2.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, 0.0), MockParam("Send B", 0.0, 1.0, 1.0)]
        tr2.current_monitoring_state = 0
        tr2.input_routing_type = MockRoutingType("A-EQ", ret_lin)
        tr2.input_routing_channel = MockRoutingChannel("Post Mixer")

        song = MockSong([tr1, tr2])
        song.return_tracks = [ret_lin, ret_verb]
        self.surface(song)
        self.insert(with_start=True)
        param(listeners(tr1)[-1], "Measured Latency").value = 540.0 / constants.MAX_MANUAL_LAT
        param(listeners(tr2)[-1], "Measured Latency").value = 140.0 / constants.MAX_MANUAL_LAT

        res = self.scan()
        rows = {r["name"].split("  [")[0]: r for r in res["rows"]}
        # tr1 sends to linear EQ return -> sends route emitted at A-EQ's nullDelay (400 = 540 - 140... wait max=540, ret_lin=540+100=640 -> ret_lin nullDelay=0)
        self.assertIn("sends", rows["Synth"])
        self.assertFalse(rows["Synth"].get("approx", False))
        # tr2 sends to Reverb return with unreported latency -> flagged approx + warning
        self.assertTrue(rows["Pad"].get("approx", False))
        self.assertTrue(any("send path not nulled" in w for w in res["warnings"]))
        # Return A-EQ feeds Pad while sends are active -> Live PDC loop warning
        self.assertTrue(any("disables PDC on this loop" in w for w in res["warnings"]))

    def test_group_nontransparent_devices_flag_approx_null(self):
        grp = MockTrack(20, "Bus", is_foldable=True, devices=[MockDevice("Saturator", class_name="Saturator")])
        tr = MockTrack(21, "Lead", devices=[MockDevice("EQ", latency=100)])
        tr.group_track = grp
        song = MockSong([grp, tr])
        self.surface(song)
        self.insert(with_start=True)
        param(listeners(tr)[-1], "Measured Latency").value = 150.0 / constants.MAX_MANUAL_LAT
        res = self.scan()
        rows = {r["name"].split("  [")[0]: r for r in res["rows"]}
        self.assertTrue(rows["Lead"].get("approx", False))
        self.assertTrue(rows["[GRP] Bus"].get("approx", False))
        self.assertTrue(any("group track holds audio FX" in w for w in res["warnings"]))

    def test_delay_comp_off_and_external_instrument_warnings(self):
        tr = MockTrack(1, "HW Synth", devices=[MockDevice("External Instrument", class_name="ExternalInstrument", latency=0)])
        song = MockSong([tr])
        song.delay_compensation = False
        self.surface(song)
        self.insert(with_start=False)
        res = self.scan()
        self.assertTrue(any("Delay Compensation is OFF" in w for w in res["warnings"]))
        self.assertTrue(any("External Instrument" in w for w in res["warnings"]))

    def test_all_ableton_sample_rates_supported(self):
        for sr in constants._STANDARD_RATES:
            bar = int(round(2.0 * sr))  # 120 BPM, 4/4
            wrap = timing.closest_bar_delay(1000, 120.0, sr, 4, 4)
            need = bar - (1000 % bar)
            # A wrap that doesn't fit the delay buffer is skipped: a partial bar lines up with nothing
            self.assertEqual(wrap, need if need <= constants.MAX_DELAY_SAMPLES else 0)
            tr = MockTrack(1, "Track", devices=[MockDevice("EQ", latency=100)])
            tr.devices[0].latency_in_ms = 100.0 * 1000.0 / sr
            song = MockSong([tr])
            surf = self.surface(song)
            res = self.rpc({"cmd": "scan", "mode": 0, "bypass": 0, "sr": sr})
            self.assertTrue(res["ok"])
            self.assertEqual(surf._sample_rate, sr)
            self._surf.disconnect()
            self._surf = None


class ReviewFixTests(SurfaceCase):
    def rows(self, res):
        return {r["name"].split("  [")[0]: r for r in res["rows"]}

    def test_audio_to_bus_track_feeds_it_and_carries_its_fader(self):
        bus = MockTrack(2, "Bus", devices=[MockDevice("EQ", latency=0)])
        src = MockTrack(1, "Src", devices=[MockDevice("Limiter", latency=2000)])
        src.output_routing_type = MockRoutingType("Bus", bus)
        src.output_routing_channel = MockRoutingChannel("Track In")
        self.surface(MockSong([src, bus]))
        self.scan()
        nodes = self._surf._last_model.nodes
        by_name = {n.track.name: n for n in nodes}
        self.assertIn(by_name["Src"].key, by_name["Bus"].children)
        self.assertEqual(self._surf._last_model.out(by_name["Bus"]), 2000)
        bus.mute = True
        self.assertEqual(null_monitor._effective_mix_matrix(by_name["Src"]), (0.0, 0.0, 0.0, 0.0))
        src.output_routing_channel = MockRoutingChannel("EQ | Sidechain")
        bus.mute = False
        self.assertEqual(null_monitor._effective_mix_matrix(by_name["Src"]), (0.0, 0.0, 0.0, 0.0))

    def test_send_residual_uses_the_sending_tracks_delay(self):
        ret = MockTrack(30, "A-EQ", devices=[MockDevice("EQ Eight", class_name="Eq8", latency=100)])
        tr1 = MockTrack(1, "Synth", devices=[MockDevice("Comp", latency=500)])
        tr2 = MockTrack(2, "Late", devices=[MockDevice("Comp", latency=900)])
        tr1.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, 1.0)]
        tr2.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, 0.0)]
        song = MockSong([tr1, tr2])
        song.return_tracks = [ret]
        self.surface(song)
        self.insert()
        rows = self.rows(self.scan())
        self.assertEqual(rows["Synth"]["sends"][0][0], rows["Synth"]["nullDelay"])

    def test_keyed_devices_called_sidechain_are_not_tempo_synced(self):
        kick = MockTrack(9, "Kick")
        keyed = MockDevice("Sidechain", class_name="CompressorDevice", sc_source=kick)
        rack = MockDevice("Sidechain", class_name="AudioEffectGroupDevice", chains=[])
        hidden = MockDevice("Pro-C 3 Sidechain")
        for dev in (keyed, rack, hidden):
            self.assertFalse(sidechain._is_synced_ducker(dev), dev.class_name)
        self.assertTrue(sidechain._is_synced_ducker(MockDevice("Duck")))
        self.assertTrue(sidechain._is_synced_ducker(MockDevice("ShaperBox 3")))
        pan = MockDevice("Auto Pan", class_name="AutoPan", params={"LFO Type": 1.0, "Amount": 0.5})
        self.assertTrue(sidechain._is_synced_ducker(pan))
        midi = MockDevice("MidiShaper", dev_type=4)
        self.assertFalse(sidechain._is_time_critical(midi, sidechain._tc_info(midi, {})))

    def test_third_party_reverbs_keep_lives_timing(self):
        for name in ("ValhallaRoom", "UAD Pure Plate", "UAD Capitol Chambers", "Lexicon 224", "EMT 140"):
            self.assertTrue(layout._is_time_based(MockDevice(name)), name)
        for name in ("Vocal Template", "Marshall Plexi", "LA-2A"):
            self.assertFalse(layout._is_time_based(MockDevice(name)), name)

    def test_tracks_sidechaining_each_other_settle_with_a_warning(self):
        a = MockTrack(1, "A")
        b = MockTrack(2, "B")
        a.devices = [MockDevice("Compressor", class_name="CompressorDevice", sc_source=b),
                     MockDevice("Limiter", latency=500)]
        b.devices = [MockDevice("Compressor", class_name="CompressorDevice", sc_source=a),
                     MockDevice("Limiter", latency=500)]
        self.surface(MockSong([a, b]))
        self.insert()
        res = self.scan()
        self.assertTrue(any("sidechain each other" in w for w in res["warnings"]))
        self.assertLess(max(self._surf._last_model.p.values()), 1000)

    def test_deleted_track_does_not_stop_the_mixer_push(self):
        class Gone(MockTrack):
            dead = False

            def __getattribute__(self, name):
                if name in ("output_routing_type", "group_track", "mixer_device") and Gone.dead:
                    raise RuntimeError("deleted")
                return MockTrack.__getattribute__(self, name)

        song = MockSong([Gone(1, "Old", devices=[MockDevice("EQ")])])
        self.surface(song)
        self.scan()
        Gone.dead = True
        self._surf._mixer_dirty = True
        self._surf._flush_mixer_gains()
        self.assertFalse(self._surf._mixer_dirty)
        Gone.dead = False

    def test_playback_resumes_after_the_effects_have_rung_out(self):
        song = MockSong([MockTrack(1, "T", devices=[MockDevice("EQ")])])
        surf = self.surface(song)
        self.insert(with_start=True)
        waits = []
        surf.schedule_message = lambda ticks, cb: (waits.append((ticks, cb)), surf._scheduled.append(cb))
        for stop in (False, True):
            song.is_playing = True
            self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
            self.assertFalse(song.is_playing)
            while surf._is_pinging:
                surf._scheduled.pop(0)()
            self.assertFalse(song.is_playing)
            self.assertGreaterEqual(waits[-1][0] * constants.TICK_S, 1.5)
            if stop:
                self.rpc({"cmd": "stop"})
            surf.pump()
            self.assertEqual(song.is_playing, not stop)

    def test_meters_can_be_read_during_a_ping(self):
        a, b = MockTrack(1, "A", devices=[MockDevice("EQ")]), MockTrack(2, "MIDI")
        a.output_meter_level = 0.25
        surf = self.surface(MockSong([a, b]))
        self.insert(with_start=True)
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        left = len(surf._scheduled)
        res = self.rpc({"cmd": "meters"})
        self.assertEqual((res["levels"], res["busy"], len(surf._scheduled)), ([["A", 0.25]], True, left))

    def test_second_ping_is_ignored_while_one_runs(self):
        self.surface(MockSong([MockTrack(1, "T", devices=[MockDevice("EQ")])]))
        self.scan()
        self._surf._is_pinging = True
        queued = getattr(self._surf, "_ping_devices", None)
        res = self._surf._cmd_ping_all()
        self.assertTrue(res["busy"])
        self.assertIs(getattr(self._surf, "_ping_devices", None), queued)
        self.assertTrue(self._surf._cmd_auto_insert()["busy"])
        self._surf._is_pinging = False

    def test_group_routed_to_ext_out_is_never_probed(self):
        group = MockTrack(5, "Grp")
        group.output_routing_type = MockRoutingType("Ext. Out")
        child = MockTrack(6, "Child")
        child.group_track = group
        self.assertTrue(sidechain._reaches_ext_out(child, []))
        ret = MockTrack(30, "Cue Ret")
        ret.output_routing_type = MockRoutingType("Ext. Out")
        sender = MockTrack(7, "Sender")
        sender.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, 1.0)]
        self.assertTrue(sidechain._reaches_ext_out(sender, [ret]))
        self.assertFalse(sidechain._reaches_ext_out(MockTrack(8, "Plain"), [ret]))

    def test_bare_audio_tracks_and_zero_post_fx_tracks_skip_unneeded_listeners(self):
        bounce = MockTrack(1, "Bounce")
        riser = MockTrack(2, "RISER")
        kickduck = MockTrack(3, "kickduck")
        feeder = MockTrack(4, "Feeder")
        bus = MockTrack(5, "Bus", is_foldable=True)
        feeder.group_track = bus
        midi_dry = MockTrack(6, "Piano", has_midi=True, has_audio=False,
                             devices=[MockDevice("Simpler", dev_type=1)])
        bass = MockTrack(7, "Bass", devices=[
            MockDevice("Pro-Q 4", latency=500),
            MockDevice("Comp1", class_name="CompressorDevice", sc_source=kickduck),
            MockDevice("Comp2", class_name="CompressorDevice", sc_source=bus, sc_tap="Pre FX"),
        ])
        song = MockSong([bounce, riser, kickduck, feeder, bus, midi_dry, bass])
        surf = self.surface(song)
        # Saved set resolved Pro-Q 4 as having no sidechain key -> Bounce & RISER need 0 listeners
        surf._saved_keys[layout._obj_key(bass.devices[0])] = []
        self.insert(with_start=True)
        res = self.scan()
        self.assertEqual(res["missCount"], 0)
        self.assertEqual(len(listeners(bounce)), 0)
        self.assertEqual(len(listeners(riser)), 0)
        # kickduck (direct key), Feeder (feeds Pre FX-tapped Bus), Bus (0-FX group), Piano (0-post-FX MIDI): End only
        for tr in (kickduck, feeder, bus, midi_dry):
            self.assertEqual(len(listeners(tr)), 1, tr.name)
            self.assertEqual(pval(listeners(tr)[0], "Position"), 0.0, tr.name)
        self.assertEqual(psamples(listeners(kickduck)[0], "Align Delay"), 500)
        self.assertEqual(psamples(listeners(feeder)[0], "Align Delay"), 500)

        # With READ .ALS off / unresolved hidden sidechain (e.g. unsaved Compactor), bare tracks get End to probe
        compactor = MockDevice("kHs Compactor", latency=100)
        bass.devices.append(compactor)
        self.assertGreater(self.scan()["missCount"], 0)
        self.insert(with_start=True)
        self.assertEqual(len(listeners(bounce)), 1)
        self.assertEqual(pval(listeners(bounce)[0], "Position"), 0.0)


if __name__ == "__main__":
    unittest.main()
