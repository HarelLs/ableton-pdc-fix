import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
import PDCFixer  # noqa: E402


class MockParam:
    def __init__(self, name, mn=0.0, mx=1.0, value=0.0):
        self.name = name
        self.min = mn
        self.max = mx
        self.value = value


class MockDevice:
    def __init__(self, name, dev_type=2, class_name="PluginDevice", latency=0):
        self.name = name
        self.type = dev_type
        self.class_name = class_name
        self.latency_in_samples = latency
        self.can_have_chains = False
        self.chains = []
        self.return_chains = []
        if name == "PDCListen":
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
            ]
        else:
            self.parameters = []


class MockTrackView:
    def __init__(self):
        self.device_insert_mode = 0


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

    def delete_device(self, idx):
        del self.devices[idx]


class MockSongView:
    def __init__(self, tracks):
        self.selected_track = tracks[0]


class MockSong:
    def __init__(self):
        self.tracks = [
            MockTrack(1, "Audio 1", devices=[MockDevice("Compressor", latency=128)]),
            MockTrack(2, "Synth", has_midi=True, has_audio=False,
                      devices=[MockDevice("Operator", dev_type=1, latency=64), MockDevice("Reverb", latency=256)]),
        ]
        self.return_tracks = []
        self.master_track = MockTrack(999, "Master", devices=[MockDevice("PDCFixer Control")])
        self.view = MockSongView(self.tracks)
        self.is_playing = False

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
                    MockBrowserItem("PDCListen", is_loadable=True),
                ])
            ])
        ])

    def load_item(self, item):
        self._song.view.selected_track.devices.append(MockDevice(item.name))


class MockApp:
    def __init__(self, song):
        self.browser = MockBrowser(song)


class TestableSurface(PDCFixer.PDCFixerControlSurface):
    def __init__(self):
        self._mock_song = MockSong()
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


class RemoteScriptTests(unittest.TestCase):
    def test_portless_ipc_auto_insert_and_scan(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            os.environ["PDCFIXER_IPC_DIR"] = tmpdir
            surf = TestableSurface()
            try:
                req_path = os.path.join(tmpdir, "req.json")
                resp_path = os.path.join(tmpdir, "resp.json")

                def rpc(seq, payload):
                    msg = dict(payload)
                    msg["seq"] = seq
                    with open(req_path, "w", encoding="utf-8") as f:
                        json.dump(msg, f)
                    surf.update_display()
                    with open(resp_path, "r", encoding="utf-8") as f:
                        return json.load(f)

                # 1) Initial heartbeat + ping_bridge via portless file IPC
                ping = rpc(1, {"cmd": "ping_bridge"})
                self.assertTrue(ping["ok"])
                self.assertEqual(ping["seq"], 1)

                # 2) Auto-insert with Pre-FX Start + End (no Track 1 seed, no sockets, no keystrokes)
                res = rpc(2, {"cmd": "auto_insert", "with_start": True, "mode": 0, "bypass": 0})
                self.assertTrue(res["ok"])
                surf.pump()

                devs1 = [d.name for d in surf._mock_song.tracks[0].devices]
                self.assertEqual(devs1, ["PDCListen", "Compressor", "PDCListen"])

                devs2 = [d.name for d in surf._mock_song.tracks[1].devices]
                self.assertEqual(devs2, ["Operator", "PDCListen", "Reverb", "PDCListen"])

                # Master track keeps PDCFixer Control
                mdevs = [d.name for d in surf._mock_song.master_track.devices]
                self.assertIn("PDCFixer Control", mdevs)

                scan = rpc(3, {"cmd": "scan", "mode": 0, "bypass": 0})
                self.assertTrue(scan["ok"])
                self.assertEqual(scan["onCount"], 3)
                self.assertEqual(scan["pingCount"], 3)
                self.assertEqual(scan["missCount"], 0)
                self.assertEqual(scan["maxLat"], 320)

                # Snap to Bar (mode=1): tracks switch to mode=1, Master bus stays in mode=0 (0 delay)
                scan_bar = rpc(4, {"cmd": "scan", "mode": 1, "bypass": 0})
                self.assertTrue(scan_bar["ok"])
                t1_mode = [p.value for p in surf._mock_song.tracks[0].devices[-1].parameters if p.name == "Mode"][0]
                m_end = [d for d in surf._mock_song.master_track.devices if d.name == "PDCListen"][-1]
                m_mode = [p.value for p in m_end.parameters if p.name == "Mode"][0]
                self.assertEqual(t1_mode, 1.0)
                self.assertEqual(m_mode, 0.0)

                # Remove all listeners must leave PDCFixer Control intact
                rem = rpc(5, {"cmd": "remove_all"})
                self.assertEqual(rem["onCount"], 0)
                self.assertEqual([d.name for d in surf._mock_song.master_track.devices], ["PDCFixer Control"])
            finally:
                surf.disconnect()
                os.environ.pop("PDCFIXER_IPC_DIR", None)


if __name__ == "__main__":
    unittest.main()
