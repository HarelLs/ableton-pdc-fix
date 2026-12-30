"""PING ALL: measures one track after the other, then runs the sidechain probe."""
from __future__ import absolute_import, division, unicode_literals

import math

from .constants import MAX_LONG_UNREPORTED, TICK_S
from .layout import _chain_muted, _chain_path, _ping_eligible, _plan_track
from .lom import (
    _is_pdc_listener, _listeners_inside, _live_latency, _obj_key, _safe_str, _same, _sum_devices_latency,
)
from .sidechain import _hidden_in
from .params import _get_param_norm, _match_count, _param_map, _set_param_norm
from .spots import SPOT_SETTLE_TICKS
from .switches import _forget_long, _hidden

RESULT_TICKS = 4       # how much longer than the ping itself to wait for its result
UNWRAP_TICKS = 8       # Live rebuilds its delay compensation
MAX_AHEAD_TICKS = 45
RESUME_TICKS = 20      # the listeners stay silent until the effects have rung out; playing opens them at once


class Pinging(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _later(self, ticks, step):
        """A measuring step for later. It is dropped when STOP came in between, and one that fails (a track or
        device was deleted meanwhile) ends the ping instead of leaving the script busy for good."""
        run = self._ping_run

        def call():
            if run != self._ping_run:
                return
            try:
                step()
            except Exception as exc:
                self._log("measuring failed: %s" % _safe_str(exc))
                self._abort_ping()

        self.schedule_message(ticks, call)

    def _reset_ping_trigger(self):
        """A ping parameter left at 1 wouldn't start the next ping."""
        if self._ping_devices:
            try:
                _set_param_norm(_param_map(self._ping_devices[0][0]).get("ping"), 0.0, force=True)
            except Exception:
                pass

    def _abort_ping(self):
        self._ping_run += 1
        self._probe_stop_params()
        self._probe = None
        self._reset_ping_trigger()
        self._ping_devices = []
        try:
            self._finish_ping()
        except Exception as exc:
            self._log("couldn't finish the ping: %s" % _safe_str(exc))
        self._status = "Measuring stopped: the set changed. Run PING ALL again."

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
        self.schedule_message(RESUME_TICKS, self._resume_playback_now)

    def _resume_playback_now(self):
        if not self._resume_playback or self._is_inserting or self._is_pinging:
            return  # stopped, or the next measurement resumes it
        self._resume_playback = False
        try:
            song = self.song()
            if song is not None and not bool(getattr(song, "is_playing", False)):
                song.start_playing()
        except Exception:
            pass

    def _unwrap_sync_points(self, entries=None):
        """Live hands a listener its parameters later by all the latency in front of it. Behind a Sync Point that
        waits a bar or more, a ping would start seconds late (with the playhead somewhere else by then) and the
        rounds of the sidechain probe wouldn't line up. So nothing waits for a bar while measuring; the scan that
        ends the ping sets it again. Returns the ticks Live needs for that."""
        waiting = []
        for e in self._all_entries() if entries is None else entries:
            devs = list(getattr(e["track"], "devices", []) or [])
            inside = [_param_map(d) for _ch, d in _listeners_inside(devs)]
            waiting += [pm.get("mode") for pm in [_param_map(d) for d in devs if _is_pdc_listener(d)] + inside]
            # A delay in one chain of a rack would pull the chains apart for the ping
            waiting += [pm.get("alignDelay") for pm in inside]
        waiting = [p for p in waiting if _get_param_norm(p) > 0.0]
        for p in waiting:
            _set_param_norm(p, 0.0)
        return UNWRAP_TICKS if waiting else 0

    def _measure_ahead(self):
        """Ticks by which the latency that's left can delay a parameter (at worst: on the Main, behind a group)."""
        most = {}
        for e in self._all_entries():
            kind = (e["isMaster"], e["isReturn"], e["isGroup"])
            most[kind] = max(most.get(kind, 0), _live_latency(list(getattr(e["track"], "devices", []) or [])))
        sr = self._sample_rate if self._sample_rate > 8000.0 else 48000.0
        return min(MAX_AHEAD_TICKS, int(math.ceil(sum(most.values()) / sr / TICK_S)))

    def _settle_ticks(self):
        """After the playhead moved: until the effects follow their automation there."""
        if self._ping_ahead is None:
            self._ping_ahead = self._measure_ahead()
        return SPOT_SETTLE_TICKS + self._ping_ahead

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
        sr = self._sample_rate if self._sample_rate > 8000.0 else 48000.0
        for entry in entries:
            tr = entry["track"]
            if (not entry["isMaster"]) and bool(getattr(tr, "mute", False)):
                continue
            devs = list(getattr(tr, "devices", []))
            plan = _plan_track(devs, {}, self._intended)
            cls = plan["cls"]
            t_name = _safe_str(getattr(tr, "name", ""))
            segments = []
            if cls["start"] is not None:
                if _ping_eligible(entry, devs, cls):
                    segments.append((t_name, devs, cls, (), ()))
                else:
                    skipped += 1
            for c in plan["chains"]:
                c_cls = c["cls"]
                if c_cls["start"] is None or _chain_muted(devs, c["steps"]):
                    continue
                if (not c["pingable"]) or _get_param_norm(_param_map(c_cls["start"]).get("role")) > 0.75:
                    skipped += 1
                    continue
                path, racks = _chain_path(devs, c["steps"])
                label = "%s (%s)" % (t_name, _safe_str(getattr(c["chain"], "name", "Chain")))
                segments.append((label, c["devs"], c_cls, path, racks))
            for label, seg_devs, seg_cls, path, racks in segments:
                if seg_cls["end"] is None:
                    continue
                seg_lom = _sum_devices_latency(seg_devs)
                # Only a ping that finds nothing takes this long. Incl. the 50 ms wake-up before it
                ping_sec = float(seg_lom + MAX_LONG_UNREPORTED + 4 * 4096) / sr + 0.5
                wait_ticks = max(6, min(45, int(math.ceil(ping_sec / TICK_S))))
                ping_steps.append((seg_cls["end"], wait_ticks, None, None))
                first, last = [next(i for i, d in enumerate(seg_devs) if _same(d, x))
                               for x in (seg_cls["start"], seg_cls["end"])]
                spot_targets.append((label, seg_cls["end"], self._spot_where(entry), seg_devs, first + 1, last,
                                     path, racks))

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
        self._ping_ahead = None
        self._is_pinging = True
        self._hold_playback()
        base_msg = "Pinging %d channel(s)..." % len(ping_steps)
        self._status = ("%s %s" % (prefix_status, base_msg)) if prefix_status else base_msg
        if skipped:
            self._status += " (%d with delay/reverb or returns keep Live's timing)" % skipped
        # Wait ~1.2s when playback was just stopped so latent plug-ins (linear-phase EQ, limiters)
        # completely drain their internal buffers before the first ping impulse fires.
        drain_ticks = max(int(drain_min_ticks), 12 if self._resume_playback else 3,
                          self._unwrap_sync_points())
        if self._spot_begin(spot_targets):
            self._status += " Finding where automation leaves the effects open first."
            search = self._spot_search
            self._later(drain_ticks, lambda: self._spot_read(search))
        else:
            self._later(drain_ticks, self._run_next_ping_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_ping_step(self):
        if not self._is_pinging:
            return
        if not self._ping_devices:
            again = self._switches.finish()
            if again:
                self._ping_devices = again
                self._later(1, self._run_next_ping_step)
                return
            if self._spot_restore():
                self._later(SPOT_SETTLE_TICKS, self._run_next_ping_step)
                return
            if self._ping_probe_after and self._probe is None and self._probe_begin():
                return  # the sidechain probe runs next and finishes the ping
            self._finish_ping()
            return

        settle = self._settle_ticks()
        dev, wait_ticks, beat, combo = self._ping_devices[0]
        p_ping = _param_map(dev).get("ping")
        if self._ping_stage == 0 and beat is None and self._spot_restore():  # a repeat, where the playhead was
            self._later(settle, self._run_next_ping_step)
            return
        if self._ping_stage == 0 and beat is not None and beat != self._spot_beat:
            if not bool(getattr(self.song(), "is_playing", False)):
                try:
                    self._spot_move(beat)
                except Exception as exc:
                    self._log("couldn't move the playhead: %s" % _safe_str(exc))
            self._spot_beat = beat
            self._later(settle, self._run_next_ping_step)
            return
        if self._ping_stage == 0 and beat is not None and self._spot_differs(beat):
            return
        if self._ping_stage == 0:
            self._ping_count = _match_count(dev)
            _set_param_norm(p_ping, 1.0, force=True)
            self._ping_stage = 2
            self._later(2, self._run_next_ping_step)
            return
        # The result is there as soon as the End has counted it; one that found nothing never is
        arrived = _match_count(dev) != self._ping_count
        limit = wait_ticks + (RESULT_TICKS + self._ping_ahead if self._ping_count >= 0 else 0)
        if not arrived and self._ping_stage < limit:
            self._ping_stage += 1
            self._later(1, self._run_next_ping_step)
            return
        _set_param_norm(p_ping, 0.0, force=True)
        if combo is None and arrived and _hidden(dev) is not None:
            _forget_long(dev, _hidden(dev)[0])
        if combo is None or self._switches.record(self._ping_devices[0], arrived):  # else it is pinged once more
            self._ping_devices.pop(0)
        self._ping_stage = 0
        self._later(2, self._run_next_ping_step)

    def _finish_ping(self, notes=None):
        self._is_pinging = False
        self._spot_end()
        mode = getattr(self, "_ping_mode", 0)
        bypass = getattr(self, "_ping_bypass", 0)
        if self._probed:
            # A probed plug-in needs a Sync Point in front of it: add it right away
            model = self._build_model(mode, relayout=False)
            if any(_obj_key(x) in self._probed for n in model.nodes
                   for d in n.plan["missing"] + [x for c in n.plan["chains"] for x in c["missing"]]
                   for x in [d] + _hidden_in(d, {})):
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
