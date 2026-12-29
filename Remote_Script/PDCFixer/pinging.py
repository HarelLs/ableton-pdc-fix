"""PING ALL: measures one track after the other, then runs the sidechain probe."""
from __future__ import absolute_import, division, unicode_literals

import math

from .constants import MAX_PING_UNREPORTED, TICK_S
from .layout import _classify_listeners, _ping_eligible
from .lom import _obj_key, _safe_str, _same, _sum_devices_latency
from .params import _param_map, _phase_fix_on, _set_param_norm
from .spots import SPOT_SETTLE_TICKS


class Pinging(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _hold_playback(self):
        song = self.song()
        try:
            if song is not None and bool(getattr(song, "is_playing", False)):
                self._resume_playback = True
                song.stop_playing()
        except Exception:
            pass

    def _resume_playback_if_held(self):
        if not self._resume_playback or self._is_inserting or self._is_pinging:
            return
        self._resume_playback = False
        try:
            song = self.song()
            if song is not None:
                song.start_playing()
        except Exception:
            pass

    def _cmd_ping_all(self, with_returns=True, with_master=True, skip_groups=False, mode=0, bypass=0,
                      drain_min_ticks=0, prefix_status=None, quiet_if_empty=False, only_track=None):
        if self._is_inserting:
            return {"ok": False, "error": "busy inserting"}
        if self._is_pinging:  # a second ping loop would race the first and corrupt both measurements
            return {"ok": True, "busy": True, "status": self._status}
        self._settled_unrep.clear()
        if bypass:
            self._status = "Turn BYPASS OFF before running Ping."
            return {"ok": False, "error": self._status, "status": self._status}

        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        if only_track is not None:
            entries = [e for e in entries if _same(e["track"], only_track)]
        self._ping_probe_after = only_track is None
        ping_steps = []
        spot_targets = []
        skipped = 0
        for entry in entries:
            tr = entry["track"]
            if (not entry["isMaster"]) and bool(getattr(tr, "mute", False)):
                continue
            devs = list(getattr(tr, "devices", []))
            cls = _classify_listeners(devs, self._intended)
            if cls["start"] is not None and not _ping_eligible(entry, devs, cls):
                skipped += 1
                continue
            if cls["start"] is not None and cls["end"] is not None:
                seg_lom = _sum_devices_latency(devs)
                sr = self._sample_rate if self._sample_rate > 8000.0 else 48000.0
                ping_sec = float(seg_lom + MAX_PING_UNREPORTED + 512) / sr + 0.5  # incl. the 50 ms wake-up before it
                wait_ticks = max(6, min(45, int(math.ceil(ping_sec / TICK_S))))
                # Phase Fix needs two pings that agree (a phaser or chorus never gives the same phase twice)
                fix = _phase_fix_on(cls["end"])
                ping_steps += [(cls["end"], wait_ticks, None, None)] * (2 if fix else 1)
                if not fix:  # Phase Fix fits one setting: the one at the playhead, which the user chose
                    first, last = [next(i for i, d in enumerate(devs) if _same(d, x)) for x in (cls["start"], cls["end"])]
                    spot_targets.append((_safe_str(getattr(tr, "name", "")), cls["end"], self._spot_where(entry), devs,
                                         first + 1, last))

        if not ping_steps and only_track is not None:
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = "Unmute '%s' and run PING ALL to align it." % _safe_str(
                getattr(only_track, "name", "Track"))
            return res
        if not ping_steps:
            # Nothing can be pinged (returns, reverb / delay chains), but their hidden sidechains can be probed
            self._ping_devices = []
            self._ping_mode = mode
            self._ping_bypass = bypass
            self._is_pinging = True
            self._hold_playback()
            if self._probe_begin():
                return {"ok": True, "busy": True, "status": self._status}
            self._is_pinging = False
            self._resume_playback_if_held()
            if quiet_if_empty:
                return {"ok": False, "busy": False}
            self._status = "No Start+End pairs yet. Enable ADD PRE-FX LISTENERS + AUTO ADD."
            return {"ok": False, "error": self._status, "status": self._status}

        self._switches.forget([d for d, _w, _b, _c in ping_steps])
        self._ping_devices = ping_steps
        self._ping_mode = mode
        self._ping_bypass = bypass
        self._ping_stage = 0
        self._is_pinging = True
        self._hold_playback()
        base_msg = "Pinging %d channel(s)..." % len(ping_steps)
        self._status = ("%s %s" % (prefix_status, base_msg)) if prefix_status else base_msg
        if skipped:
            self._status += " (%d with delay/reverb or returns keep Live's timing)" % skipped
        # Wait ~1.2s when playback was just stopped so latent plug-ins (linear-phase EQ, limiters)
        # completely drain their internal buffers before the first ping impulse fires.
        drain_ticks = max(int(drain_min_ticks), 12 if self._resume_playback else 3)
        if self._spot_begin(spot_targets):
            self._status += " Finding where automation leaves the effects open first."
            search = self._spot_search
            self.schedule_message(drain_ticks, lambda: self._spot_read(search))
        else:
            self.schedule_message(drain_ticks, self._run_next_ping_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_ping_step(self):
        if not self._is_pinging:
            return
        if not self._ping_devices:
            again = self._switches.finish()
            if again:
                self._ping_devices = again
                self.schedule_message(1, self._run_next_ping_step)
                return
            if self._spot_restore():
                self.schedule_message(SPOT_SETTLE_TICKS, self._run_next_ping_step)
                return
            if self._ping_probe_after and self._probe is None and self._probe_begin():
                return  # the sidechain probe runs next and finishes the ping
            self._finish_ping()
            return

        dev, wait_ticks, beat, combo = self._ping_devices[0]
        p_ping = _param_map(dev).get("ping")
        if self._ping_stage == 0 and beat is None and self._spot_restore():  # a repeat, where the playhead was
            self.schedule_message(SPOT_SETTLE_TICKS, self._run_next_ping_step)
            return
        if self._ping_stage == 0 and beat is not None and beat != self._spot_beat:
            if not bool(getattr(self.song(), "is_playing", False)):
                try:
                    self._spot_move(beat)
                except Exception as exc:
                    self._log("couldn't move the playhead: %s" % _safe_str(exc))
            self._spot_beat = beat
            self.schedule_message(SPOT_SETTLE_TICKS, self._run_next_ping_step)
            return
        if self._ping_stage == 0 and beat is not None and self._spot_differs(beat):
            return
        if self._ping_stage == 2:  # the End has published its result by now
            self._switches.record(self._ping_devices.pop(0))
            self._ping_stage = 0
            self.schedule_message(1, self._run_next_ping_step)
            return
        if self._ping_stage == 0:
            if combo is not None:
                self._switches.before(dev)
            _set_param_norm(p_ping, 1.0, force=True)
            self._ping_stage = 1
            self.schedule_message(wait_ticks, self._run_next_ping_step)
        else:
            _set_param_norm(p_ping, 0.0, force=True)
            if combo is not None:
                self._ping_stage = 2
            else:
                self._ping_devices.pop(0)
                self._ping_stage = 0
            self.schedule_message(2, self._run_next_ping_step)

    def _finish_ping(self, notes=None):
        self._is_pinging = False
        self._spot_end()
        mode = getattr(self, "_ping_mode", 0)
        bypass = getattr(self, "_ping_bypass", 0)
        if self._probed:
            # A probed plug-in needs a Sync Point in front of it: add it right away
            model = self._build_model(mode, relayout=False)
            if any(_obj_key(d) in self._probed for n in model.nodes for d in n.plan["missing"]):
                res = self._cmd_auto_insert(with_start=False, mode=mode, bypass=bypass, auto_ping=False)
                if res.get("busy"):
                    self._write_response(seq=max(0, self._last_seq), payload=res)
                    return
        res = self._cmd_scan(mode=mode, bypass=bypass)
        if notes:
            self._status = "Sidechain probe: %s." % "; ".join(notes)
            res["status"] = self._status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()
