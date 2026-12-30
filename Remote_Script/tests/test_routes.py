# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""Wiring that only the saved set shows."""
import builtins
import gzip
import io
import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    LISTENER, MockParam, MockChain, MockDevice, psamples, listeners, by_pos, MockTrack, MockSong, SurfaceCase, pint)
from PDCFixer import settings, constants, null_monitor, sidechain  # noqa: E402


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

    def _read(self, surf, enable=True):
        if enable and not surf._settings.read_set:
            surf._settings.set_read_set(True)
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

    def _watch_opens(self):
        """Every path anything opens or looks at the date of from here on."""
        seen = []
        real_open, real_gzip, real_time = io.open, gzip.open, os.path.getmtime
        for target, name, real in ((builtins, "open", real_open), (gzip, "open", real_gzip), (os.path, "getmtime", real_time)):
            def spy(path, *a, _real=real, **kw):
                seen.append(str(path))
                return _real(path, *a, **kw)
            p = mock.patch.object(target, name, spy)
            p.start()
            self.addCleanup(p.stop)
        return lambda: [x for x in seen if x.endswith(".als")]

    def test_read_als_off_never_touches_the_saved_set(self):
        song, kick, lead = self._duck_song([MockDevice("Simpler", dev_type=1, latency=300)])
        surf = self.surface(song)
        self.insert(with_start=True)
        self._save(song, [self.OURS, self._plug("AudioIn/Track.50/PostFxOut") + self.OURS])
        opened = self._watch_opens()
        # Off by default: never touches the saved set until the user ticks READ .ALS
        self.assertFalse(self.scan()["readSet"])
        self._read(surf, enable=False)
        self.assertEqual(opened(), [])
        with self.assertRaises(settings.ReadingIsOff):
            surf._settings.open_set(song.file_path)

        # Switching it on reads the saved set
        self.assertTrue(self.rpc({"cmd": "set_read_set", "on": True, "mode": 0, "bypass": 0})["readSet"])
        self._read(surf, enable=False)
        self.assertTrue(opened())
        self.assertTrue(surf._saved_keys)

        surf._routes_file = None  # as if about to read it again
        res = self.rpc({"cmd": "set_read_set", "on": False, "mode": 0, "bypass": 0})
        self.assertFalse(res["readSet"])
        self.assertIn("not opened", res["status"])
        self.assertEqual((surf._saved_keys, surf._saved_delays, surf._saved_sends), ({}, {}, {}))
        before = len(opened())
        self._read(surf, enable=False)
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        surf.pump()
        self._read(surf, enable=False)
        self.assertEqual(len(opened()), before)
        with self.assertRaises(settings.ReadingIsOff):
            surf._settings.open_set(song.file_path)

        # After a restart, with any set, it is still off
        surf.disconnect()
        surf = self.surface(song)
        self._read(surf, enable=False)
        self.assertEqual(len(opened()), before)
        self.assertFalse(self.scan()["readSet"])
        self.assertTrue(self.rpc({"cmd": "set_read_set", "on": True, "mode": 0, "bypass": 0})["readSet"])
        self._read(surf, enable=False)
        self.assertGreater(len(opened()), before)
        self.assertTrue(surf._saved_keys)

    def test_reading_stops_at_once_and_an_unclear_choice_means_off(self):
        song, _kick, _lead = self._duck_song([MockDevice("Simpler", dev_type=1)])
        surf = self.surface(song)
        surf._settings.set_read_set(True)
        self.insert()
        self._save(song, [self.OURS, self._plug("AudioIn/Track.50/PostFxOut") + self.OURS])
        for _ in range(20):
            surf._routes_next = 0.0
            surf.update_display()
            if surf._routes_job is not None:
                break
        reader = surf._routes_job["reader"]
        self.rpc({"cmd": "set_read_set", "on": False})
        self.assertIsNone(surf._routes_job)
        self.assertIsNone(reader._file)
        path = os.path.join(self._tmp.name, "settings.json")
        for text in ("", "{", "[]", '{"readSet":"yes"}', '{"readSet":1}', "{}"):
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            self.assertFalse(settings.Settings().read_set, text)
        os.remove(path)
        self.assertFalse(settings.Settings().read_set)

    def test_choice_that_cannot_be_stored_still_holds(self):
        surf = self.surface(MockSong([MockTrack(1, "A")]))
        with mock.patch.object(settings, "_atomic_write_json", side_effect=OSError):
            res = self.rpc({"cmd": "set_read_set", "on": True})
        self.assertTrue(res["readSet"])
        self.assertIn("until Live is closed", res["status"])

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


if __name__ == "__main__":
    unittest.main()
