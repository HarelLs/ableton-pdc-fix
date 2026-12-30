"""Every way to wire a sidechain in Live, checked against a stand-in for Live's delay compensation.

LiveTiming below knows nothing of the Remote Script's model: it works out when the audio and the key reach each
ducker from the devices, the wiring and the Align Delay of our listeners alone, by the rules measured in Live 12.4
(see model.py).
"""
import itertools
import os
import random
import re
import sys
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    LISTENER, MockChain, MockDevice, MockParam, MockRoutingChannel, MockSong, MockTrack, SurfaceCase, by_pos,
    listeners, param, pint, psamples, pval)
from PDCFixer import constants  # noqa: E402

COMP = "CompressorDevice"
RACK = "AudioEffectGroupDevice"


def comp(name, key, tap="Post FX"):
    return MockDevice(name, class_name=COMP, sc_source=key, sc_tap=tap)


def fx(latency, name="FX", class_name="Eq8"):
    return MockDevice(name, class_name=class_name, latency=latency)


def rack(name, *chains, **kw):
    kit = kw.get("kit", False)
    return MockDevice(name, dev_type=1 if kit else 2, class_name="DrumGroupDevice" if kit else RACK, chains=[
        MockChain(n, devs) for n, devs in chains])


def inside(track):
    out = []

    def walk(devs):
        for d in devs:
            for ch in d.chains if d.can_have_chains else ():
                out.extend(x for x in ch.devices if x.name == LISTENER)
                walk(ch.devices)
    walk(track.devices)
    return out


class LiveTiming:
    def __init__(self, song):
        self.song = song

    def lat(self, d):
        if d.name == LISTENER:
            return psamples(d, "Align Delay")
        if d.can_have_chains:
            return max([sum(self.lat(x) for x in ch.devices) for ch in d.chains] or [0])
        return d.latency_in_samples

    def out(self, t):
        return self.start(t) + sum(self.lat(d) for d in t.devices)

    def start(self, t):
        waits = []
        if t is self.song.master_track or t in self.song.return_tracks:
            waits = list(self.song.tracks)
            for i, r in enumerate(self.song.return_tracks):
                n = self.song.return_tracks.index(t) if t in self.song.return_tracks else None
                if n is None or (r is not t and getattr(r, "sends_enabled", {}).get(n)):
                    waits.append(r)
        else:
            waits = [c for c in self.song.tracks if c.group_track is t]
        return max([self.out(w) for w in waits] or [0])

    def _chains(self, devs, at, path=""):
        """(path of names, latency at its start, devices)"""
        for d in devs:
            if d.can_have_chains:
                for ch in d.chains:
                    name = path + d.name + " | " + ch.name
                    yield name, at, ch.devices
                    for x in self._chains(ch.devices, at, name + " | "):
                        yield x
            at += self.lat(d)

    def tap(self, t, tap):
        at, devs = self.start(t), t.devices
        if "|" in tap:
            path, _, tap = tap.rpartition(" | ")
            at, devs = next((a, d) for n, a, d in self._chains(devs, at) if n == path)
        if tap != "Pre FX":
            return at + sum(self.lat(d) for d in devs)
        for i, d in enumerate(devs):
            if d.type == 1:
                return at + sum(self.lat(x) for x in devs[:i + 1])
        return at

    def errors(self):
        """Name of each ducker -> how many samples later than its key the audio is (its duck comes that early)."""
        out = {}
        for t in list(self.song.tracks) + list(self.song.return_tracks) + [self.song.master_track]:
            start = self.start(t)
            for at, devs in [(start, t.devices)] + [(a, d) for _n, a, d in self._chains(t.devices, start)]:
                for d in devs:
                    if d.class_name == COMP and d.input_routing_type.attached_object is not None:
                        key = self.tap(d.input_routing_type.attached_object, d.input_routing_channel.display_name)
                        out[d.name] = at - key
                    at += self.lat(d)
        return out


class WiringCase(SurfaceCase):
    def song(self, *tracks, **kw):
        song = MockSong(list(tracks))
        song.return_tracks = list(kw.get("returns", ()))
        return song

    def solve(self, song, with_start=False):
        """Adds the listeners, checks the promise and returns (Live's error per ducker, warnings)."""
        surf = self.surface(song)
        self.insert(with_start=with_start)
        for t in song.return_tracks:
            for n, on in getattr(t, "sends_enabled", {}).items():
                surf._saved_sends[(t._live_ptr, n)] = on
        for _ in range(2):  # the second look must not change anything
            self.scan()
        warnings = list(surf._last_model.warnings)
        errors = LiveTiming(song).errors()
        self.check(errors, warnings)
        return errors, warnings

    def check(self, errors, warnings):
        for name, off in errors.items():
            said = [w for w in warnings if "'%s'" % name in w]
            if any("feedback" in w or "sidechain each other" in w for w in said):
                continue
            told = [re.search(r"ducks (\d+) smp (early|late)", w) for w in said]
            told = [int(m.group(1)) * (1 if m.group(2) == "early" else -1) for m in told if m]
            self.assertEqual(told, [off] if off else [], (name, off, warnings))


class RackTests(WiringCase):
    def test_key_inside_a_drum_rack_is_delayed_in_its_chain(self):
        """The kick of a kit keys a compressor behind latency: nothing on the kit's track can delay just the kick."""
        kit = rack("Kit", ("Kick", [MockDevice("Simpler", dev_type=1)]),
                   ("Snare", [MockDevice("Simpler", dev_type=1), fx(131)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit])
        pad = MockTrack(2, "Pad", devices=[fx(446), comp("Duck", drums, "Kit | Kick | Post FX")])
        song = self.song(drums, pad)
        errors, _ = self.solve(song)
        self.assertEqual(errors, {"Duck": 0})
        self.assertEqual([d.name for d in kit.chains[0].devices], ["Simpler", LISTENER])
        self.assertEqual([d.name for d in kit.chains[1].devices], ["Simpler", "FX"])
        self.assertEqual(psamples(inside(drums)[0], "Align Delay"), 446)
        self.assertEqual(psamples(listeners(drums)[-1], "Align Delay"), 0)
        # The kick alone isn't slower than the snare now, so the kit's track doesn't start later than it must
        self.assertEqual(LiveTiming(song).out(drums), 446)
        self.insert()  # nothing more to add
        self.assertEqual(len(inside(drums)), 1)
        self.rpc({"cmd": "remove_all"})
        self.assertEqual(inside(drums), [])

    def test_kick_of_a_kit_ducks_its_neighbour_and_the_whole_kit(self):
        kit = rack("Kit", ("Kick", [MockDevice("Simpler", dev_type=1)]),
                   ("Bass", [MockDevice("Simpler", dev_type=1), fx(200)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit, comp("Bus", None)])
        kit.chains[1].devices.append(comp("In", drums, "Kit | Kick | Post FX"))
        drums.devices[1] = comp("Bus", drums, "Kit | Kick | Post Mixer")
        errors, _ = self.solve(self.song(drums))
        self.assertEqual(errors, {"Bus": 0, "In": 0})

    def test_duckers_in_parallel_chains_get_their_own_sync_points(self):
        kick = MockTrack(1, "Kick", devices=[fx(50)])
        bands = rack("Bands", ("Low", [comp("L", kick)]), ("Mid", [fx(300), comp("M", kick)]),
                     ("High", [fx(80), rack("Deep", ("A", [fx(5), comp("H", kick)]), ("B", [comp("B", kick)]))]))
        errors, _ = self.solve(self.song(kick, MockTrack(2, "Bass", devices=[bands])))
        self.assertEqual(errors, {"L": 0, "M": 0, "H": 0, "B": 0})

    def test_one_sync_point_serves_a_rack_that_needs_no_more(self):
        kick = MockTrack(1, "Kick", devices=[fx(50)])
        bands = rack("Bands", ("Low", [comp("L", kick)]), ("High", [comp("H", kick)]))
        bass = MockTrack(2, "Bass", devices=[bands])
        errors, _ = self.solve(self.song(kick, bass))
        self.assertEqual(errors, {"L": 0, "H": 0})
        self.assertEqual((len(inside(bass)), len(listeners(bass))), (0, 2))

    def test_hidden_latency_in_front_of_a_ducker_inside_a_rack(self):
        """A plug-in in front of it may be late without telling: the Sync Point goes behind it and measures."""
        kick = MockTrack(1, "Kick")
        duck = rack("Duck", ("One", [fx(100, "Plug", "PluginDevice"), comp("C", kick)]), ("Dry", []))
        bass = MockTrack(2, "Bass", devices=[duck, fx(10)])
        self.solve(self.song(kick, bass), with_start=True)
        self.assertEqual([d.name for d in duck.chains[0].devices], ["Plug", LISTENER, "C"])
        sync, end = inside(bass)[0], by_pos(bass, 0.0)[0]
        self.assertEqual(psamples(sync, "Manual Latency"), 100)
        param(sync, "Measured Latency").value = 140.0 / constants.MAX_MANUAL_LAT  # 40 more than the plug-in says
        param(end, "Measured Latency").value = 150.0 / constants.MAX_MANUAL_LAT
        self.scan()
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 140)

    def test_chains_are_level_while_measuring(self):
        kick = MockTrack(1, "Kick", devices=[fx(70)])
        duck = rack("Duck", ("One", [fx(5, "Plug", "PluginDevice"), comp("C", kick)]), ("Dry", []))
        bass = MockTrack(2, "Bass", devices=[duck])
        self.solve(self.song(kick, bass), with_start=True)
        sync = inside(bass)[0]
        self.assertEqual(psamples(sync, "Align Delay"), 65)
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        self.assertEqual(psamples(sync, "Align Delay"), 0)
        self.scan()
        self.assertEqual(psamples(sync, "Align Delay"), 0)
        self._surf.pump()
        self.assertEqual(psamples(sync, "Align Delay"), 65)

    def test_tempo_synced_devices_in_parallel_chains_all_wait_for_the_bar(self):
        bands = rack("Bands", ("Low", [fx(100), fx(0, "LFOTool", "PluginDevice")]),
                     ("High", [fx(300), fx(0, "LFOTool", "PluginDevice")]))
        bass = MockTrack(1, "Bass", devices=[fx(20), bands])
        self.surface(self.song(bass))
        self.insert(mode=1)
        res = self.scan(mode=1)
        for sync, ahead in zip(inside(bass), (120, 320)):
            self.assertEqual(param(sync, "Mode").value, 1.0)
            self.assertEqual(psamples(sync, "Manual Latency") + psamples(sync, "Pre-Start Latency"), ahead)
        self.assertEqual(res["maxLat"], 96000)
        kit = rack("Synth", ("One", [fx(0, "LFOTool", "PluginDevice")]), kit=True)  # plays with its instrument
        self._surf.disconnect()
        self.surface(self.song(MockTrack(1, "Keys", devices=[kit])))
        self.insert(mode=1)
        self.assertEqual(len(kit.chains[0].devices), 1)

    def test_chains_of_the_same_name(self):
        """Live tells only the name. Before the set is saved nothing is put into a chain that may be the wrong one."""
        kit = rack("Kit", ("Kick", [fx(10)]), ("Kick", [fx(20)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit])
        pad = MockTrack(2, "Pad", devices=[fx(400), comp("Duck", drums, "Kit | Kick | Post FX")])
        surf = self.surface(self.song(drums, pad))
        self.insert()
        self.assertEqual(inside(drums), [])
        self.assertTrue(any("save the set" in w for w in self.scan()["warnings"]))
        surf._saved_taps[(1, "kit | kick | post fx")] = (((id(kit), 1),), "Post FX")
        self.insert()
        self.assertEqual([len(c.devices) for c in kit.chains], [1, 2])
        self.assertEqual(psamples(inside(drums)[0], "Align Delay"), 380)
        del kit.chains[1]  # deleted since the save
        self.assertEqual(self.scan()["scAligned"], 0)
        drums.devices.remove(kit)
        self.assertTrue(self.scan()["ok"])

    def test_listener_does_not_rename_the_chain_it_is_in(self):
        """Live calls an unnamed chain after its devices, ours included."""
        kit = rack("Kit", ("Sampler | Saturator", [fx(10)]), ("Sampler", [fx(20)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit])
        duck = comp("Duck", drums, "Kit | Sampler | Saturator | Post FX")
        self.solve(self.song(drums, MockTrack(2, "Pad", devices=[fx(400), duck])))
        kit.chains[0].name = "Sampler | Saturator | " + LISTENER
        duck.input_routing_channel = MockRoutingChannel("Kit | %s | Post FX" % kit.chains[0].name)
        self.assertEqual(self.scan()["scAligned"], 1)
        self.assertEqual(psamples(inside(drums)[0], "Align Delay"), 390)

    def test_live_that_cannot_move_a_listener_leaves_nothing_behind(self):
        kit = rack("Kit", ("Kick", [fx(10)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit])
        song = self.song(drums, MockTrack(2, "Pad", devices=[fx(400), comp("Duck", drums, "Kit | Kick | Post FX")]))
        move = song.move_device

        def refuse(dev, target, pos):
            if isinstance(target, MockChain):
                raise RuntimeError("no")
            move(dev, target, pos)
        song.move_device = refuse
        self.solve(song)
        self.assertEqual((len(inside(drums)), len(listeners(drums))), (0, 1))

    def test_old_listener_in_a_chain_is_replaced_where_it_is(self):
        kit = rack("Kit", ("Kick", [fx(10)]), kit=True)
        drums = MockTrack(1, "Drums", devices=[kit])
        self.solve(self.song(drums, MockTrack(2, "Pad", devices=[fx(400), comp("Duck", drums, "Kit | Kick | Post FX")])))
        old = inside(drums)[0]
        old.parameters = [p for p in old.parameters if p.name != "Listener Version"]
        self.assertTrue(any("older than" in w for w in self.scan()["warnings"]))
        self.insert()
        self.assertEqual(len(kit.chains[0].devices), 2)
        self.assertIsNot(inside(drums)[0], old)
        self.assertEqual(psamples(inside(drums)[0], "Align Delay"), 390)

    def test_hidden_latency_inside_drum_and_instrument_racks(self):
        """Chains with post-instrument effects get their own Start + End pair and PdcHub channel; bare pads, reverb
        pads and rack return chains do not. Tapped chains reuse their Chain End as the key-delay lever."""
        kit = rack("Kit",
                   ("Kick", [MockDevice("Simpler", dev_type=1)]),
                   ("Snare", [MockDevice("Simpler", dev_type=1, latency=12), fx(0, "Shifter", "Shifter")]),
                   ("Verb", [MockDevice("Simpler", dev_type=1), fx(0, "Reverb", "Reverb")]), kit=True)
        kit.return_chains = [MockChain("Send", [fx(20)])]
        drums = MockTrack(1, "Drums", devices=[kit])
        pad = MockTrack(2, "Pad", devices=[
            fx(100), comp("KickDuck", drums, "Kit | Kick | Post FX"),
            fx(500), comp("SnareDuck", drums, "Kit | Snare | Post FX"),
            comp("BusDuck", drums, "Post FX")])
        dry = MockTrack(3, "Dry", devices=[fx(10)])
        self.surface(self.song(drums, pad, dry))
        # First without Start: tapped Snare gets a trailing Sync Point; upgrade to with_start promotes it to End
        self.insert(with_start=False)
        self.assertEqual([d.name for d in kit.chains[1].devices], ["Simpler", "Shifter", LISTENER])
        self.insert(with_start=True)
        self.assertEqual([d.name for d in kit.chains[0].devices], ["Simpler", LISTENER])  # bare Kick: tapped Sync only
        self.assertEqual([d.name for d in kit.chains[1].devices], ["Simpler", LISTENER, "Shifter", LISTENER])
        self.assertEqual([d.name for d in kit.chains[2].devices], ["Simpler", "Reverb"])  # reverb pad untouched
        self.assertEqual([d.name for d in kit.return_chains[0].devices], ["FX"])          # return chain untouched

        snare_start, snare_end = kit.chains[1].devices[1], kit.chains[1].devices[-1]
        self.assertEqual((pval(snare_start, "Position"), pval(snare_end, "Position")), (0.5, 0.0))
        self.assertEqual(pval(snare_end, "Grid"), constants._GRID_RACK_END)  # never writes to the NULL timeline
        track_chs = set(pint(listeners(t)[-1], "Channel", constants.MAX_CHANNELS - 1) + 1 for t in (drums, pad, dry))
        snare_ch = pint(snare_end, "Channel", constants.MAX_CHANNELS - 1) + 1
        self.assertEqual(pint(snare_start, "Channel", constants.MAX_CHANNELS - 1) + 1, snare_ch)
        self.assertNotIn(snare_ch, track_chs | {constants.MAX_CHANNELS})
        self.assertEqual((psamples(snare_end, "Pre-Start Latency"), psamples(snare_end, "Manual Latency")), (12, 12))

        # Snare hides 446 smp (measured = 12 + 446 = 458): Snare is at 458, SnareDuck is at 600 -> Snare End pads 142
        param(snare_end, "Measured Latency").value = 458.0 / constants.MAX_MANUAL_LAT
        res = self.scan()
        self.assertEqual(res["scAligned"], 3)
        self.assertEqual(psamples(kit.chains[0].devices[-1], "Align Delay"), 100)  # Kick (0) -> KickDuck (100)
        self.assertEqual(psamples(snare_end, "Align Delay"), 142)                  # Snare (458) -> SnareDuck (600)
        self.assertEqual(psamples(listeners(drums)[-1], "Align Delay"), 0)         # Kit exits at 600 == BusDuck (600)
        rows = dict((r["name"].split("  [")[0], r) for r in res["rows"])
        self.assertEqual(rows["Drums"]["samples"], 458)
        self.assertTrue(rows["Drums"].get("approx"))
        self.assertTrue(any("hidden latency inside a rack" in w for w in res["warnings"]))
        # Drums is at 600 (458 own + 142 Snare pad inside the rack), Pad at 600, Dry at 10 -> Dry nullDelay = 590
        self.assertEqual(rows["Dry"]["nullDelay"], 590)

    def test_sync_point_behind_hidden_latency_inside_instrument_rack(self):
        """A compressor inside an Instrument Rack chain hears the hidden latency in front of it on that chain's channel."""
        kick = MockTrack(1, "Kick")
        layer = [MockDevice("Wavetable", dev_type=1, latency=20),
                 fx(30, "Plug1", "PluginDevice"),
                 comp("InChain", kick),
                 fx(10, "Plug2", "PluginDevice")]
        inst = MockDevice("Synth", dev_type=1, class_name="InstrumentGroupDevice", chains=[MockChain("A", layer)])
        synth = MockTrack(2, "Synth", devices=[inst])
        self.surface(self.song(kick, synth))
        self.insert(with_start=True)
        devs = inst.chains[0].devices
        self.assertEqual([d.name for d in devs], ["Wavetable", LISTENER, "Plug1", LISTENER, "InChain", "Plug2", LISTENER])
        c_start, c_sync, c_end = devs[1], devs[3], devs[6]
        ch = pint(c_end, "Channel", constants.MAX_CHANNELS - 1)
        self.assertEqual((pint(c_start, "Channel", constants.MAX_CHANNELS - 1),
                          pint(c_sync, "Channel", constants.MAX_CHANNELS - 1)), (ch, ch))
        # Plug1 hides 150 smp (Sync measures 30 + 150 = 180 from Start); Plug2 hides 50 smp (End measures 20 + 240 = 260)
        param(c_sync, "Measured Latency").value = 180.0 / constants.MAX_MANUAL_LAT
        param(c_end, "Measured Latency").value = 260.0 / constants.MAX_MANUAL_LAT
        res = self.scan()
        self.assertEqual(res["scAligned"], 1)
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 200)  # 20 + 30 + 150 (Plug2 is behind InChain)

    def test_long_hidden_latency_inside_a_drum_rack_chain(self):
        kick = MockTrack(1, "Kick")
        kit = rack("Kit", ("Snare", [MockDevice("Simpler", dev_type=1), fx(0, "LinearEQ", "PluginDevice")]), kit=True)
        drums = MockTrack(2, "Drums", devices=[kit])
        pad = MockTrack(3, "Pad", devices=[comp("Duck", drums, "Post FX")])
        self.surface(self.song(kick, drums, pad))
        self.insert(with_start=True)
        snare_end = kit.chains[0].devices[-1]
        param(snare_end, "Measured Latency").value = 3200.0 / constants.MAX_MANUAL_LAT
        res = self.scan()
        rows = dict((r["name"].split("  [")[0], r) for r in res["rows"])
        self.assertEqual(rows["Drums"].get("long"), 3200)
        self.assertEqual(psamples(by_pos(pad, 1.0)[0], "Align Delay"), 0)  # unconfirmed: not applied
        self.rpc({"cmd": "set_long_latency", "track_id": drums._live_ptr, "samples": 3200, "mode": 0, "bypass": 0})
        self._surf.pump()
        res = self.scan()
        rows = dict((r["name"].split("  [")[0], r) for r in res["rows"])
        self.assertTrue(rows["Drums"].get("longOn"))
        self.assertEqual(psamples(by_pos(pad, 1.0)[0], "Align Delay"), 3200)
        self.rpc({"cmd": "set_long_latency", "track_id": drums._live_ptr, "samples": 0, "mode": 0, "bypass": 0})
        self.assertEqual(psamples(by_pos(pad, 1.0)[0], "Align Delay"), 0)

    def test_drum_rack_skips_empty_pads_and_stock_only_chains(self):
        empty_simpler = MockDevice("Simpler", dev_type=1, class_name="OriginalSimpler")
        empty_simpler.sample = None
        empty_simpler.multi_sample_mode = False
        multi_simpler = MockDevice("Simpler", dev_type=1, class_name="OriginalSimpler")
        multi_simpler.sample = None
        multi_simpler.multi_sample_mode = True
        loaded_simpler = MockDevice("Simpler", dev_type=1, class_name="OriginalSimpler")
        loaded_simpler.sample = object()
        loaded_simpler.multi_sample_mode = False
        empty_nested = MockDevice("Empty Rack", dev_type=1, class_name="InstrumentGroupDevice", chains=[])

        kit = rack(
            "Kit-StudioBasic",
            ("Empty Pad", [empty_simpler, fx(0, "Pro-Q 4", "PluginDevice")]),
            ("Empty Nested", [empty_nested, fx(0, "Pro-Q 4", "PluginDevice")]),
            ("Stock Pad", [loaded_simpler, fx(0, "EQ Eight", "Eq8"), fx(0, "Glue", "Compressor2")]),
            ("Multi Pad", [multi_simpler, fx(0, "Soothe2", "PluginDevice")]),
            ("Plugin Pad", [MockDevice("Simpler", dev_type=1), fx(0, "Decapitator", "PluginDevice")]),
            kit=True,
        )
        drums = MockTrack(1, "Drums", has_midi=True, has_audio=False, devices=[kit])
        self.surface(self.song(drums))
        self.insert(with_start=True)
        # Track itself has 0 post-instrument FX -> End only (no Start)
        self.assertEqual(len(listeners(drums)), 1)
        # Empty Simpler, empty nested rack, and stock-only pad get 0 listeners
        self.assertEqual([d.name for d in kit.chains[0].devices], ["Simpler", "Pro-Q 4"])
        self.assertEqual([d.name for d in kit.chains[1].devices], ["Empty Rack", "Pro-Q 4"])
        self.assertEqual([d.name for d in kit.chains[2].devices], ["Simpler", "EQ Eight", "Glue"])
        # Populated multisample pad and populated plug-in pad get Start + End
        self.assertEqual([d.name for d in kit.chains[3].devices], ["Simpler", LISTENER, "Soothe2", LISTENER])
        self.assertEqual([d.name for d in kit.chains[4].devices], ["Simpler", LISTENER, "Decapitator", LISTENER])


class ReturnTests(WiringCase):
    def test_ducked_return_waits_for_every_track(self):
        """The reverb return is as late as the slowest track, though that one doesn't send to it."""
        kick, slow = MockTrack(1, "Kick"), MockTrack(2, "Slow", devices=[fx(900)])
        verb = MockTrack(30, "Verb", devices=[comp("Duck", kick)])
        errors, _ = self.solve(self.song(kick, slow, returns=[verb]))
        self.assertEqual(errors, {"Duck": 0})
        self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 900)

    def test_ducked_return_behind_latency_says_what_to_do(self):
        kick = MockTrack(1, "Kick")
        verb = MockTrack(30, "Verb", devices=[fx(300), comp("Duck", kick)])
        errors, warnings = self.solve(self.song(kick, MockTrack(2, "Slow", devices=[fx(900)]), returns=[verb]))
        self.assertEqual(errors, {"Duck": 300})
        self.assertTrue(any("in front of the devices" in w for w in warnings))

    def test_key_from_a_return(self):
        for behind, own, want in ((0, 0, 0), (40, 0, -40), (0, 25, -25), (40, 25, -65)):
            ret = MockTrack(30, "Ret", devices=[fx(own)])
            t = MockTrack(1, "T", devices=[fx(100), comp("Duck", ret), fx(behind)])
            errors, _ = self.solve(self.song(t, MockTrack(2, "Slow", devices=[fx(1000)]), returns=[ret]))
            self.assertEqual(errors, {"Duck": want})
            self.assertEqual(psamples(by_pos(t, 1.0)[0], "Align Delay"), 900 - behind)  # and not more
            self._surf.disconnect()

    def test_two_tracks_keyed_from_the_same_return_settle(self):
        ret = MockTrack(30, "Ret")
        a = MockTrack(1, "A", devices=[fx(100), comp("Da", ret)])
        b = MockTrack(2, "B", devices=[fx(300), comp("Db", ret)])
        errors, _ = self.solve(self.song(a, b, returns=[ret]))
        self.assertEqual(errors, {"Da": 0, "Db": 0})

    def test_send_between_returns(self):
        """Live waits for an enabled one at any knob (the kick can't be held back for that: B waits for the kick),
        and plays nothing through a disabled one."""
        for enabled, knob, want in ((True, 0.0, 700), (True, 1.0, 700), (False, 1.0, 0)):
            kick = MockTrack(1, "Kick")
            a = MockTrack(30, "A", devices=[comp("Duck", kick)])
            b = MockTrack(31, "B", devices=[fx(700)])
            b.mixer_device.sends = [MockParam("Send A", 0.0, 1.0, knob)]
            b.sends_enabled = {0: enabled}
            errors, _ = self.solve(self.song(kick, returns=[a, b]))
            self.assertEqual(errors, {"Duck": want})
            self.assertEqual(psamples(listeners(kick)[-1], "Align Delay"), 0)  # it would only add latency
            self._surf.disconnect()

    def test_pre_fx_of_a_group_is_delayed_in_front_of_it(self):
        group = MockTrack(20, "Bus", is_foldable=True, devices=[fx(50)])
        a, b = MockTrack(1, "A", devices=[fx(10)]), MockTrack(2, "B", devices=[fx(30)])
        a.group_track = b.group_track = group
        pad = MockTrack(3, "Pad", devices=[fx(400), comp("Duck", group, "Pre FX")])
        errors, _ = self.solve(self.song(group, a, b, pad))
        self.assertEqual(errors, {"Duck": 0})

    def test_pre_fx_of_an_instrument_track_is_behind_the_instrument(self):
        synth = MockTrack(1, "Synth", devices=[MockDevice("Synth", dev_type=1, latency=131), fx(500)])
        pad = MockTrack(2, "Pad", devices=[comp("Duck", synth, "Pre FX")])
        errors, _ = self.solve(self.song(synth, pad))
        self.assertEqual(errors, {"Duck": 0})
        self.assertEqual(psamples(by_pos(pad, 1.0)[0], "Align Delay"), 131)


class RandomWiringTests(WiringCase):
    def _wire(self, rng, top):
        """A small set with everything Live can wire: groups, returns, racks in racks, all kinds of taps."""
        lat = lambda: fx(rng.choice([0, 0, 1, 2, 3]) * top)  # noqa: E731
        tracks = [MockTrack(i + 1, "T%d" % i) for i in range(rng.randint(2, 4))]
        returns = [MockTrack(30 + i, "R%d" % i) for i in range(rng.randint(0, 2))]
        if rng.random() < 0.5:
            tracks[0].is_foldable = True
            for t in tracks[1:]:
                if rng.random() < 0.4:
                    t.group_track = tracks[0]
        song = self.song(*tracks, returns=returns)
        for i, r in enumerate(returns):
            r.sends_enabled = {1 - i: i == 1 and rng.random() < 0.5} if len(returns) > 1 else {}
            r.mixer_device.sends = [MockParam("Send", 0.0, 1.0, rng.choice([0.0, 1.0])) for _ in returns]
        for t in tracks:
            t.mixer_device.sends = [MockParam("Send", 0.0, 1.0, rng.choice([0.0, 1.0])) for _ in returns]
        places = []  # (track, tap)
        homes = []   # lists of devices a ducker can go into
        for t in tracks + returns + [song.master_track]:
            t.devices += [lat() for _ in range(rng.randint(0, 2))]
            homes.append(t.devices)
            places += [(t, "Post FX"), (t, "Post Mixer"), (t, "Pre FX")]
            if rng.random() < 0.4:
                kit = t in tracks and not t.is_foldable and rng.random() < 0.5
                r = rack("K", ("a", [lat()]), ("b", [lat(), rack("N", ("x", [lat()]), ("y", []))]), kit=kit)
                t.devices.insert(0 if kit else rng.randint(0, len(t.devices)), r)
                homes += [c.devices for c in r.chains] + [r.chains[1].devices[1].chains[0].devices]
                places += [(t, "K | %s | %s" % (c, x)) for c in ("a", "b", "b | N | x") for x in ("Post FX", "Pre FX")]
        for n in range(rng.randint(1, 3)):
            home = rng.choice(homes)
            at = rng.randint(0, len(home))
            if home and home[0].type == 1:
                at = max(1, at)  # nothing can be put in front of an instrument
            home.insert(at, comp("D%d" % n, *rng.choice(places)))
        return song

    def test_every_ducker_is_exact_or_the_warning_has_the_number(self):
        exact = total = 0
        for seed in range(400):
            rng = random.Random(seed)
            with self.subTest(seed=seed):
                errors, _ = self.solve(self._wire(rng, 100))
                exact += sum(1 for e in errors.values() if not e)
                total += len(errors)
            self._surf.disconnect()
        self.assertGreater(exact, 0.35 * total)  # (most random wirings can't be lined up at all)

    def test_lines_up_whatever_our_listeners_can_line_up(self):
        """Tries every combination of delays: when one gets all duckers exact, the solver has to as well."""
        checked = 0
        for seed in range(1000, 1300):
            song = self._wire(random.Random(seed), 1)
            errors, warnings = self.solve(song)
            self._surf.disconnect()
            if not any(errors.values()) or any("feedback" in w or "each other" in w for w in warnings):
                continue
            tracks = list(song.tracks) + list(song.return_tracks) + [song.master_track]
            ours = [d for t in tracks for d in listeners(t) + inside(t)]
            if len(ours) > 6:
                continue
            checked += 1
            pads = [param(d, "Align Delay") for d in ours]
            for combo in itertools.product(range(4), repeat=len(pads)):
                for p, v in zip(pads, combo):
                    p.value = v / float(constants.MAX_DELAY_SAMPLES)
                self.assertTrue(any(LiveTiming(song).errors().values()), (seed, combo, errors, warnings))
        self.assertGreater(checked, 5)


if __name__ == "__main__":
    unittest.main()
