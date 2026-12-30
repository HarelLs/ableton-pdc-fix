# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""The sidechain probe, and upgrades of listeners from older versions."""
import json
import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    LISTENER, MockChain, MockRoutingType, MockDevice, param, pval, psamples, listeners, by_pos, MockTrack, MockSong,
    SurfaceCase, pint)
from PDCFixer import constants, layout, sidechain  # noqa: E402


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

    def test_probe_finds_hidden_sidechain_inside_an_instrument_rack_chain(self):
        drums = MockTrack(11, "Drums", has_midi=True, has_audio=False,
                          devices=[MockDevice("Drum Rack", dev_type=1, class_name="DrumGroupDevice", latency=131)])
        chain = MockChain("Bass", [MockDevice("Wavetable", dev_type=1), MockDevice("Pro-C 3")])
        inst = MockDevice("Rack", dev_type=1, class_name="InstrumentGroupDevice", chains=[chain])
        lead = MockTrack(12, "Lead", has_midi=True, has_audio=False, devices=[inst])
        song = MockSong([drums, lead])
        surf = self.surface(song)
        self.insert(with_start=True)
        c_end = chain.devices[-1]
        orig = surf._probe_collect

        def collect():
            code = pint(listeners(drums)[-1], "Probe Code", constants.MAX_PROBE_MASK)
            param(c_end, "Probe Result").value = float(code | 1) / constants.MAX_PROBE_MASK
            orig()
        surf._probe_collect = collect
        res = self.ping_all()
        self.assertEqual(res["scAligned"], 1)
        self.assertEqual([d.name for d in chain.devices], ["Wavetable", LISTENER, LISTENER, "Pro-C 3", LISTENER])
        sync = chain.devices[2]
        self.assertEqual((pval(sync, "Position"), psamples(sync, "Align Delay")), (1.0, 131))
        # Reload restores the probed key on the Sync Point inside the rack chain
        self._surf.disconnect()
        self.surface(song)
        self.assertEqual(self.scan()["scAligned"], 1)
        self.assertEqual(psamples(chain.devices[2], "Align Delay"), 131)

    def test_no_probe_without_hidden_keys(self):
        surf = self.surface(MockSong([MockTrack(1, "Audio", devices=[MockDevice("Utility", class_name="StereoGain")])]))
        self.insert(with_start=True)
        sim = ProbeSim(surf, {})
        self.ping_all()
        self.assertEqual(sim.rounds, [])


class RackProbeTests(SurfaceCase):
    def test_probe_finds_a_plugin_inside_an_effect_rack_and_survives_reload(self):
        song, drums, lead = panel_song()
        rack = MockDevice("Audio Effect Rack", class_name="AudioEffectGroupDevice")
        rack.can_have_chains = True
        rack.chains = [MockChain("Chain", [lead.devices[0]])]
        lead.devices = [rack]
        surf = self.surface(song)
        self.insert(with_start=True)
        ProbeSim(surf, {lead: drums})
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        surf.pump()
        self.assertEqual([d.name for d in lead.devices], [LISTENER, LISTENER, "Audio Effect Rack", LISTENER])
        sync = lead.devices[1]
        self.assertEqual(psamples(sync, "Align Delay"), 131)
        self.assertGreater(pint(sync, "Probe Key", constants.MAX_LISTENER_ID), 0)
        self._surf.disconnect()
        self.surface(song)
        self.scan()
        self.assertEqual(psamples(lead.devices[1], "Align Delay"), 131)


class ManyTracksTests(SurfaceCase):
    def test_tracks_past_the_last_channel_are_not_measured(self):
        tracks = [MockTrack(100 + i, "T%d" % i) for i in range(130)]
        surf = self.surface(MockSong(tracks))
        own = [n.channel for n in surf._build_model(0, relayout=False).nodes]
        self.assertEqual(len(own), len(set(own)))  # far more than the old 127 channels
        with mock.patch("PDCFixer.surface.MAX_CHANNELS", 128):
            self._check_overflow(surf)

    def _check_overflow(self, surf):
        nodes = [n for n in surf._build_model(0, relayout=False).nodes if not n.entry["isMaster"]]
        own = [n.channel for n in nodes if not n.overflow]
        self.assertEqual(len(own), len(set(own)))
        self.assertNotIn(127, own)
        self.assertTrue(all(not n.pingable for n in nodes if n.overflow))
        self.assertEqual(sum(n.overflow for n in nodes), 130 - 126)  # with a table of 128


class StuckPingTests(SurfaceCase):
    def start_probe(self):
        song, _drums, _lead = panel_song()
        surf = self.surface(song)
        self.insert(with_start=True)
        return song, surf

    def test_a_probe_step_that_fails_ends_the_ping(self):
        _song, surf = self.start_probe()

        def deleted_meanwhile():
            raise RuntimeError("the track was deleted")

        surf._probe_collect = deleted_meanwhile
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        surf.pump()
        self.assertFalse(surf._is_pinging)
        self.assertIsNone(surf._probe)

    def test_steps_scheduled_before_stop_are_dropped(self):
        _song, surf = self.start_probe()
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        old, surf._scheduled = surf._scheduled, []
        self.assertTrue(old)
        self.rpc({"cmd": "stop"})
        self.rpc({"cmd": "ping_all", "mode": 0, "bypass": 0})
        waiting = len(surf._scheduled)
        for step in old:
            step()
        self.assertEqual(len(surf._scheduled), waiting)  # no second measuring loop


if __name__ == "__main__":
    unittest.main()
