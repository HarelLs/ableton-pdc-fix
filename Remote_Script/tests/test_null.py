# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""What the NULL / DIFF monitor is told: delays, gains and pans of every track."""
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    MockParam, MockDevice, param, psamples, listeners, by_pos, MockTrack, MockSong, SurfaceCase, kick_bass_song)
from PDCFixer import constants  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
