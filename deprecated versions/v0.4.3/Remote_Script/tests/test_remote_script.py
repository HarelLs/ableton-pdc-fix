# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
import gzip
import json
import os
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
import PDCFixer  # noqa: E402
from PDCFixer import constants, layout, null_monitor, params, setfile, sidechain, spots, timing  # noqa: E402

LISTENER = constants.LISTENER_NAME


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

    def delete_device(self, idx):
        del self.devices[idx]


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
                MockParam("Probe Rounds", 0.0, 1.0, 0.0),
                MockParam("Probe Code", 0.0, 1.0, 0.0),
                MockParam("Probe Result", 0.0, 1.0, 0.0),
                MockParam("Listener ID", 0.0, 1.0, 0.0),
                MockParam("Probe Key", 0.0, 1.0, 0.0),
                MockParam("Phase Fix", 0.0, 1.0, 0.0),
                MockParam("Switch Delay", 0.0, 1.0, 0.0),
                MockParam("Match Count", 0.0, 1.0, 0.0),
                MockParam("Held Ahead", 0.0, 1.0, 0.0),
                # the running build publishes its version code here (outputParameterChanges)
                MockParam("Listener Version", 0.0, 1.0, constants.VERSION_CODE / float(constants.MAX_VERSION_CODE)),
            ]
        else:
            self.parameters = [MockParam("Device On", 0.0, 1.0, 1.0)]
            if class_name == "CompressorDevice":
                self.parameters.append(MockParam("S/C On", 0.0, 1.0, 1.0 if sc_on else 0.0))
            for pn, pv in (params or {}).items():
                self.parameters.append(MockParam(pn, 0.0, 1.0, pv))


def param(dev, name):
    return [p for p in dev.parameters if p.name == name][0]


def pval(dev, name):
    return param(dev, name).value


def psamples(dev, name):
    mx = constants.MAX_DELAY_SAMPLES if name == "Align Delay" else constants.MAX_MANUAL_LAT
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
        cur = len(target_track.devices)
        if dev in target_track.devices:
            cur = target_track.devices.index(dev)
            target_track.devices.pop(cur)
        else:  # from a track into a chain of one of its racks
            home = next(t for t in list(self.tracks) + list(self.return_tracks) + [self.master_track] if dev in t.devices)
            home.devices.remove(dev)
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
        self._clock = 0.0
        super().__init__(None)

    def _probe_clock(self):
        self._clock += 1000.0  # the probe's rounds are always over by the next look
        return self._clock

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


class AutoParam(MockParam):
    """Follows the playhead of a stopped song like Live's automated parameters."""
    automation_state = 1

    def __init__(self, name, song_of, curve, texts=None):
        self._song_of, self._curve, self._texts = song_of, curve, texts
        self.listeners = []
        MockParam.__init__(self, name)

    def add_value_listener(self, cb):
        self.listeners.append(cb)

    def remove_value_listener(self, cb):
        self.listeners.remove(cb)

    @property
    def value(self):
        return self._curve(self._song_of().current_song_time)

    @value.setter
    def value(self, v):
        pass


class TextParam(MockParam):
    def __init__(self, name, text, value=0.0):
        MockParam.__init__(self, name, value=value)
        self.text = text

    def str_for_value(self, _v):
        return self.text


class TimelineSong(MockSong):
    def __init__(self, tracks):
        self.moves = []
        self._time = 10.0
        MockSong.__init__(self, tracks)
        self.start_time = 4.0
        self.last_event_time = 240.0

    @property
    def current_song_time(self):
        return self._time

    @current_song_time.setter
    def current_song_time(self, v):
        self.moves.append(v)
        self._time = v
        self.start_time = v  # worst case: the start marker comes along


class BestSpotTests(SurfaceCase):
    """PING ALL moves the playhead to where automation leaves the effects open."""

    def _filter(self, curve, kind="Lowpass", name="Auto Filter"):
        d = MockDevice(name, latency=0)
        d.parameters += [TextParam("Filter Type", kind), AutoParam("Frequency", lambda: self.song, curve)]
        return d

    def _setup(self, *tracks):
        self.song = TimelineSong([MockTrack(20 + i, n, devices=[d] if d else [MockDevice("Compressor", latency=64)])
                                  for i, (n, d) in enumerate(tracks)])
        surf = self.surface(self.song)
        res = self.rpc({"cmd": "auto_insert", "with_start": True, "auto_ping": False, "mode": 0, "bypass": 0,
                        "sr": 48000})
        self.assertTrue(res["ok"])
        surf.pump()
        self.song.moves = []
        return surf

    def _run(self, surf, on_step=None):
        """Pings everything; returns {track name: playhead position its ping started at}."""
        at = {}
        res = self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertTrue(res["busy"])
        while surf._scheduled:
            surf._scheduled.pop(0)()
            if on_step is not None:
                on_step()
            for t in self.song.tracks:
                for d in listeners(t):
                    if pval(d, "Ping / Ping All") > 0.5:
                        at.setdefault(t.name, self.song.current_song_time)
        return at

    def test_pings_where_the_filter_is_open_and_goes_back(self):
        surf = self._setup(("Keys", self._filter(lambda t: 0.9 if 80 <= t < 100 else 0.05)), ("Plain", None))
        at = self._run(surf)
        self.assertTrue(80 <= at["Keys"] < 100, at)
        self.assertEqual(at["Plain"], 10.0)
        self.assertEqual((self.song.current_song_time, self.song.start_time), (10.0, 4.0))
        self.assertFalse(surf._is_pinging)

    def test_high_pass_opens_downwards_and_unknown_types_are_left_alone(self):
        surf = self._setup(("HP", self._filter(lambda t: 0.05 if t > 200 else 0.95, kind="Highpass")),
                           ("Band", self._filter(lambda t: t / 240.0, kind="Bandpass")))
        at = self._run(surf)
        self.assertGreater(at["HP"], 200)
        self.assertEqual(at["Band"], 10.0)

    def test_playhead_stays_without_automation_or_when_already_open(self):
        for dev, looks in ((None, False), (self._filter(lambda t: 0.8), True)):
            surf = self._setup(("T", dev))
            self.assertEqual(self._run(surf), {"T": 10.0})
            self.assertEqual(bool(self.song.moves), looks)
            self.assertEqual(self.song.current_song_time, 10.0)
            surf.disconnect()

    def test_macro_moves_a_filter_inside_a_rack(self):
        inner = self._filter(lambda t: 0.9 if t > 120 else 0.1)
        inner.parameters[-1].automation_state = 0
        rack = MockDevice("Rack", chains=[MockChain("A", [inner])])
        rack.parameters.append(AutoParam("Macro 1", lambda: self.song, lambda t: 0.5))
        self.assertGreater(self._run(self._setup(("R", rack)))["R"], 120)

    # ---- hidden latency that goes away while an effect is off ----
    def _switched(self, curve):
        d = MockDevice("Limiter")
        d.parameters = [AutoParam("Device On", lambda: self.song, curve)]
        return d

    def _measure(self, surf, hidden, fails=lambda name, t: False, late=0):
        """PING ALL with Chain Ends that measure hidden(track name, playhead) and publish it 'late' ticks after the
        ping began. Returns [(track, playhead)]."""
        pinged, state, due = [], {}, []

        def publish(name, end, now):
            param(end, "Measured Latency").value = float(hidden(name, now)) / constants.MAX_MANUAL_LAT
            param(end, "Match Count").value += 1.0 / constants.MAX_MATCH_COUNT

        def listen():
            for job in due:
                job[0] -= 1
            while due and due[0][0] < 0:
                publish(*due.pop(0)[1:])
            for t in self.song.tracks:
                end = listeners(t)[-1]
                on = pval(end, "Ping / Ping All") > 0.5
                now = self.song.current_song_time
                if on and not state.get(t.name):
                    pinged.append((t.name, now))
                    if not fails(t.name, now):
                        if late:
                            due.append([late, t.name, end, now])
                        else:
                            publish(t.name, end, now)
                state[t.name] = on
        self._run(surf, listen)
        return pinged

    def _switch_delay(self, i=0):
        return int(round(pval(listeners(self.song.tracks[i])[-1], "Switch Delay") * constants.MAX_PING_UNREPORTED))

    def _playhead(self, surf, t):
        self.song._time = t
        for tr in self.song.tracks:
            for d in tr.devices:
                for p in d.parameters:
                    for cb in list(getattr(p, "listeners", [])):
                        cb()
        surf.pump()

    def _song_data(self):
        self.song.data = {}
        self.song.set_data = self.song.data.__setitem__
        self.song.get_data = self.song.data.get

    def test_hidden_latency_of_a_switched_effect_is_made_up_for(self):
        def on(t):
            return 1.0 if t > 100 else 0.0
        surf = self._setup(("Lead", self._switched(on)), ("Plain", None))
        self._song_data()
        hidden = lambda name, t: 532 if name == "Lead" and on(t) else 0  # noqa: E731
        pinged = self._measure(surf, hidden)
        self.assertEqual(sorted(n for n, _t in pinged), ["Lead"] * 4 + ["Plain"])  # both states, twice each
        self.assertEqual(self.song.current_song_time, 10.0)
        self.assertEqual(self._switch_delay(), 532)  # the playhead is where the effect is off
        self._playhead(surf, 150.0)
        self.assertEqual(self._switch_delay(), 0)
        self._playhead(surf, 50.0)
        self.assertEqual(self._switch_delay(), 532)
        self.assertEqual(self._switch_delay(1), 0)

        # Reopened: the measurements come from the set
        surf.disconnect()
        self.assertEqual([p.listeners for p in self.song.tracks[0].devices[1].parameters], [[]])
        param(listeners(self.song.tracks[0])[-1], "Switch Delay").value = 0.0
        surf = self.surface(self.song)
        self.scan()
        self.assertEqual(self._switch_delay(), 532)
        # Another latency than what it was measured with, or another chain: nothing to go by
        self.song.tracks[0].devices[1].latency_in_samples = 64
        self.scan()
        self.assertEqual(self._switch_delay(), 0)
        self.song.tracks[0].devices[1].latency_in_samples = 0
        self.scan()
        self.assertEqual(self._switch_delay(), 532)
        self.song.tracks[0].devices.insert(1, MockDevice("Reverb"))
        self.scan()
        self.assertEqual(self._switch_delay(), 0)

    def test_longest_state_is_reported_even_if_it_was_pinged_first(self):
        surf = self._setup(("Lead", self._switched(lambda t: 1.0 if t < 100 else 0.0)))
        self._song_data()
        pinged = self._measure(surf, lambda name, t: 300 if t < 100 else 0)
        self.assertEqual([t < 100 for _n, t in pinged], [True] * 2 + [False] * 2 + [True] * 2)  # ends on the longest
        self.assertEqual(psamples(listeners(self.song.tracks[0])[-1], "Measured Latency"), 300)
        self.assertEqual(self._switch_delay(), 0)
        self._playhead(surf, 200.0)
        self.assertEqual(self._switch_delay(), 300)
        # The next PING ALL finds no difference (another plug-in version, say): forgotten, also in the set
        self._measure(surf, lambda name, t: 300)
        self._playhead(surf, 200.0)
        self.assertEqual(self._switch_delay(), 0)
        self.assertEqual(json.loads(self.song.data["PDCFixerSwitches"]), {})

    def test_failed_ping_is_not_taken_for_no_latency(self):
        surf = self._setup(("Lead", self._switched(lambda t: 1.0 if t > 100 else 0.0)))
        self._song_data()
        self._measure(surf, lambda name, t: 532 if t > 100 else 0, fails=lambda name, t: t < 100)
        for t in (50.0, 150.0):
            self._playhead(surf, t)
            self.assertEqual(self._switch_delay(), 0)
        self.assertEqual(self.song.data, {})

    def test_result_that_arrives_late_belongs_to_its_own_ping(self):
        for late, ahead in ((3, 0), (7, 0), (14, 48000)):  # 1 s of latency on a track: the Main hears of it that late
            surf = self._setup(("Lead", self._switched(lambda t: 1.0 if t > 100 else 0.0)),
                               ("Slow", MockDevice("Linear EQ", latency=ahead)))
            self._song_data()
            pinged = self._measure(surf, lambda name, t: 446 if t > 100 else 0, late=late)
            self.assertEqual([t > 100 for n, t in pinged if n == "Lead"], [False] * 2 + [True] * 2, late)
            self.assertEqual(self._switch_delay(), 446, late)
            surf.disconnect()

    def _switched_before_ducker(self, on, after=0, sync_fails=lambda t: False):
        """Bass: an effect that hides 446 samples while it's on, a compressor keyed by the kick, and 'after' more
        hidden samples behind that. Returns (surface, Bass's Sync Point, its Chain End, the kick's Chain End)."""
        kick = MockTrack(11, "Kick", devices=[MockDevice("Drum Buss", latency=131)])
        bass = MockTrack(12, "Bass", devices=[
            self._switched(on), MockDevice("Compressor", class_name="CompressorDevice", sc_source=kick)])
        self.song = TimelineSong([kick, bass])
        surf = self.surface(self.song)
        self.insert(with_start=True)
        self._song_data()
        sync, end = by_pos(bass, 1.0)[0], listeners(bass)[-1]

        def hidden(name, t):
            if name != "Bass":
                return 131
            h = 446 if on(t) else 0
            if not sync_fails(t):
                param(sync, "Measured Latency").value = float(h) / constants.MAX_MANUAL_LAT
                param(sync, "Match Count").value += 1.0 / constants.MAX_MATCH_COUNT
            return h + (after(t) if callable(after) else after)
        self._measure(surf, hidden)
        return surf, sync, end, listeners(kick)[-1]

    def _holding(self, d):
        return tuple(int(round(pval(d, n) * constants.MAX_PING_UNREPORTED)) for n in ("Switch Delay", "Held Ahead"))

    def test_hidden_latency_in_front_of_a_keyed_compressor(self):
        surf, sync, end, kick = self._switched_before_ducker(lambda t: 1.0 if t > 100 else 0.0, after=20)
        # The bass is 446 late at its compressor, the kick 131: the kick has to wait for the rest
        self.assertEqual((psamples(sync, "Align Delay"), psamples(kick, "Align Delay")), (0, 446 - 131))
        # Effect off (the playhead is at 10): made up for in front of the compressor, not behind it
        self.assertEqual((self._holding(sync), self._holding(end)), ((446, 0), (0, 446)))
        self._playhead(surf, 150.0)
        self.assertEqual((self._holding(sync), self._holding(end)), ((0, 0), (0, 0)))
        self.assertEqual((psamples(sync, "Align Delay"), psamples(kick, "Align Delay")), (0, 446 - 131))
        self._playhead(surf, 50.0)
        surf.disconnect()  # reopened: the same from the set
        param(sync, "Switch Delay").value = param(end, "Held Ahead").value = 0.0
        self.surface(self.song)
        self.scan()
        self.assertEqual((self._holding(sync), self._holding(end)), ((446, 0), (0, 446)))

    def test_chain_end_makes_up_for_what_a_sync_point_cannot(self):
        def on(t):
            return 1.0 if t > 100 else 0.0
        # The Sync Point finds nothing while the effect is off
        surf, sync, end, _kick = self._switched_before_ducker(on, sync_fails=lambda t: t < 100)
        self.assertEqual((self._holding(sync), self._holding(end)), ((0, 0), (446, 0)))
        surf.disconnect()
        # Something behind it hides more while the effect is off: holding all of it back there would be too much
        surf, sync, end, _kick = self._switched_before_ducker(on, after=lambda t: 0 if t > 100 else 400)
        self.assertEqual((self._holding(sync), self._holding(end)), ((0, 0), (46, 0)))

    def test_missed_and_unsteady_pings_are_repeated(self):
        for values, want in (([None, 0, 0], 446), ([7, 0, 0], 446), ([None] * 3, 0), ([0, 9, 0, 9, 0], 0)):
            surf = self._setup(("Lead", self._switched(lambda t: 1.0 if t > 100 else 0.0)))
            self._song_data()
            off = list(values)

            def fails(name, t):
                if t > 100 or off[0] is not None:
                    return False
                off.pop(0)
                return True
            pinged = self._measure(surf, lambda name, t: 446 if t > 100 else off.pop(0), fails=fails)
            self.assertEqual(len([t for _n, t in pinged if t < 100]), len(values))
            self.assertEqual(self._switch_delay(), want, values)
            surf.disconnect()

    def test_two_switched_effects_and_no_set_data(self):
        a, b = self._switched(lambda t: 1.0 if t > 60 else 0.0), self._switched(lambda t: 1.0 if t > 180 else 0.0)
        surf = self._setup(("Lead", a))
        self.song.tracks[0].devices.insert(2, b)
        self._measure(surf, lambda name, t: (100 if t > 60 else 0) + (40 if t > 180 else 0))
        for t, want in ((20.0, 140), (100.0, 40), (200.0, 0), (30.0, 140)):
            self._playhead(surf, t)
            self.assertEqual(self._switch_delay(), want)

    def test_older_listener_measures_a_switched_effect_in_its_usual_state(self):
        surf = self._setup(("MostlyOn", self._switched(lambda t: 1.0 if t > 60 else 0.0)),
                           ("MostlyOff", self._switched(lambda t: 1.0 if t > 200 else 0.0)))
        for tr in self.song.tracks:
            for d in listeners(tr):
                d.parameters = [p for p in d.parameters if p.name not in ("Switch Delay", "Match Count")]
        at = self._run(surf)
        self.assertGreater(at["MostlyOn"], 60)
        self.assertEqual(at["MostlyOff"], 10.0)

    def test_automated_bypass_is_avoided_and_not_applied(self):
        surf = self._setup(("Plain", None), ("Keys", self._filter(lambda t: 0.9 if t > 100 else 0.05)))
        ctl = [d for d in self.song.master_track.devices if d.name == "PDCFixer Control"][0]
        ctl.parameters.append(AutoParam("Bypass", lambda: self.song, lambda t: 0.0 if t < 12 or t > 180 else 1.0))
        answers = []

        def control_reports():  # the Control follows its automation wherever the playhead is
            if surf._is_pinging:  # ... and its reports can come late, when tracks are already being pinged
                byp = 1 if self.song.current_song_time == 10.0 else int(param(ctl, "Bypass").value)
                answers.append(self.rpc({"cmd": "set_bypass", "mode": 0, "bypass": byp}))
                self.assertEqual(surf._auto_state, (0, 0))
                for t in self.song.tracks:
                    self.assertNotEqual(pval(listeners(t)[-1], "Role"), constants.ROLE_BYPASS)
        at = self._run(surf, control_reports)
        self.assertGreater(at["Keys"], 180)
        self.assertTrue(answers and all(a["ok"] and a["busy"] for a in answers))
        # Its last word was "on" and the report that it's off again got lost: the switch itself counts
        self.rpc({"cmd": "set_bypass", "mode": 1, "bypass": 1})
        self.assertEqual(surf._auto_state, (0, 0))
        surf._spot_guard_until = 0.0
        surf.update_display()
        self.assertEqual(surf._auto_state, (1, 0))
        # No switch to read (Control inside a rack): its last word counts
        ctl.parameters.pop()
        surf._spot_guard_until = time.time() + 60.0
        self.rpc({"cmd": "set_bypass", "mode": 0, "bypass": 1})
        surf._spot_guard_until = 0.0
        surf.update_display()
        self.assertEqual(surf._auto_state, (0, 1))

    def test_stop_and_play_during_the_search(self):
        surf = self._setup(("Keys", self._filter(lambda t: 0.9 if t > 100 else 0.05)))
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        for _ in range(6):
            surf._scheduled.pop(0)()
        self.assertNotEqual(self.song.current_song_time, 10.0)
        self.assertFalse(self.rpc({"cmd": "stop"})["busy"])
        self.assertEqual((self.song.current_song_time, self.song.start_time), (10.0, 4.0))
        surf.pump()
        self.assertEqual(self.song.current_song_time, 10.0)

        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        for _ in range(6):
            surf._scheduled.pop(0)()
        self.song.is_playing = True  # the user pressed play: no jumping around under them
        here, n = self.song.current_song_time, len(self.song.moves)
        surf.pump()
        self.assertEqual((self.song.current_song_time, len(self.song.moves)), (here, n))
        self.assertFalse(surf._is_pinging)

    def test_phase_fix_is_measured_at_the_playhead(self):
        surf = self._setup(("Keys", self._filter(lambda t: 0.9 if t > 100 else 0.05)))
        param(listeners(self.song.tracks[0])[-1], "Phase Fix").value = 1.0
        self.assertEqual(self._run(surf), {"Keys": 10.0})

    # ---- spots looked up in the saved set ----
    def _saved(self, *chains, **kw):
        """Writes a set with these (devices xml, envelopes xml) tracks and points the song at it."""
        path = os.path.join(self._tmp.name, "set.als")
        ours = '<PluginDevice><PluginDesc><Vst3PluginInfo><Name Value="%s"/></Vst3PluginInfo></PluginDesc></PluginDevice>'
        track = ('<AudioTrack><AutomationEnvelopes><Envelopes>%s</Envelopes></AutomationEnvelopes><DeviceChain>'
                 '<MainSequencer><Clip><AutomationTarget Id="1"/></Clip></MainSequencer><DeviceChain><Devices>' +
                 ours % LISTENER + '%s</Devices></DeviceChain></DeviceChain></AudioTrack>')
        ctl = ('<PluginDevice><PluginDesc><Vst3PluginInfo><Name Value="PDCFixer Control"/></Vst3PluginInfo></PluginDesc>'
               '<ParameterList><PluginFloatParameter><ParameterName Value="Bypass"/><ParameterValue>'
               '<Manual Value="0"/><AutomationTarget Id="900"/></ParameterValue></PluginFloatParameter></ParameterList>'
               '</PluginDevice>')
        xml = '<Ableton><LiveSet><Tracks>%s<ReturnTrack/></Tracks>%s</LiveSet></Ableton>' % (
            "".join(track % (env, dev) for dev, env in chains),
            (track % (kw.get("master_env", ""), ctl)).replace("AudioTrack", "MainTrack"))
        with gzip.open(path, "wb") as f:
            f.write(xml.encode("utf-8"))
        self.song.file_path = path
        self.song.return_tracks = []

    @staticmethod
    def _env(target, *points, **kw):
        return ('<AutomationEnvelope><EnvelopeTarget><PointeeId Value="%d"/></EnvelopeTarget><Automation><Events>%s'
                '</Events></Automation></AutomationEnvelope>') % (target, "".join(
                    '<%s Time="%s" Value="%s"/>' % (kw.get("tag", "FloatEvent"), t, v) for t, v in points))

    ON = '<On><Manual Value="true"/><AutomationTarget Id="%d"/></On>'
    FILTER = ('<AutoFilter>' + ON % 10 + '<FilterType><Manual Value="0"/></FilterType><Cutoff>%s<Manual Value="20"/>'
              '<MidiControllerRange><Min Value="20"/><Max Value="135"/></MidiControllerRange>'
              '<AutomationTarget Id="11"/></Cutoff></AutoFilter>')
    LINE = ((-63072000, 20), (80, 20), (84, 135), (96, 135), (100, 20))  # open from 84 to 96

    @staticmethod
    def _line(t):
        return 0.0 if t < 80 or t > 100 else min(1.0, (t - 80) / 4.0, (100 - t) / 4.0)

    def _live_filter(self, curve):
        d = self._filter(curve)
        d.class_name = "AutoFilter"
        return d

    def _logged(self, surf):
        log = []
        surf.log_message = log.append
        return log

    def test_saved_set_gives_the_spot_without_stepping_through_the_song(self):
        surf = self._setup(("Keys", self._live_filter(self._line)))
        self._saved((self.FILTER % "", self._env(11, *self.LINE)))
        at = self._run(surf)
        self.assertAlmostEqual(at["Keys"], 90.0, delta=0.5)  # the middle of the open stretch
        self.assertEqual(self.song.moves, [at["Keys"], 10.0])
        self.assertEqual(self.song.start_time, 4.0)

    def test_saved_set_is_not_trusted_when_it_is_out_of_date(self):
        live = lambda t: 0.9 if t > 200 else 0.05  # noqa: E731
        line = self._env(11, *self.LINE)
        cases = {
            "changed at the playhead": (self.FILTER % "", self._env(11, (0, 135), (80, 135), (81, 20))),
            "changed at the spot": (self.FILTER % "", self._env(11, (0, 26), (80, 26), (84, 135), (96, 135), (100, 26))),
            "automation added since": (self.FILTER % "", ""),
            "opened since": (self.FILTER % "", self._env(11, (0, 25.75), (80, 25.75))),
            "device added since": ((self.FILTER % "") * 2, line),
            "another device": ((self.FILTER % "").replace("AutoFilter", "Reverb"), line),
        }
        for why, chain in cases.items():
            surf = self._setup(("Keys", self._live_filter(live)))
            log = self._logged(surf)
            self._saved(chain)
            at = self._run(surf)
            self.assertGreater(at["Keys"], 200, why)
            self.assertGreater(len(self.song.moves), 20, why)
            self.assertTrue(any("stepping through the song" in x for x in log), why)
            self.assertEqual(self.song.current_song_time, 10.0)
            surf.disconnect()
        for path in ("", os.path.join(self._tmp.name, "gone.als")):
            surf = self._setup(("Keys", self._live_filter(live)))
            self.song.file_path = path
            self.assertGreater(self._run(surf)["Keys"], 200)
            surf.disconnect()

    def test_saved_bypass_automation_is_avoided(self):
        surf = self._setup(("Keys", self._live_filter(lambda t: 1.0 if t > 60 else 0.0)))
        ctl = [d for d in self.song.master_track.devices if d.name == "PDCFixer Control"][0]
        ctl.parameters.append(AutoParam("Bypass", lambda: self.song, lambda t: 1.0 if 12 < t < 180 else 0.0))
        self._saved((self.FILTER % "", self._env(11, (0, 20), (60, 20), (60, 135))),
                    master_env=self._env(900, (0, 0), (12, 0), (12, 1), (180, 1), (180, 0)))
        at = self._run(surf)
        self.assertGreater(at["Keys"], 180)
        self.assertEqual(len(self.song.moves), 2)

    def test_saved_macro_moves_a_filter_inside_a_rack(self):
        inner = self._live_filter(self._line)
        inner.parameters[-1].automation_state = 0
        rack = MockDevice("Rack", class_name="AudioEffectGroupDevice", chains=[MockChain("A", [inner])])
        rack.parameters.append(AutoParam("Macro 1", lambda: self.song, self._line))
        surf = self._setup(("R", rack))
        key = '<KeyMidi><IsNote Value="false"/><Channel Value="16"/><NoteOrController Value="0"/></KeyMidi>'
        self._saved(('<AudioEffectGroupDevice>' + self.ON % 20 + '<MacroControls.0><Manual Value="0"/>'
                     '<AutomationTarget Id="21"/></MacroControls.0><Branches><AudioEffectBranch><DeviceChain><X><Devices>'
                     + self.FILTER % key + '</Devices></X></DeviceChain></AudioEffectBranch></Branches>'
                     '</AudioEffectGroupDevice>',
                     self._env(21, (0, 0), (80, 0), (84, 127), (96, 127), (100, 0))))
        self.assertAlmostEqual(self._run(surf)["R"], 90.0, delta=0.5)
        self.assertEqual(len(self.song.moves), 2)

    def test_reader_cuts_clips_across_chunks_and_reads_curves(self):
        r = setfile.SetReader.__new__(setfile.SetReader)
        r._buf, r._skip = b"", None
        xml = b"<A><MainSequencer><x>1</x></MainSequencer><b/><MainSequencerX/><FreezeSequencer>y</FreezeSequencer>c</A>"
        for n in (1, 3, 7, 200):
            out = b"".join(p for i in list(range(0, len(xml), n)) + [len(xml)] for p in r._without_clips(xml[i:i + n]))
            self.assertEqual(out, b"<A><b/><MainSequencerX/>c</A>", n)
        self.assertAlmostEqual(setfile._bezier(0.5, 0.25, 0.25, 0.75, 0.75), 0.5, places=4)
        self.assertLess(setfile._bezier(0.5, 0.65, 0.12, 0.88, 0.35), 0.25)

    def test_choose_shares_positions(self):
        # 1 is best for A and nearly for B; B alone would have taken 2
        self.assertEqual(spots.choose([[0, 2, 0], [0, 1.9, 2]], [True] * 3), [1, 1])
        self.assertEqual(spots.choose([[0, 2, 1]], [True, False, True]), [2])
        self.assertEqual(spots.choose([[1.9, 2, 1]], [True] * 3), [0])
        self.assertEqual(spots.positions(0), [])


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
        self.assertTrue(any("ignored" in w for w in res["warnings"]))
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
        self.assertTrue(any("ignored" in w for w in self.scan()["warnings"]))
        param(end, "Phase Fix").value = 1.0
        self.assertFalse(any("ignored" in w for w in self.scan()["warnings"]))
        self.assertEqual(psamples(by_pos(bass, 1.0)[0], "Align Delay"), 3000)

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
            MockChain("Clap", [MockDevice("Reverb", class_name="Reverb")])])
        drums = MockTrack(4, "Drums", has_midi=True, has_audio=False, devices=[rack])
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


class NullDelayTests(SurfaceCase):
    def test_null_delays_line_tracks_up_like_lives_pdc(self):
        # Live delays every End's input so all tracks meet at the Master: the NULL timeline must do the same
        grp = MockTrack(30, "Bus", is_foldable=True, devices=[MockDevice("Glue", latency=200)])
        slow = MockTrack(31, "Slow", devices=[MockDevice("Linear EQ", latency=1000)])
        fast = MockTrack(32, "Fast", devices=[MockDevice("Utility", class_name="StereoGain")])
        inner = MockTrack(33, "Inner", devices=[MockDevice("Clipper", latency=300)])
        inner.group_track = grp
        self.surface(MockSong([slow, fast, grp, inner]))
        self.insert()
        rows = dict((r["name"], r["nullDelay"]) for r in self.scan()["rows"])
        self.assertEqual(rows["Slow"], 0)
        self.assertEqual(rows["Fast"], 1000)
        self.assertEqual(rows["Inner"], 700)      # 300 at its End, +0 to the bus, +200 Glue, +500 to the Master
        self.assertEqual(rows["[GRP] Bus"], 500)

    def test_null_delay_ignores_the_ends_own_key_pad(self):
        # Kick's End delays its output 512 smp to line the key up; its residual is taken BEFORE that pad and
        # Live compensates the pad downstream, so Kick's input still arrives 640 smp after Bass's End input.
        song, kick, bass = kick_bass_song(lambda k: [
            MockDevice("Serum", dev_type=1),
            MockDevice("Pro-Q 3", latency=512),
            MockDevice("Compressor", class_name="CompressorDevice", sc_source=k, sc_tap="Post FX"),
            MockDevice("Limiter", latency=128),
        ])
        self.surface(song)
        self.insert()
        rows = dict((r["name"].split("  [")[0], r["nullDelay"]) for r in self.scan()["rows"])
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 512)
        self.assertEqual(rows["Bass"], 0)
        self.assertEqual(rows["Kick"], 640)


def pint(dev, name, mx):
    return int(round(pval(dev, name) * mx))


class SavedRoutesTests(SurfaceCase):
    """Wiring that only the saved set shows (routes.py)."""
    OURS = ('<PluginDevice Id="90"><PluginDesc><Vst3PluginInfo><Name Value="%s"/></Vst3PluginInfo></PluginDesc>'
            '</PluginDevice>' % LISTENER)

    @staticmethod
    def _plug(target, on="true", tag="PluginDevice"):
        return ('<%s Id="3"><SideChain><OnOff><Manual Value="%s"/></OnOff><RoutedInput><Routable><Target Value="%s"/>'
                '<LowerDisplayString Value="an old name"/></Routable></RoutedInput></SideChain></%s>') % (tag, on, target, tag)

    @staticmethod
    def _rack(tag, dev_id, *chains):
        return '<%s Id="%d"><Branches>%s</Branches></%s>' % (tag, dev_id, "".join(
            '<Branch Id="%d"><DeviceChain><AudioToAudioDeviceChain><Devices>%s</Devices></AudioToAudioDeviceChain>'
            '</DeviceChain></Branch>' % c for c in chains), tag)

    def _save(self, song, chains, delays=(), pre=(), sends=()):
        """sends: per return track, which of its sends are enabled"""
        path = os.path.join(self._tmp.name, "routes.als")
        track = ('<AudioTrack Id="%d"><TrackDelay><Value Value="%s"/><IsValueSampleBased Value="%s"/></TrackDelay>'
                 '<DeviceChain><DeviceChain><Devices>%s</Devices></DeviceChain></DeviceChain></AudioTrack>')
        delays = list(delays) + [(0, "false")] * len(chains)
        xml = '<Ableton><LiveSet><Tracks>%s%s</Tracks><MainTrack/><SendsPre>%s</SendsPre></LiveSet></Ableton>' % (
            "".join(track % ((50 + i,) + tuple(delays[i]) + (c,)) for i, c in enumerate(chains)),
            "".join('<ReturnTrack Id="%d"><DeviceChain><Mixer><Sends>%s</Sends></Mixer></DeviceChain></ReturnTrack>' % (
                2 + i, "".join('<TrackSendHolder Id="%d"><EnabledByUser Value="%s"/></TrackSendHolder>' % x
                               for x in enumerate(sends[i] if sends else ()))) for i in range(len(song.return_tracks))),
            "".join('<SendPreBool Id="0" Value="%s"/>' % p for p in pre))
        with gzip.open(path, "wb") as f:
            f.write(xml.encode("utf-8"))
        self._saves = getattr(self, "_saves", 0) + 1
        os.utime(path, (1000 + self._saves, 1000 + self._saves))
        song.file_path = path

    def _read(self, surf):
        for _ in range(60):
            surf._routes_next = 0.0
            surf.update_display()

    def _duck_song(self, kick_devices, lead_device="Mystery Ducker"):
        kick = MockTrack(11, "Kick", devices=kick_devices)
        lead = MockTrack(12, "Lead", devices=[MockDevice(lead_device)])
        song = MockSong([kick, lead])
        song.return_tracks = []
        return song, kick, lead

    def test_hidden_sidechain_is_known_without_a_probe(self):
        song, kick, lead = self._duck_song([MockDevice("EQ", latency=131)])
        surf = self.surface(song)
        self._save(song, ['<Eq8 Id="1"/>', self._plug("AudioIn/Track.50/PostFxOut")])
        self._read(surf)
        self.insert()  # puts a Sync Point in front of a plug-in nobody has heard of
        sync = by_pos(lead, 1.0)[0]
        self.assertEqual(psamples(sync, "Align Delay"), 131)
        self.assertEqual(pint(sync, "Probe Key", constants.MAX_LISTENER_ID),
                         pint(listeners(kick)[-1], "Listener ID", constants.MAX_LISTENER_ID))
        # Pre FX: heard before the EQ. Then switched off, then no source, then a set without a file
        for xml, want in ((self._plug("AudioIn/Track.50/PreFxOut"), None),
                          (self._plug("AudioIn/Track.50/PostFxOut"), 131),
                          (self._plug("AudioIn/Track.50/PostFxOut", on="false"), None),
                          (self._plug("AudioIn/Track.50/PostFxOut"), 131),
                          (self._plug("AudioIn/None"), None)):
            self._save(song, [self.OURS + '<Eq8 Id="1"/>' + self.OURS, self.OURS + xml + self.OURS])
            self._read(surf)
            self.scan()
            self.assertEqual(sum(psamples(d, "Align Delay") for d in listeners(lead)), want or 0, xml)

    def test_saved_set_that_does_not_match_is_not_used(self):
        for chains in (['<Eq8 Id="1"/>'], ['<Eq8 Id="1"/>', '<Eq8 Id="2"/>' + self._plug("AudioIn/Track.50/PostFxOut")],
                       ['<Eq8 Id="1"/>', self._plug("AudioIn/Track.50/PostFxOut", tag="Gate")],
                       ['<Eq8 Id="1"/>', self._plug("AudioIn/Track.99/PostFxOut")]):
            song, _kick, lead = self._duck_song([MockDevice("EQ", latency=131)])
            surf = self.surface(song)
            log = []
            surf.log_message = log.append
            self._save(song, chains)
            self._read(surf)
            self.assertFalse(any(surf._saved_keys.values()), chains)
            self.assertLess(len(log), 4)
            surf.disconnect()

    def test_probe_after_the_save_wins(self):
        song, kick, lead = self._duck_song([MockDevice("EQ", latency=131)])
        surf = self.surface(song)
        plug = lead.devices[0]
        self._save(song, ['<Eq8 Id="1"/>', self._plug("AudioIn/None")])
        self._read(surf)
        surf._probed[plug._live_ptr if hasattr(plug, "_live_ptr") else sidechain._obj_key(plug)] = (kick, 77)
        self.assertEqual(list(surf._sidechain_keys(surf._all_entries())[0].values()), [[(kick, "Post FX")]])
        self._save(song, ['<Eq8 Id="1"/>', self._plug("AudioIn/None")])  # saved again: that is newer
        self._read(surf)
        self.assertEqual(surf._sidechain_keys(surf._all_entries())[0], {})

    def test_key_deep_inside_racks(self):
        """The chain's Ids count, not the names: both kicks and both racks are called the same here."""
        def kit(inner):
            return MockDevice("Drum Rack", dev_type=1, chains=[
                MockChain("Kick", [MockDevice("Slow", latency=900)]),
                MockChain("Kick", [MockDevice("A", latency=40), MockDevice("Drum Rack", chains=[
                    MockChain("Kick", [MockDevice("B", latency=7)]),
                    MockChain("Kick", [MockDevice("C", latency=inner)])])])])
        xml = self._rack("DrumGroupDevice", 5, (31, '<Slow Id="0"/>'), (8, '<A Id="0"/>' + self._rack(
            "DrumGroupDevice", 195, (0, '<B Id="0"/>'), (4, '<C Id="0"/>'))))
        for tail, want in (("PreFxOut", 40), ("PostFxOut", 140), ("ChainOut", 140)):
            song, _kick, lead = self._duck_song([kit(100)])
            surf = self.surface(song)
            self._save(song, [xml, self._plug("AudioIn/Track.50/DeviceOut.5.B8,195.B4," + tail)])
            self._read(surf)
            self.insert()
            self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), want, tail)
            surf.disconnect()

    def test_live_shows_the_key_but_not_which_chain(self):
        kick = MockTrack(11, "Kick", devices=[MockDevice("Kit", dev_type=1, chains=[
            MockChain("Kick", [MockDevice("A", latency=900)]), MockChain("Kick", [MockDevice("B", latency=50)])])])
        lead = MockTrack(12, "Lead", devices=[MockDevice(
            "Compressor", class_name="CompressorDevice", sc_source=kick, sc_tap="Kit | Kick | Post Mixer")])
        song = MockSong([kick, lead])
        song.return_tracks = []
        surf = self.surface(song)
        self.insert()
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 900)  # all Live tells: the first "Kick"
        self._save(song, [self.OURS + self._rack("DrumGroupDevice", 5, (31, '<A Id="0"/>'), (8, '<B Id="0"/>')),
                          self.OURS + self._plug("AudioIn/Track.50/DeviceOut.5.B8,ChainOut", tag="CompressorDevice")])
        self._read(surf)
        self.scan()
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 50)

    def test_track_delay_and_pre_fader_sends_reach_the_null_monitor(self):
        a = MockTrack(11, "A", devices=[MockDevice("X", latency=100)])
        b = MockTrack(12, "B", devices=[MockDevice("Y", latency=30)])
        song = MockSong([a, b])
        song.return_tracks = []
        surf = self.surface(song)
        before = null_monitor._null_delays(surf._build_model(0, relayout=False))
        self.assertEqual(sorted(before.values()), [0, 70])
        self.rpc({"cmd": "scan", "mode": 0, "bypass": 0, "sr": 48000})
        self._save(song, ['<X Id="1"/>', '<Y Id="1"/>'], delays=[("-0.5", "false"), ("10", "true")], pre=["true", "false"])
        self._read(surf)
        after = null_monitor._null_delays(surf._build_model(0, relayout=False))
        ka, kb = [sidechain._obj_key(t) for t in (a, b)]
        self.assertEqual((after[ka], after[kb]), (0, 100 + 24 - 30 + 10))
        self.assertEqual(surf._saved_pre, [True, False])

    def test_disabled_send_between_returns_plays_nothing(self):
        """Its knob can be up all the same, and Live's API shows only the knob."""
        a, b = MockTrack(30, "A"), MockTrack(31, "B", devices=[MockDevice("Slow", latency=700)])
        a.mixer_device.sends = [MockParam("A"), MockParam("B")]
        b.mixer_device.sends = [MockParam("A", value=1.0), MockParam("B")]
        song = MockSong([MockTrack(1, "T")])
        song.return_tracks = [a, b]
        surf = self.surface(song)
        for sends, want in ((None, [31]), (("false", "false"), []), (("true", "false"), [31])):
            if sends:
                self._save(song, [""], sends=[("false", "false"), sends])
                self._read(surf)
            model = surf._build_model(0, relayout=False)
            self.assertEqual(model.by_key[30].senders, want)
            self.assertEqual(model.out(model.by_key[30]), 700 if want else 0)
            self.assertEqual((31, 0) in surf._sends_off(), sends == ("false", "false"))
        b.mixer_device.sends[0].value = 0.0  # Live waits for an enabled one anyway
        self.assertEqual(surf._build_model(0, relayout=False).by_key[30].senders, [31])

    def test_armed_track_on_auto_hears_its_input(self):
        t = MockTrack(11, "T", devices=[])
        for state, arm, want in ((0, False, True), (1, True, True), (1, False, False), (2, True, False)):
            t.current_monitoring_state, t.arm = state, arm
            self.assertEqual(sidechain._hears_its_input(t), want)


class ProbeSim:
    """Plays the plug-ins' part of the sidechain probe: a ducked track's Chain End reacts in exactly the rounds
    its key track's Chain End was told to burst in (optionally with one extra or a control-round reaction)."""

    def __init__(self, surf, truth, flip_once=(), unstable=()):
        self.truth, self.flip, self.unstable = truth, set(flip_once), set(unstable)
        self.rounds = []
        self.song = surf._mock_song
        orig = surf._probe_collect

        def collect():
            master_end = listeners(self.song.master_track)[-1]
            rounds = pint(master_end, "Probe Rounds", constants.MAX_PROBE_ROUNDS)  # incl. warm-up + control
            self.rounds.append(rounds)
            for ducked, key in self.truth.items():
                code = pint(listeners(key)[-1], "Probe Code", constants.MAX_PROBE_MASK)
                obs = code
                if ducked in self.flip:
                    self.flip.discard(ducked)
                    obs |= 1 << [b for b in range(1, rounds - 1) if not (code >> b) & 1][0]
                obs |= 1  # the warm-up round's reaction is ignored
                if ducked in self.unstable:
                    obs |= 1 << (rounds - 1)
                [p for p in listeners(ducked)[-1].parameters if p.name == "Probe Result"][0].value = \
                    float(obs) / constants.MAX_PROBE_MASK
            orig()

        surf._probe_collect = collect


def panel_song(n_pads=5):
    drums = MockTrack(11, "Drums", has_midi=True, has_audio=False,
                      devices=[MockDevice("Drum Rack", dev_type=1, class_name="DrumGroupDevice", latency=131)])
    lead = MockTrack(12, "Lead", devices=[MockDevice("Pro-C 3")])  # key picked in Live's plug-in panel
    pads = [MockTrack(20 + i, "Pad %d" % i, devices=[MockDevice("Utility", class_name="StereoGain")])
            for i in range(n_pads)]
    return MockSong([drums, lead] + pads), drums, lead


class SidechainProbeTests(SurfaceCase):
    def ping_all(self):
        res = self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertTrue(res["ok"])
        self._surf.pump()
        with open(os.path.join(self._tmp.name, "resp.json"), "r", encoding="utf-8") as f:
            return json.load(f)

    def test_codes_test_all_keys_at_once(self):
        for n in (1, 2, 5, 7, 12, 30, 200):
            rounds, weight, codes = sidechain._probe_codes(n)
            self.assertEqual(len(set(codes)), n)
            self.assertTrue(all(bin(c).count("1") == weight for c in codes))
            self.assertTrue(all(c < (1 << rounds) for c in codes))
        self.assertEqual(sidechain._probe_codes(12)[0], 6)   # 12 keys: 6 rounds (+1 control), not 12
        self.assertEqual(sidechain._probe_codes(30)[0], 7)
        rounds, weight, codes = sidechain._probe_codes(7)
        self.assertEqual(sidechain._probe_decode(codes[3], rounds, weight, codes), ([3], None))
        self.assertEqual(sidechain._probe_decode(0, rounds, weight, codes), ([], None))
        self.assertEqual(sidechain._probe_decode(codes[3] | (1 << rounds), rounds, weight, codes), ([], "unstable"))
        found, problem = sidechain._probe_decode(codes[1] | codes[4], rounds, weight, codes)  # two keys
        self.assertEqual(problem, "ambiguous")
        self.assertTrue({1, 4} <= set(found))

    def test_probe_finds_panel_sidechain_and_survives_reload(self):
        song, drums, lead = panel_song()
        surf = self.surface(song)
        self.insert(with_start=True)
        sim = ProbeSim(surf, {lead: drums})
        res = self.ping_all()
        self.assertFalse(res["busy"])
        self.assertEqual(sim.rounds, [7])  # 7 key tracks together: warm-up + 5 coded rounds + control
        self.assertEqual([d.name for d in lead.devices], [LISTENER, LISTENER, "Pro-C 3", LISTENER])
        sync = lead.devices[1]
        self.assertEqual(pval(sync, "Position"), 1.0)
        self.assertEqual(psamples(sync, "Align Delay"), 131)
        drums_id = pint(listeners(drums)[-1], "Listener ID", constants.MAX_LISTENER_ID)
        self.assertGreater(drums_id, 0)
        self.assertEqual(pint(sync, "Probe Key", constants.MAX_LISTENER_ID), drums_id)
        for tr in song.tracks + [song.master_track]:
            for d in listeners(tr):
                self.assertEqual(pval(d, "Probe Rounds"), 0.0)  # probe over: every listener back to normal

        # Reload: a fresh Remote Script finds the key again from the Probe Key saved on the Sync Point
        self._surf.disconnect()
        self.surface(song)
        res = self.scan()
        self.assertEqual(psamples(lead.devices[1], "Align Delay"), 131)
        self.assertEqual(res["scAligned"], 1)

    def test_probe_retests_an_unclear_chain_one_key_per_round(self):
        song, drums, lead = panel_song()
        surf = self.surface(song)
        self.insert(with_start=True)
        sim = ProbeSim(surf, {lead: drums}, flip_once=[lead])  # one extra reaction in the coded rounds
        self.ping_all()
        self.assertEqual(len(sim.rounds), 2)
        self.assertLess(sim.rounds[1], 9)  # only the candidates, one round each (+ warm-up, control)
        self.assertEqual(psamples(lead.devices[1], "Align Delay"), 131)

    def test_probe_skips_a_chain_that_moves_by_itself(self):
        song, drums, lead = panel_song()
        surf = self.surface(song)
        self.insert(with_start=True)
        ProbeSim(surf, {lead: drums}, unstable=[lead])
        res = self.ping_all()
        self.assertEqual([d.name for d in lead.devices], [LISTENER, "Pro-C 3", LISTENER])
        self.assertTrue(any("changes level by itself" in w for w in res["warnings"]))

    def test_dip_from_a_known_key_is_not_blamed_on_another_plugin(self):
        # Live's Compressor keyed from Drums ducks the chain; the Pro-C 3 next to it has no key at all
        song, drums, lead = panel_song()
        lead.devices = [MockDevice("Pro-C 3"),
                        MockDevice("Compressor", class_name="CompressorDevice", sc_source=drums)]
        surf = self.surface(song)
        self.insert(with_start=True)
        ProbeSim(surf, {lead: drums})
        self.ping_all()
        self.assertEqual(pint(by_pos(lead, 1.0)[0], "Probe Key", constants.MAX_LISTENER_ID), 0)
        names = [d.name for d in lead.devices]
        self.assertEqual(names.index("Compressor") - 1, names.index(LISTENER, 2))  # Sync before the Compressor
        self.assertEqual(len(by_pos(lead, 1.0)), 1)                               # and none before Pro-C 3

    def test_auto_add_upgrades_listeners_from_older_versions(self):
        song, drums, lead = panel_song(n_pads=1)
        surf = self.surface(song)
        self.insert(with_start=True)
        old = listeners(lead)
        for d in old + listeners(drums):  # a set saved before v0.2.4: Live keeps the old parameter list
            d.parameters = [p for p in d.parameters if p.name not in (
                "Probe Rounds", "Probe Code", "Probe Result", "Listener ID", "Probe Key", "Listener Version")]
        sim = ProbeSim(surf, {lead: drums})
        res = self.ping_all()
        self.assertEqual(sim.rounds, [])
        self.assertTrue(any("AUTO ADD LISTENERS once" in w for w in res["warnings"]))
        self.insert()
        # Upgrading listeners auto-pings and probes hidden sidechains right away: Sync Point is already inserted & aligned
        self.assertEqual([d.name for d in lead.devices], [LISTENER, LISTENER, "Pro-C 3", LISTENER])
        self.assertFalse(any(d in old for d in lead.devices))  # replaced, same layout
        self.assertEqual(pval(lead.devices[0], "Position"), 0.5)
        self.assertEqual(pval(lead.devices[1], "Position"), 1.0)
        self.assertEqual(pval(lead.devices[-1], "Position"), 0.0)
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 131)

    def test_auto_insert_automatically_pings_and_probes_hidden_sidechain(self):
        song, drums, lead = panel_song()
        surf = self.surface(song)
        sim = ProbeSim(surf, {lead: drums})
        # Clicking AUTO ADD LISTENERS with ADD PRE-FX ON automatically pings & probes without pressing PING ALL
        self.insert(with_start=True)
        self.assertEqual(sim.rounds, [7])
        self.assertEqual([d.name for d in lead.devices], [LISTENER, LISTENER, "Pro-C 3", LISTENER])
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 131)

    def test_listeners_saved_before_v032_are_upgraded_keeping_their_state(self):
        song, drums, lead = panel_song(n_pads=1)
        surf = self.surface(song)
        self.insert(with_start=True)
        ProbeSim(surf, {lead: drums})
        self.ping_all()
        sync = by_pos(lead, 1.0)[0]
        key = pint(sync, "Probe Key", constants.MAX_LISTENER_ID)
        end_id = pint(listeners(drums)[-1], "Listener ID", constants.MAX_LISTENER_ID)
        self.assertGreater(key, 0)
        self.assertEqual(key, end_id)
        lead_id = pint(lead.devices[-1], "Listener ID", constants.MAX_LISTENER_ID)
        self._surf.disconnect()  # set reopened: the key is known only from the saved Probe Key
        self.surface(song)
        old = listeners(lead) + listeners(drums)
        for d in old:  # saved by v0.3.1: everything but the version parameter
            d.parameters = [p for p in d.parameters if p.name != "Listener Version"]
        res = self.scan()
        rows = {r["name"].split("  [")[0]: r for r in res["rows"]}
        self.assertEqual(rows["Lead"]["lv"], 0)
        self.assertEqual(res["version"], constants.VERSION)
        self.assertTrue(any("older than v%s" % constants.VERSION in w for w in res["warnings"]))
        self.insert()
        self.assertFalse(any(d in old for d in listeners(lead) + listeners(drums)))
        self.assertEqual([d.name for d in lead.devices], [LISTENER, LISTENER, "Pro-C 3", LISTENER])
        self.assertEqual(pint(by_pos(lead, 1.0)[0], "Probe Key", constants.MAX_LISTENER_ID), key)
        self.assertEqual(pint(listeners(drums)[-1], "Listener ID", constants.MAX_LISTENER_ID), end_id)
        self.assertEqual(pint(lead.devices[-1], "Listener ID", constants.MAX_LISTENER_ID), lead_id)
        res = self.scan()
        self.assertFalse(any("older than" in w for w in res["warnings"]))
        self.assertTrue(all(r["lv"] in (-1, constants.VERSION_CODE) for r in res["rows"]))
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 131)
        # Reload: the carried Probe Key + the key End's carried Listener ID still find the key
        self._surf.disconnect()
        self.surface(song)
        res = self.scan()
        self.assertEqual(res["scAligned"], 1)
        self.assertEqual(psamples(by_pos(lead, 1.0)[0], "Align Delay"), 131)

    def test_listener_on_another_build_asks_for_the_installer(self):
        song, drums, lead = panel_song()
        self.surface(song)
        self.insert(with_start=True)
        before = [list(t.devices) for t in song.tracks]
        param(lead.devices[-1], "Listener Version").value = 301 / float(constants.MAX_VERSION_CODE)
        res = self.scan()
        self.assertTrue(any("plug-in is v0.3.1" in w and "run the installer" in w for w in res["warnings"]))
        self.assertEqual({r["name"].split("  [")[0]: r["lv"] for r in res["rows"]}["Lead"], 301)
        self.insert()  # nothing to replace: a different build isn't fixed by re-inserting
        self.assertEqual([list(t.devices) for t in song.tracks], before)

    def test_version_code_matches_cpp(self):
        self.assertEqual(constants._version_code("0.3.1"), 301)
        self.assertEqual(constants._version_code("12.34.56"), 123456)
        self.assertEqual(constants._version_str(302), "0.3.2")
        hdr = os.path.join(os.path.dirname(__file__), "..", "..", "VST3_Plugin", "src", "core", "pdc_version.h")
        with open(hdr) as f:
            self.assertIn('#define PDCFIXER_VERSION_STR "%s"' % constants.VERSION, f.read())

    def test_ext_out_track_never_bursts(self):
        # Drums goes straight to an audio interface output: a burst there would be heard, so it isn't tested
        song, drums, lead = panel_song()
        drums.output_routing_type = MockRoutingType("Ext. Out")
        surf = self.surface(song)
        self.insert(with_start=True)
        sim = ProbeSim(surf, {lead: drums})
        self.ping_all()
        self.assertEqual(sim.rounds, [6])  # 6 key tracks (Drums left out): warm-up + 4 coded rounds + control
        self.assertEqual(pint(listeners(drums)[-1], "Probe Code", constants.MAX_PROBE_MASK), 0)
        self.assertEqual([d.name for d in lead.devices], [LISTENER, "Pro-C 3", LISTENER])

    def test_cue_mode_solo_skips_the_probe(self):
        song, drums, lead = panel_song()
        song.solo_in_place = False
        song.tracks[2].solo = True
        surf = self.surface(song)
        self.insert(with_start=True)
        sim = ProbeSim(surf, {lead: drums})
        res = self.ping_all()
        self.assertEqual(sim.rounds, [])
        self.assertTrue(any("soloed in Cue mode" in w for w in res["warnings"]))

    def test_no_probe_without_hidden_keys(self):
        surf = self.surface(MockSong([MockTrack(1, "Audio", devices=[MockDevice("Utility", class_name="StereoGain")])]))
        self.insert(with_start=True)
        sim = ProbeSim(surf, {})
        self.ping_all()
        self.assertEqual(sim.rounds, [])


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


class _ListenableParam(MockParam):
    def __init__(self, name, value=0.0, mn=-1.0, mx=1.0):
        super().__init__(name, mn, mx, value)
        self._listeners = []

    def add_value_listener(self, cb):
        self._listeners.append(cb)

    def remove_value_listener(self, cb):
        if cb in self._listeners:
            self._listeners.remove(cb)

    def set_live_value(self, v):
        self.value = v
        for cb in list(self._listeners):
            cb()


class MixerStereoAndLiveListenerTests(SurfaceCase):
    """P0-1 (stereo balance pan, split-stereo pan, nested group pan, crossfader A/B),
    P0-4 (live mixer listeners push gains.json immediately without a full re-solve), and
    P1-2 (1-sample ping readout jitter hysteresis)."""

    def _make_live_track(self, ptr, name, devices=None, is_foldable=False):
        tr = MockTrack(ptr, name, is_foldable=is_foldable, devices=devices)
        tr._mute_listeners = []
        tr.add_mute_listener = lambda cb: tr._mute_listeners.append(cb)
        tr.remove_mute_listener = lambda cb: tr._mute_listeners.remove(cb) if cb in tr._mute_listeners else None
        tr.mixer_device.volume = _ListenableParam("Track Volume", 0.85, 0.0, 1.0)
        tr.mixer_device.panning = _ListenableParam("Track Panning", 0.0, -1.0, 1.0)
        tr.mixer_device.panning_mode = 0
        tr.mixer_device.left_split_stereo = _ListenableParam("Left Split", -1.0, -1.0, 1.0)
        tr.mixer_device.right_split_stereo = _ListenableParam("Right Split", 1.0, -1.0, 1.0)
        tr.mixer_device.crossfade_assign = 1
        return tr

    def test_stereo_pan_split_pan_group_and_crossfader(self):
        grp = self._make_live_track(10, "Drums", is_foldable=False)
        grp.is_foldable = True
        hats = self._make_live_track(1, "Hats", devices=[MockDevice("EQ", latency=64)])
        hats.group_track = grp
        split = self._make_live_track(2, "Split", devices=[MockDevice("EQ", latency=64)])
        song = MockSong([grp, hats, split])
        song.master_track.mixer_device.crossfader = _ListenableParam("Crossfader", 0.0, -1.0, 1.0)
        self.surface(song)
        self.insert()

        # Hard-left stereo balance on Hats: gainLQ=10000, gainRQ=0
        hats.mixer_device.panning.value = -1.0
        # Split-stereo L<->R swap on Split: lPan=+1, rPan=-1 -> gLL=0, gRR=0, gLR=10000, gRL=10000
        split.mixer_device.panning_mode = 1
        split.mixer_device.left_split_stereo.value = 1.0
        split.mixer_device.right_split_stereo.value = -1.0
        res = self.scan()
        rows = {r["name"].split("  [")[0]: r for r in res["rows"]}
        self.assertEqual(rows["Hats"]["gainLQ"], 10000)
        self.assertEqual(rows["Hats"]["gainRQ"], 0)
        self.assertEqual((rows["Split"]["gainLQ"], rows["Split"]["gainRQ"],
                          rows["Split"]["gainLRQ"], rows["Split"]["gainRLQ"]), (0, 0, 10000, 10000))

        # Assign Hats's group to A (0) and move crossfader full B (+1.0) -> Hats attenuated to 0
        grp.mixer_device.crossfade_assign = 0
        song.master_track.mixer_device.crossfader.value = 1.0
        res = self.scan()
        rows = {r["name"].split("  [")[0]: r for r in res["rows"]}
        self.assertEqual((rows["Hats"]["gainLQ"], rows["Hats"]["gainRQ"]), (0, 0))

    def test_live_mixer_listeners_push_gains_immediately_and_detach(self):
        tr = self._make_live_track(1, "Lead", devices=[MockDevice("EQ", latency=64)])
        song = MockSong([tr])
        song.master_track.mixer_device.crossfader = _ListenableParam("Crossfader", 0.0, -1.0, 1.0)
        surf = self.surface(song)
        self.insert()
        self.scan()
        self.assertGreater(len(surf._mixer_listeners), 0)

        gains_path = os.path.join(self._tmp.name, "gains.json")
        # Fire live pan change (hard right) -> writes gains.json immediately without a scan
        tr.mixer_device.panning.set_live_value(1.0)
        self.assertTrue(os.path.exists(gains_path))
        with open(gains_path, "r", encoding="utf-8") as f:
            g1 = json.load(f)
        by_ch = {entry[0]: entry[1:] for entry in g1["g"]}
        self.assertEqual(by_ch[1][:2], [0, 10000])

        # Rapid follow-up mute inside 25ms throttle sets _mixer_dirty and flushes on next update_display()
        tr.mute = True
        for cb in list(tr._mute_listeners):
            cb()
        surf.update_display()
        with open(gains_path, "r", encoding="utf-8") as f:
            g2 = json.load(f)
        self.assertGreater(g2["ts"], g1["ts"])
        by_ch2 = {entry[0]: entry[1:] for entry in g2["g"]}
        self.assertEqual(by_ch2[1][:2], [0, 0])

        # Disconnect cleanly detaches all listeners and removes gains.json
        surf.disconnect()
        self.assertEqual(surf._mixer_listeners, [])
        self.assertEqual(tr.mixer_device.panning._listeners, [])
        self.assertFalse(os.path.exists(gains_path))

    def test_one_sample_ping_jitter_hysteresis(self):
        kick = MockTrack(1, "Kick", devices=[MockDevice("EQ", latency=100)])
        bass = MockTrack(2, "Bass", devices=[MockDevice("Comp", class_name="CompressorDevice", sc_source=kick)])
        song = MockSong([kick, bass])
        self.surface(song)
        self.insert(with_start=True)
        # First scan settles unreported = 40 (measured = 140, manual = 100)
        end_k = listeners(kick)[-1]
        param(end_k, "Measured Latency").value = 140.0 / constants.MAX_MANUAL_LAT
        self.scan()
        sync_b = by_pos(bass, 1.0)[0]
        self.assertEqual(psamples(sync_b, "Align Delay"), 140)

        # +/-1 sample readout wobble (141) on next 2s solve is suppressed (keeps 140 -> zero churn)
        param(end_k, "Measured Latency").value = 141.0 / constants.MAX_MANUAL_LAT
        self.scan()
        self.assertEqual(psamples(sync_b, "Align Delay"), 140)

        # Real >=2 sample change (150) updates immediately
        param(end_k, "Measured Latency").value = 150.0 / constants.MAX_MANUAL_LAT
        self.scan()
        self.assertEqual(psamples(sync_b, "Align Delay"), 150)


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


if __name__ == "__main__":
    unittest.main()
