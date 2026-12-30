# pyright: reportOptionalMemberAccess=false, reportAttributeAccessIssue=false
# (mock objects get Live attributes assigned per test; self._surf is created in each test)
"""Tracks with automation: where in the song to ping them, and effects that automation switches."""
import gzip
import json
import os
import sys
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.abspath(os.path.dirname(__file__)))
from live_mock import (  # noqa: E402
    LISTENER, MockParam, MockChain, MockDevice, param, pval, psamples, listeners, by_pos, MockTrack, MockSong,
    SurfaceCase)
import PDCFixer  # noqa: E402
from PDCFixer import constants, setfile, spots  # noqa: E402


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
        return int(round(pval(listeners(self.song.tracks[i])[-1], "Switch Delay") * constants.MAX_LONG_UNREPORTED))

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
        return tuple(int(round(pval(d, n) * constants.MAX_LONG_UNREPORTED)) for n in ("Switch Delay", "Held Ahead"))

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

    def test_long_hidden_latency_of_a_switched_effect(self):
        surf = self._setup(("Lead", self._switched(lambda t: 1.0 if t > 100 else 0.0)))
        self._song_data()
        hidden = lambda name, t: 6000 if t > 100 else 0
        self._measure(surf, hidden)
        self.assertEqual(self._switch_delay(), 0)  # not confirmed: nothing is held back for it
        param(listeners(self.song.tracks[0])[-1], "Long Latency").value = 6000.0 / constants.MAX_LONG_UNREPORTED
        self._measure(surf, hidden)
        self.assertEqual(self._switch_delay(), 6000)
        self._playhead(surf, 150.0)
        self.assertEqual(self._switch_delay(), 0)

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
        if self._surf is not None and kw.get("enable_read", True):
            self._surf._settings.set_read_set(True)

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

    def test_read_als_off_steps_through_the_song_instead(self):
        surf = self._setup(("Keys", self._live_filter(self._line)))
        self._saved((self.FILTER % "", self._env(11, *self.LINE)), enable_read=False)
        self.assertFalse(surf._settings.read_set)
        with mock.patch.object(setfile.gzip, "open", side_effect=AssertionError("the set was opened")):
            at = self._run(surf)
        self.assertGreater(at["Keys"], 80)  # found all the same, by moving the playhead
        self.assertGreater(len(self.song.moves), 20)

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

    def test_automated_filter_and_switched_effect_inside_an_instrument_rack(self):
        def on(t):
            return 1.0 if t > 100 else 0.0
        filt = self._filter(lambda t: 0.95 if t > 60 else 0.05)
        filt.parameters[-1].automation_state = 0
        sw = self._switched(on)
        inst = MockDevice("Synth", dev_type=1, class_name="InstrumentGroupDevice", chains=[
            MockChain("Layer", [MockDevice("Wavetable", dev_type=1), sw, filt])])
        inst.parameters.append(AutoParam("Macro 1", lambda: self.song, lambda t: 0.5))
        surf = self._setup(("Keys", inst))
        self._song_data()
        chain_devs = inst.chains[0].devices
        c_end = chain_devs[-1]
        pinged, state = [], {}

        def listen():
            now = self.song.current_song_time
            for label, end in (("Track", listeners(self.song.tracks[0])[-1]), ("Layer", c_end)):
                active = pval(end, "Ping / Ping All") > 0.5
                if active and not state.get(label):
                    pinged.append((label, now))
                    h = (410 if on(now) else 0) if label == "Layer" else 0
                    param(end, "Measured Latency").value = float(h) / constants.MAX_MANUAL_LAT
                    param(end, "Match Count").value += 1.0 / constants.MAX_MATCH_COUNT
                state[label] = active
        self._run(surf, listen)
        layer_times = [t for lbl, t in pinged if lbl == "Layer"]
        self.assertEqual(len(layer_times), 4)
        self.assertTrue(all(t > 60 for t in layer_times))  # filter is open (>60) in both on (>100) and off (60..100)
        self.assertEqual(int(round(pval(c_end, "Switch Delay") * constants.MAX_LONG_UNREPORTED)), 410)
        self.song._time = 150.0
        for cb in list(sw.parameters[0].listeners):
            cb()
        surf.pump()
        self.assertEqual(int(round(pval(c_end, "Switch Delay") * constants.MAX_LONG_UNREPORTED)), 0)


class SwitchReleaseTests(SurfaceCase):
    def test_a_new_ping_stops_following_the_switches(self):
        surf = self.surface()
        removed, held = [], []

        class Switch:
            def remove_value_listener(self, callback):
                removed.append(callback)

        table = surf._switches
        table._listening = [(Switch(), table._on_switch)]
        table._watched = [("end", {}, [], ["sync"])]
        table._hold = lambda listener, samples, ahead=0: held.append((listener, samples))
        table.forget([])
        self.assertEqual(len(removed), 1)
        self.assertEqual(held, [("sync", 0), ("end", 0)])
        self.assertEqual(table._watched, [])


if __name__ == "__main__":
    unittest.main()
