# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""A stand-in for the parts of Live's Python objects that the Remote Script uses, for the tests here."""
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
import PDCFixer  # noqa: E402
from PDCFixer import constants, params  # noqa: E402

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
                MockParam("Long Latency", 0.0, 1.0, 0.0),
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


def pint(dev, name, mx):
    return int(round(pval(dev, name) * mx))
