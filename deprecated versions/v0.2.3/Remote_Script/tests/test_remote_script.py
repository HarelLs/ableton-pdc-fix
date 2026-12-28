import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
import PDCFixer  # noqa: E402

LISTENER = PDCFixer.LISTENER_NAME


class MockParam:
    def __init__(self, name, mn=0.0, mx=1.0, value=0.0):
        self.name = name
        self.min = mn
        self.max = mx
        self.value = value


class MockRoutingType:
    def __init__(self, display_name, attached_object=None):
        self.display_name = display_name
        self.attached_object = attached_object


class MockRoutingChannel:
    def __init__(self, display_name):
        self.display_name = display_name


class MockChain:
    def __init__(self, name, devices):
        self.name = name
        self.devices = list(devices)


class MockDevice:
    def __init__(self, name, dev_type=2, class_name="PluginDevice", latency=0,
                 sc_source=None, sc_tap="Post FX", sc_on=True, chains=None, params=None):
        self.name = name
        self.class_display_name = name
        self.type = dev_type
        self.class_name = class_name
        self.latency_in_samples = latency
        self.latency_in_ms = latency / 48.0
        self.can_have_chains = chains is not None
        self.chains = list(chains or [])
        self.return_chains = []
        if class_name == "CompressorDevice":
            self.input_routing_type = MockRoutingType(
                "1-" + sc_source.name if sc_source is not None else "No Input", sc_source)
            self.input_routing_channel = MockRoutingChannel(sc_tap if sc_source is not None else "")
        if name == LISTENER:
            self.parameters = [
                MockParam("Role", 0.0, 1.0, 0.0),
                MockParam("Channel", 0.0, 1.0, 0.0),
                MockParam("Mode", 0.0, 1.0, 0.0),
                MockParam("Grid", 0.0, 1.0, 0.5),
                MockParam("Manual Latency", 0.0, 1.0, 0.0),
                MockParam("Ping / Ping All", 0.0, 1.0, 0.0),
                MockParam("Measured Latency", 0.0, 1.0, 0.0),
                MockParam("Pre-Start Latency", 0.0, 1.0, 0.0),
                MockParam("Align Delay", 0.0, 1.0, 0.0),
                MockParam("Position", 0.0, 1.0, 0.0),
            ]
        else:
            self.parameters = [MockParam("Device On", 0.0, 1.0, 1.0)]
            if class_name == "CompressorDevice":
                self.parameters.append(MockParam("S/C On", 0.0, 1.0, 1.0 if sc_on else 0.0))
            for pn, pv in (params or {}).items():
                self.parameters.append(MockParam(pn, 0.0, 1.0, pv))


def pval(dev, name):
    return [p.value for p in dev.parameters if p.name == name][0]


def psamples(dev, name):
    mx = PDCFixer.MAX_DELAY_SAMPLES if name == "Align Delay" else PDCFixer.MAX_MANUAL_LAT
    return int(round(pval(dev, name) * mx))


def listeners(track):
    return [d for d in track.devices if d.name == LISTENER]


def by_pos(track, pos_norm):
    return [d for d in listeners(track) if abs(pval(d, "Position") - pos_norm) < 1e-9]


class MockTrackView:
    def __init__(self):
        self.device_insert_mode = 0


class MockMixer:
    def __init__(self):
        self.sends = []


class MockTrack:
    def __init__(self, ptr, name, has_midi=False, has_audio=True, is_foldable=False, devices=None):
        self._live_ptr = ptr
        self.name = name
        self.has_midi_input = has_midi
        self.has_audio_input = has_audio
        self.has_audio_output = True
        self.is_foldable = is_foldable
        self.mute = False
        self.group_track = None
        self.devices = list(devices or [])
        self.view = MockTrackView()
        self.mixer_device = MockMixer()
        self.current_monitoring_state = 1

    def delete_device(self, idx):
        del self.devices[idx]


class MockSongView:
    def __init__(self, tracks):
        self.selected_track = tracks[0]


class MockSong:
    def __init__(self, tracks=None):
        self.tracks = tracks if tracks is not None else [
            MockTrack(1, "Audio 1", devices=[MockDevice("Compressor", latency=128)]),
            MockTrack(2, "Synth", has_midi=True, has_audio=False,
                      devices=[MockDevice("Operator", dev_type=1, latency=64), MockDevice("Reverb", latency=256)]),
        ]
        self.return_tracks = []
        self.master_track = MockTrack(999, "Master", devices=[MockDevice("PDCFixer Control")])
        self.view = MockSongView(self.tracks)
        self.is_playing = False
        self.tempo = 120.0
        self.signature_numerator = 4
        self.signature_denominator = 4

    def stop_playing(self):
        self.is_playing = False

    def start_playing(self):
        self.is_playing = True

    def move_device(self, dev, target_track, pos):
        cur = target_track.devices.index(dev)
        target_track.devices.pop(cur)
        ins_pos = pos - 1 if cur < pos else pos
        ins_pos = max(0, min(len(target_track.devices), ins_pos))
        target_track.devices.insert(ins_pos, dev)


class MockBrowserItem:
    def __init__(self, name, is_loadable=False, children=None):
        self.name = name
        self.is_loadable = is_loadable
        self.children = list(children or [])


class MockBrowser:
    def __init__(self, song):
        self._song = song
        self.plugins = MockBrowserItem("Plug-Ins", children=[
            MockBrowserItem("VST3", children=[
                MockBrowserItem("HL-Plugins", children=[
                    MockBrowserItem("PDCFixer Control", is_loadable=True),
                    MockBrowserItem(LISTENER, is_loadable=True),
                ])
            ])
        ])

    live_quirks = False  # emulate observed Live 12 behaviour (see LiveQuirkTests)

    def load_item(self, item):
        tr = self._song.view.selected_track
        dev = MockDevice(item.name)
        if not self.live_quirks:
            tr.devices.append(dev)
            return
        # Live: the next change to a track resets the plug-in created by the previous load to its defaults.
        fresh = getattr(tr, "_fresh_plugin", None)
        if fresh is not None and fresh in tr.devices:
            for prm in fresh.parameters:
                prm.value = 0.5 if prm.name == "Grid" else 0.0
        # Live inserts right after the selected device and selects the new one.
        sel = getattr(tr.view, "selected_device", None)
        idx = tr.devices.index(sel) + 1 if sel in tr.devices else len(tr.devices)
        tr.devices.insert(idx, dev)
        tr.view.selected_device = dev
        tr._fresh_plugin = dev


class MockApp:
    def __init__(self, song):
        self.browser = MockBrowser(song)


class TestableSurface(PDCFixer.PDCFixerControlSurface):
    def __init__(self, song=None):
        self._mock_song = song or MockSong()
        self._mock_app = MockApp(self._mock_song)
        self._scheduled = []
        super().__init__(None)

    def song(self):
        return self._mock_song

    def application(self):
        return self._mock_app

    def schedule_message(self, ticks, cb):
        self._scheduled.append(cb)

    def pump(self):
        while self._scheduled:
            cb = self._scheduled.pop(0)
            cb()


class SurfaceCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        os.environ["PDCFIXER_IPC_DIR"] = self._tmp.name
        self._surf = None
        self._seq = 0

    def tearDown(self):
        if self._surf is not None:
            self._surf.disconnect()
        os.environ.pop("PDCFIXER_IPC_DIR", None)
        self._tmp.cleanup()

    def surface(self, song=None):
        self._surf = TestableSurface(song)
        return self._surf

    def rpc(self, payload):
        self._seq += 1
        msg = dict(payload)
        msg["seq"] = self._seq
        with open(os.path.join(self._tmp.name, "req.json"), "w", encoding="utf-8") as f:
            json.dump(msg, f)
        self._surf.update_display()
        with open(os.path.join(self._tmp.name, "resp.json"), "r", encoding="utf-8") as f:
            return json.load(f)

    def insert(self, with_start=False, mode=0):
        res = self.rpc({"cmd": "auto_insert", "with_start": with_start, "mode": mode, "bypass": 0, "sr": 48000})
        self.assertTrue(res["ok"])
        self._surf.pump()

    def scan(self, mode=0, bypass=0):
        res = self.rpc({"cmd": "scan", "mode": mode, "bypass": bypass, "sr": 48000})
        self.assertTrue(res["ok"])
        return res


def kick_bass_song(bass_devices_fn, kick_devices=None, extra=None):
    kick = MockTrack(11, "Kick", has_midi=True, has_audio=False,
                     devices=kick_devices or [MockDevice("Simpler", dev_type=1)])
    bass = MockTrack(12, "Bass", has_midi=True, has_audio=False, devices=bass_devices_fn(kick))
    tracks = [kick, bass] + list(extra or [])
    return MockSong(tracks), kick, bass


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
            MockChain("Duck", [MockDevice("EQ Eight", latency=100),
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
        self.assertIn("SNAP TO BAR", res_lock["status"])

        res = self.scan(mode=1)
        self.assertEqual(pval(sync, "Mode"), 1.0)            # plug-in wraps live with host tempo
        self.assertEqual(psamples(sync, "Manual Latency"), 512)
        self.assertEqual(psamples(sync, "Pre-Start Latency"), 0)
        self.assertEqual(psamples(sync, "Align Delay"), 0)
        self.assertEqual(res["maxLat"], 96000)                # 512 + 95488 = exactly 1 bar @ 120 BPM
        self.assertEqual(pval(listeners(kick)[-1], "Mode"), 0.0)
        self.assertEqual(PDCFixer.closest_bar_delay(512, 120.0, 48000.0, 4, 4), 95488)

    def test_master_sync_point_stays_in_playhead_sync(self):
        song, kick, bass = kick_bass_song(lambda k: [MockDevice("Serum", dev_type=1)])
        song.master_track.devices = [MockDevice("Pro-L 2", latency=300), MockDevice("LFOTool"),
                                     MockDevice("PDCFixer Control")]
        self.surface(song)
        self.insert()
        res = self.scan(mode=1)
        for d in listeners(song.master_track):
            self.assertEqual(pval(d, "Mode"), 0.0)
        self.assertTrue(any("Master stays in Playhead Sync" in w for w in res["warnings"]))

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
        T_meas.value = 140.0 / PDCFixer.MAX_MANUAL_LAT
        self.scan()
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 140)
        # An echo-sized "latency" (first repeat of a delay) is rejected and reported
        T_meas.value = (100.0 + 12000.0) / PDCFixer.MAX_MANUAL_LAT
        res = self.scan()
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 100)
        self.assertTrue(any("ignored" in w for w in res["warnings"]))
        # Returns are never pinged; their Start is passthrough
        self.assertEqual(pval(listeners(ret)[0], "Role"), 1.0)
        ping = self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertIn("keep Live's timing", ping["status"])
        surf.pump()

    def test_instrument_rack_with_reverb_before_start_is_still_pinged(self):
        rack = MockDevice("Drum Rack", dev_type=1, class_name="DrumGroupDevice", latency=131, chains=[
            MockChain("Clap", [MockDevice("Reverb", class_name="Reverb")])])
        drums = MockTrack(4, "Drums", has_midi=True, has_audio=False, devices=[rack])
        song = MockSong([drums])
        self.surface(song)
        self.insert(with_start=True)
        res = self.scan()
        self.assertEqual([r["type"] for r in res["rows"] if r["name"] == "Drums"], ["PING"])
        self.assertEqual(pval(listeners(drums)[0], "Role"), 0.5)

    def test_sample_accurate_param_writes(self):
        p = MockParam("Align Delay", 0.0, 1.0, 100.0 / PDCFixer.MAX_DELAY_SAMPLES)
        PDCFixer._set_samples(p, 101, PDCFixer.MAX_DELAY_SAMPLES)
        self.assertEqual(int(round(p.value * PDCFixer.MAX_DELAY_SAMPLES)), 101)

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
        self.assertEqual(res["pingCount"], 3)  # Ambience, Drums, Master
        # Live resets the freshest listener again on a later edit: the background re-solve repairs it.
        for prm in listeners(amb)[-1].parameters:
            prm.value = 0.0
        listeners(amb)[0].parameters[0].value = 0.0  # Role of the Start reset too
        surf._last_solve_ts = 0.0
        surf.update_display()
        self.assertEqual([pval(d, "Role") for d in listeners(amb)], [0.5, 0.0, 0.0])
        self.assertEqual([pval(d, "Position") for d in listeners(amb)], [0.5, 1.0, 0.0])


if __name__ == "__main__":
    unittest.main()
