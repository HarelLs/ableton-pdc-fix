from __future__ import absolute_import, division, unicode_literals

import json
import math
import os
import random
import time

from .constants import (
    AUTO_SOLVE_INTERVAL_S, CONTROL_NAME, LISTENER_NAME, MAX_CHANNELS, MAX_DELAY_SAMPLES, MAX_LISTENER_ID,
    MAX_MANUAL_LAT, MAX_PHASE_DELAY, MAX_PING_UNREPORTED, MAX_PROBE_MASK, MAX_PROBE_ROUNDS, POS_END,
    POS_START, POS_SYNC, PROBE_ROUND_S, ROLE_BYPASS, ROLE_END, ROLE_START, TICK_S, VERSION,
    VERSION_CODE, _POS_NORM, _STANDARD_RATES, _version_str,
)
from .ipc import _atomic_write_json, get_ipc_dir
from .layout import _classify_listeners, _layout_track, _ping_eligible, _plan_track
from .lom import (
    _dev_name, _device_latency, _is_midi_track_without_instrument, _is_pdc_listener,
    _is_pdc_master, _obj_key, _rack_chains, _safe_str, _same, _sum_devices_latency,
)
from .model import LatencyModel, _Node
from .null_monitor import (
    _effective_mix_matrix, _group_has_nontransparent_devices, _null_delays, _send_null_routes,
)
from .params import (
    _CARRIED_PARAMS, _get_param_norm, _listener_position, _listener_version, _needs_upgrade, _param_map,
    _param_samples, _phase_fix_on, _set_param_norm, _set_samples,
)
from .sidechain import (
    _automated_device, _collect_ext_keys, _cycle_bars, _device_class, _is_synced_ducker, _output_bus, _probe_codes, _probe_decode, _probe_hidden_devices,
    _probe_pick_device, _reaches_ext_out, _routing_source, _tc_info,
)
from .setfile import SetReader
from .spots import (
    FILE_MAX_TICKS, FILE_READ_S, FILE_SPOT_COUNT, SPOT_LOOK_TICKS, SPOT_SETTLE_TICKS, FileSpots, TrackSpots, choose,
    ping_jobs, positions,
)
from .switches import SwitchTable


try:
    from _Framework.ControlSurface import ControlSurface
except ImportError:
    class ControlSurface(object):
        def __init__(self, c_instance=None):
            self._c_instance = c_instance

        def song(self):
            return None

        def application(self):
            return None

        def schedule_message(self, ticks, callback):
            pass

        def log_message(self, msg):
            pass

        def show_message(self, msg):
            pass

        def update_display(self):
            pass

        def disconnect(self):
            pass


class PDCFixerControlSurface(ControlSurface):  # pyright: ignore[reportGeneralTypeIssues]
    def __init__(self, c_instance):
        super(PDCFixerControlSurface, self).__init__(c_instance)
        self._ipc_dir = get_ipc_dir()
        self._req_path = os.path.join(self._ipc_dir, "req.json")
        self._resp_path = os.path.join(self._ipc_dir, "resp.json")
        self._gains_path = os.path.join(self._ipc_dir, "gains.json")
        self._last_seq = -1
        self._last_hb_ts = 0.0
        self._sample_rate = 0.0
        # Live mixer listeners (volume, pan, split-pan, mute, solo, crossfader) push gains.json immediately
        # without waiting for the 2 s solve loop.
        self._mixer_listeners = []
        self._mixer_sig = None
        self._mixer_dirty = False
        self._last_gains_ts = 0.0
        self._last_gains_ms = 0
        # (mode, bypass) last requested by PDCFixer Control. While set, the script keeps re-solving
        # the alignment by itself so pads follow edits even when the Control window is closed.
        self._auto_state = None
        self._last_solve_ts = 0.0
        # listener key -> POS_* decided by this script (see _classify_listeners)
        self._intended = {}
        # Chain End key -> Listener ID, re-asserted if Live resets a fresh plug-in (see _ensure_listener_ids)
        self._listener_ids = {}
        # Sidechain probe results: device key -> (key track, key End Listener ID); _probe_done holds every
        # device this session's probe tested (its result, even "no key", wins over a Probe Key saved earlier)
        self._probed = {}
        self._probe_done = set()
        self._probe_warnings = []
        self._probe = None
        # (track_key) -> (manual_lat, settled_unreported): suppresses +/-1 smp parameter-readout jitter between solves
        self._settled_unrep = {}

        self._pdc_browser_item = None
        self._insert_steps = []
        self._is_inserting = False
        self._ping_devices = []
        self._is_pinging = False
        self._ping_stage = 0
        self._ping_probe_after = True  # False while only one track is measured for Phase Fix
        self._resume_playback = False
        # PING ALL looks for the spot in the song where automation lets a ping through (see spots.py).
        # _spot_home: (current_song_time, start_time) to put back while the playhead is away, else None
        self._spot_search = None
        self._spot_checks = {}  # beat found in the saved set -> (search, [FileSpots]) to compare on arrival
        self._spot_home = None
        self._spot_beat = None
        self._spot_active = False  # this PING ALL searched: the Control's reports wait until all of it is done
        self._spot_guard_until = 0.0
        self._spot_deferred = None
        # Hidden latency of tracks whose effects are switched by automation (see switches.py)
        self._switches = SwitchTable(self)
        self._last_model = None
        self._last_resp = {"ok": True, "seq": 0, "status": "Connected to Ableton Live. Ready.",
                           "maxLat": 0, "onCount": 0, "pingCount": 0, "missCount": 0, "busy": False, "rows": []}
        self._status = "Connected to Ableton Live. Ready."

        self._write_response(seq=0, payload=self._last_resp)
        try:
            self.log_message("PDCFixer Remote Script active (portless IPC: %s)" % self._ipc_dir)
        except Exception:
            pass

    def _log(self, msg):
        try:
            self.log_message("PDCFixer: " + msg)
        except Exception:
            pass

    def disconnect(self):
        self._is_inserting = False
        self._is_pinging = False
        self._spot_restore()
        self._switches.detach()
        self._detach_mixer_listeners()
        for p in (self._req_path, self._resp_path, self._gains_path):
            try:
                if os.path.exists(p):
                    os.remove(p)
            except Exception:
                pass
        super(PDCFixerControlSurface, self).disconnect()

    def _detach_mixer_listeners(self):
        for obj, rem_name, cb in self._mixer_listeners:
            try:
                rem = getattr(obj, rem_name, None)
                if rem is not None:
                    rem(cb)
            except Exception:
                pass
        self._mixer_listeners = []
        self._mixer_sig = None

    def _attach_listener(self, obj, prop_name, cb):
        if obj is None:
            return
        add_name = "add_%s_listener" % prop_name
        rem_name = "remove_%s_listener" % prop_name
        add_fn = getattr(obj, add_name, None)
        if add_fn is None:
            return
        try:
            add_fn(cb)
            self._mixer_listeners.append((obj, rem_name, cb))
        except Exception:
            pass

    def _sync_mixer_listeners(self, model):
        song = self.song()
        master = getattr(song, "master_track", None) if song is not None else None
        sig = tuple(n.key for n in model.nodes) + (_obj_key(master),)
        if sig == self._mixer_sig:
            return
        self._detach_mixer_listeners()
        self._mixer_sig = sig
        cb = self._on_mixer_changed
        seen = set()
        for node in model.nodes:
            cur = node.track
            while cur is not None:
                k = _obj_key(cur)
                if not k or k in seen:
                    break
                seen.add(k)
                self._attach_listener(cur, "mute", cb)
                self._attach_listener(cur, "solo", cb)
                self._attach_listener(cur, "muted_via_solo", cb)
                md = getattr(cur, "mixer_device", None)
                if md is not None:
                    self._attach_listener(getattr(md, "volume", None), "value", cb)
                    self._attach_listener(getattr(md, "panning", None), "value", cb)
                    self._attach_listener(getattr(md, "left_split_stereo", None), "value", cb)
                    self._attach_listener(getattr(md, "right_split_stereo", None), "value", cb)
                    self._attach_listener(md, "panning_mode", cb)
                    self._attach_listener(md, "crossfade_assign", cb)
                    for sp in list(getattr(md, "sends", []) or []):
                        self._attach_listener(sp, "value", cb)
                cur = getattr(cur, "group_track", None)
        if master is not None:
            mmd = getattr(master, "mixer_device", None)
            if mmd is not None:
                self._attach_listener(getattr(mmd, "crossfader", None), "value", cb)

    def _on_mixer_changed(self):
        self._mixer_dirty = True
        now = time.time()
        if now - self._last_gains_ts >= 0.025:
            self._flush_mixer_gains()

    def _flush_mixer_gains(self):
        model = self._last_model
        if model is None:
            self._mixer_dirty = False
            return
        song = self.song()
        master = getattr(song, "master_track", None) if song is not None else None
        entries = []
        by_ch = {}
        for node in model.nodes:
            if node.channel < 1 or node.entry["isMaster"]:
                continue
            g_ll, g_lr, g_rl, g_rr = _effective_mix_matrix(node, master)  # zeros for a deleted track
            q = (int(round(g_ll * 10000.0)), int(round(g_rr * 10000.0)),
                 int(round(g_lr * 10000.0)), int(round(g_rl * 10000.0)))
            entries.append([int(node.channel), q[0], q[1], q[2], q[3]])
            by_ch[int(node.channel)] = q
        # Keep _last_resp rows up to date too
        rows = self._last_resp.get("rows")
        if isinstance(rows, list):
            for r in rows:
                q = by_ch.get(r.get("ch"))
                if q is not None:
                    r["gainLQ"], r["gainRQ"], r["gainLRQ"], r["gainRLQ"] = q
                    r["gainQ"] = int(round(0.5 * (q[0] + q[1])))
        now = time.time()
        ts_ms = max(self._last_gains_ms + 1, int(now * 1000))
        self._last_gains_ms = ts_ms
        self._last_gains_ts = now
        self._mixer_dirty = False
        try:
            _atomic_write_json(self._gains_path, {"ts": ts_ms, "g": entries})
        except Exception:
            pass

    def _write_response(self, seq, payload):
        out = dict(payload)
        out.setdefault("version", VERSION)
        out["seq"] = int(seq)
        out["ts"] = int(time.time() * 1000)
        self._last_resp = out
        self._last_hb_ts = time.time()
        try:
            _atomic_write_json(self._resp_path, out)
        except Exception:
            pass

    def update_display(self):
        super(PDCFixerControlSurface, self).update_display()
        self._poll_ipc()

    def _poll_ipc(self):
        if os.path.exists(self._req_path):
            req = None
            try:
                with open(self._req_path, "r", encoding="utf-8") as f:
                    req = json.load(f)
            except Exception:
                req = None
            try:
                os.remove(self._req_path)  # also drops malformed requests instead of re-reading them forever
            except Exception:
                pass
            if isinstance(req, dict):
                try:
                    seq = int(req.get("seq", 0))
                except Exception:
                    seq = 0
                if seq != self._last_seq and not self._stale_request(req):
                    self._last_seq = seq
                    try:
                        sr = float(req.get("sr", 0) or 0)
                        if sr > 8000.0:
                            self._sample_rate = sr
                    except Exception:
                        pass
                    try:
                        if self._spot_defers(req):
                            resp = dict(self._last_resp, ok=True, busy=self._is_pinging, status=self._status)
                        else:
                            self._remember_auto_state(req)
                            resp = self._handle_request(req)
                    except Exception as exc:
                        resp = {"ok": False, "error": _safe_str(exc)}
                    self._write_response(seq=seq, payload=resp)
                    return

        now = time.time()
        if self._mixer_dirty:
            self._flush_mixer_gains()
        if self._spot_deferred is not None and not self._spot_guarded():
            mode, bypass = self._spot_deferred
            self._spot_deferred = None
            # The switches themselves win: the report that automation set them back may have been lost
            p_mode, p_bypass = self._control_switches()
            self._auto_state = (mode if p_mode is None else int(_get_param_norm(p_mode) >= 0.5),
                                bypass if p_bypass is None else int(_get_param_norm(p_bypass) >= 0.5))
            self._last_solve_ts = 0.0
        if (self._auto_state is not None and not (self._is_inserting or self._is_pinging)
                and now - self._last_solve_ts >= AUTO_SOLVE_INTERVAL_S):
            try:
                resp = self._cmd_scan(mode=self._auto_state[0], bypass=self._auto_state[1])
                self._write_response(seq=max(0, self._last_seq), payload=resp)
                return
            except Exception:
                self._last_solve_ts = now

        # Refresh heartbeat timestamp every 2s so Master VST3 always knows Remote Script is alive
        if now - self._last_hb_ts >= 2.0:
            self._write_response(seq=max(0, self._last_seq), payload=self._last_resp)

    @staticmethod
    def _stale_request(req):
        """PDCFixer Control stamps what it sends without a window and doesn't wait for: written while this script
        wasn't running (an earlier Live session), it must not change today's set."""
        try:
            return "ts" in req and abs(time.time() - float(req["ts"]) / 1000.0) > 120.0
        except Exception:
            return True

    def _remember_auto_state(self, req):
        cmd = _safe_str(req.get("cmd", ""))
        if cmd == "remove_all":
            self._auto_state = None
            return
        if "mode" in req or "bypass" in req:
            try:
                self._auto_state = (int(req.get("mode", 0)), int(req.get("bypass", 0)))
            except Exception:
                pass

    def _get_target_tracks(self, with_returns=True, with_master=True, skip_groups=False):
        song = self.song()
        entries = []
        if song is None:
            return entries
        for idx, tr in enumerate(list(song.tracks)):
            is_grp = bool(getattr(tr, "is_foldable", False))
            if skip_groups and is_grp:
                continue
            entries.append({"track": tr, "index": idx, "isGroup": is_grp, "isReturn": False, "isMaster": False})
        if with_returns:
            for tr in list(song.return_tracks):
                entries.append({"track": tr, "index": -1, "isGroup": False, "isReturn": True, "isMaster": False})
        if with_master:
            mtr = getattr(song, "master_track", None)
            if mtr is not None:
                entries.append({"track": mtr, "index": -1, "isGroup": False, "isReturn": False, "isMaster": True})
        return entries

    def _track_id(self, tr):
        return _obj_key(tr)

    def _find_track_by_id(self, tid):
        for e in self._get_target_tracks(True, True, False):
            if self._track_id(e["track"]) == tid:
                return e["track"]
        return None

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

    # ---- best spot for a ping (automated effects) ------------------------------------
    def _spot_guarded(self):
        return self._spot_active or time.time() < self._spot_guard_until

    def _spot_end(self):
        """The ping is over or stopped. The Control needs a moment to report where its automation is now."""
        self._spot_restore()
        if self._spot_active:
            self._spot_active = False
            self._spot_checks = {}
            self._spot_guard_until = time.time() + 1.0

    def _control_switches(self):
        """PDCFixer Control's (Delay Mode, Bypass) parameters on the Main; None where not found."""
        song = self.song()
        for d in list(getattr(getattr(song, "master_track", None), "devices", []) or []):
            if _is_pdc_master(d):
                by_name = dict((_safe_str(getattr(p, "name", "")).strip().lower(), p)
                               for p in list(getattr(d, "parameters", []) or []))
                return by_name.get("delay mode"), by_name.get("bypass")
        return None, None

    def _spot_defers(self, req):
        """When the playhead is moved, the Control follows its own automation at places the user isn't at, and
        reports it, even a little later: that must not bypass tracks that are being pinged. What it says once the playhead is back counts (see _poll_ipc)."""
        if not self._spot_guarded() or _safe_str(req.get("cmd", "")) not in ("scan", "set_bypass"):
            return False
        try:
            self._spot_deferred = (int(req.get("mode", 0)), int(req.get("bypass", 0)))
        except Exception:
            pass
        return True

    def _spot_move(self, beat):
        song = self.song()
        if self._spot_home is None:
            self._spot_home = (float(song.current_song_time), getattr(song, "start_time", None))
        song.current_song_time = beat

    def _spot_restore(self):
        """Puts the playhead (and the start marker, if it came along) back. True if it was away."""
        home, self._spot_home = self._spot_home, None
        self._spot_search = None
        self._spot_beat = None
        if home is None:
            return False
        try:
            song = self.song()
            if bool(getattr(song, "is_playing", False)):  # the user pressed play meanwhile: don't jump
                return True
            song.current_song_time = home[0]
            if home[1] is not None and abs(float(song.start_time) - float(home[1])) > 1e-6:
                song.start_time = home[1]
        except Exception as exc:
            self._log("couldn't put the playhead back: %s" % _safe_str(exc))
        return True

    def _spot_begin(self, targets):
        """targets: [(track name, Chain End, (kind, index, count) of the track, its devices, first and last index
        between Start and End)]. True if there's something to search for."""
        song = self.song()
        found = []
        for name, end, where, devs, first, last in targets:
            ts = TrackSpots(devs, first, last)
            if ts.searchable:
                found.append((name, end, ts, where))
        try:
            beats = positions(float(getattr(song, "last_event_time", 0.0) or 0.0)) if found else []
            float(song.current_song_time)
        except Exception:
            beats = []
        if not beats:
            return False
        self._spot_active = True
        self._spot_checks = {}
        self._spot_search = {"tracks": found, "beats": [None] + beats, "at": 0, "usable": [],
                             "bypass": self._control_switches()[1], "last": float(song.last_event_time),
                             "reader": None, "files": [], "ticks": 0}
        return True

    def _spot_where(self, entry):
        """(kind, index, count) of a track, as SetReader.track wants it."""
        song = self.song()
        if entry["isMaster"]:
            return "master", 0, 1
        kind, tracks = ("return", song.return_tracks) if entry["isReturn"] else ("track", song.tracks)
        tracks = list(tracks)
        return kind, next(i for i, t in enumerate(tracks) if _same(t, entry["track"])), len(tracks)

    def _spot_read(self, s):
        """Looks the spots up in the saved set, a slice per call. Anything that isn't as expected: step through the
        song instead."""
        if s is not self._spot_search or not self._is_pinging:
            if s["reader"] is not None:
                s["reader"].close()
            return
        try:
            song = self.song()
            if s["reader"] is None:
                path = _safe_str(getattr(song, "file_path", "") or "")
                if not path:
                    raise RuntimeError("the set was never saved")
                s["reader"] = SetReader(path)
            s["ticks"] += 1
            if s["ticks"] > FILE_MAX_TICKS:
                raise RuntimeError("the set is too big")
            if not s["reader"].step(FILE_READ_S):
                self.schedule_message(1, lambda: self._spot_read(s))
                return
            home = float(song.current_song_time)
            beats = [home] + positions(s["last"], FILE_SPOT_COUNT)
            if len(s["files"]) < len(s["tracks"]):  # one track per call
                name, _end, ts, where = s["tracks"][len(s["files"])]
                f = FileSpots(ts, s["reader"].track(*where))
                if not f.agrees(home):
                    raise RuntimeError("'%s' has changed since the last save" % name)
                s["files"].append((f, f.rows(beats)))
                self.schedule_message(1, lambda: self._spot_read(s))
                return
            usable = [True] * len(beats)
            if s["bypass"] is not None:
                byp = s["reader"].track("master", 0, 1).plugin_switch(CONTROL_NAME, "Bypass")
                if byp is None:
                    raise RuntimeError("PDCFixer Control isn't in the saved set")
                usable = [i == 0 or byp(b) < 0.5 for i, b in enumerate(beats)]
            jobs = self._spot_jobs(s, [rows for _f, rows in s["files"]], usable)
            for t, _moving, _combo, i in jobs:
                name, _end, ts, _where = s["tracks"][t]
                if not i and ts.most_closed() < 0.5:  # hard to measure: make sure that nothing better was added since
                    raise RuntimeError("no open spot for '%s' in the saved set" % name)
            for t, _moving, _combo, i in jobs:
                if i:
                    self._spot_checks.setdefault(beats[i], (s, []))[1].append(s["files"][t][0])
            self._spot_share(s, jobs, beats, "from the saved set")
            self._spot_search = None
            self._status = "Pinging %d channel(s)..." % len(self._ping_devices)
            self.schedule_message(1, self._run_next_ping_step)
        except Exception as exc:
            self._log("ping: automation not read from the saved set (%s), stepping through the song" % _safe_str(exc))
            if s["reader"] is not None:
                s["reader"].close()
            self._spot_checks = {}
            self._spot_look(s)

    def _spot_jobs(self, s, rows, usable):
        """[(number of the track in s, effects that are switched, their states or None, position number)]"""
        jobs = []
        for t, r in enumerate(rows):
            pm = _param_map(s["tracks"][t][1])
            moving, todo = ping_jobs(r, usable, "switchDelay" in pm and "matchCount" in pm)
            jobs += [(t, moving, combo, scores) for combo, scores in todo]
        return [(t, moving, combo, i) for (t, moving, combo, _sc), i in zip(jobs, choose([j[3] for j in jobs], usable))]

    def _spot_share(self, s, jobs, beats, how):
        """Turns the one ping planned for each of these tracks into its jobs, in the order of the song."""
        todo = {}
        for t, moving, combo, i in jobs:
            name, end, ts, _where = s["tracks"][t]
            beat = beats[i] if i else None
            if combo is not None:
                self._switches.expect(end, name, ts, moving)
            if beat is not None:
                self._log("ping: '%s' is automated, measured at beat %.1f (%s)" % (name, beat, how))
            todo.setdefault(_obj_key(end), []).append((beat, combo))
        steps = []
        for d, w, b, combo in self._ping_devices:
            steps += [(d, w, bb, cc) for bb, cc in todo.get(_obj_key(d), [(b, combo)])]
        self._ping_devices = sorted(steps, key=lambda x: -1.0 if x[2] is None else x[2])

    def _spot_differs(self, beat):
        """At a spot from the saved set: if Live's values aren't what the file says, the tracks still to be pinged
        are looked for by stepping through the song. True if that was started."""
        s, files = self._spot_checks.pop(beat, (None, []))
        if s is None or all(f.agrees(beat) for f in files):
            return False
        self._log("ping: beat %.1f isn't as in the saved set, stepping through the song" % beat)
        self._spot_restore()
        self._spot_checks = {}
        left = []
        for d, w, _b, combo in self._ping_devices:  # back to one ping for each track: it's shared out again
            if combo is None or not any(_same(d, x[0]) for x in left):
                left.append((d, w, None, None))
        self._ping_devices = left
        for _n, _e, ts, _where in s["tracks"]:
            ts.reset()
        s["at"], s["usable"] = 0, []
        self._spot_search = s
        self.schedule_message(SPOT_SETTLE_TICKS, lambda: self._spot_look(s))
        return True

    def _spot_look(self, s):
        """One position per call: read what's there, move on; after the last one, share out the pings.
        The first look is at the playhead's own position."""
        if s is None or s is not self._spot_search or not self._is_pinging:
            return
        try:
            if bool(getattr(self.song(), "is_playing", False)):  # the user pressed play: leave the playhead alone
                raise RuntimeError("playback started")
            for _name, _end, ts, _where in s["tracks"]:
                ts.look()
            # Under an automated BYPASS the listeners pass audio through: nothing can be measured there
            s["usable"].append(s["at"] == 0 or s["bypass"] is None or _get_param_norm(s["bypass"]) < 0.5)
            s["at"] += 1
            if s["at"] < len(s["beats"]):
                self._spot_move(s["beats"][s["at"]])
                self.schedule_message(SPOT_LOOK_TICKS, lambda: self._spot_look(s))
                return
            jobs = self._spot_jobs(s, [ts.rows() for _n, _e, ts, _where in s["tracks"]], s["usable"])
            self._spot_share(s, jobs, s["beats"], "found by stepping through the song")
        except Exception as exc:
            self._log("ping: no search for the best spot: %s" % _safe_str(exc))
        self._spot_search = None
        self._status = "Pinging %d channel(s)..." % len(self._ping_devices)
        # Back to where the playhead was: the tracks that need no other spot come first
        moved = self._spot_restore()
        self.schedule_message(SPOT_SETTLE_TICKS if moved else 1, self._run_next_ping_step)

    def _handle_request(self, req):
        cmd = _safe_str(req.get("cmd", ""))
        if cmd == "ping_bridge":
            return {"ok": True, "version": VERSION, "status": self._status,
                    "busy": bool(self._is_inserting or self._is_pinging)}
        if cmd == "stop":
            return self._cmd_stop()
        if cmd == "scan":
            return self._cmd_scan(
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
            )
        if cmd == "auto_insert":
            return self._cmd_auto_insert(
                with_start=bool(req.get("with_start", False)),
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
                auto_ping=bool(req.get("auto_ping", True)),
            )
        if cmd == "ping_all":
            return self._cmd_ping_all(
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
            )
        if cmd == "remove_all":
            return self._cmd_remove_all(mode=int(req.get("mode", 0)), bypass=int(req.get("bypass", 0)))
        if cmd == "set_bypass":
            return self._cmd_set_bypass(int(req.get("bypass", 0)), int(req.get("mode", 0)))
        if cmd == "select_track":
            return self._cmd_select_track(int(req.get("track_id", 0)))
        if cmd == "set_phase_fix":
            return self._cmd_set_phase_fix(int(req.get("track_id", 0)), bool(req.get("on", False)),
                                           mode=int(req.get("mode", 0)), bypass=int(req.get("bypass", 0)))
        if cmd == "describe":
            return self._cmd_describe()
        return {"ok": False, "error": "unknown cmd: " + cmd}

    def _cmd_describe(self):
        """Read-only diagnostics: every track's device chain with raw listener parameter values."""
        tracks = []
        for e in self._all_entries():
            tr = e["track"]
            devs = []
            for d in list(getattr(tr, "devices", []) or []):
                item = {"name": _dev_name(d), "lat": _device_latency(d), "key": _obj_key(d)}
                if _is_pdc_listener(d):
                    params = {}
                    for prm in list(getattr(d, "parameters", []) or []):
                        try:
                            params[_safe_str(prm.name)] = [float(prm.value), float(prm.min), float(prm.max),
                                                           bool(getattr(prm, "is_quantized", False)),
                                                           _safe_str(prm.str_for_value(prm.value))
                                                           if hasattr(prm, "str_for_value") else ""]
                        except Exception as exc:
                            params[_safe_str(getattr(prm, "name", "?"))] = ["err", _safe_str(exc)]
                    item["params"] = params
                    try:
                        item["lomLatency"] = int(getattr(d, "latency_in_samples", -1))
                    except Exception:
                        item["lomLatency"] = -1
                elif (_is_pdc_master(d) or _device_class(d).startswith(("autopan", "autofilter"))
                      or _is_synced_ducker(d)):
                    item["class"] = _device_class(d)
                    item["synced"] = [bool(_is_synced_ducker(d)), _cycle_bars(d)]
                    item["values"] = dict((_safe_str(getattr(prm, "name", "")), _safe_str(prm.str_for_value(prm.value)))
                                          for prm in list(getattr(d, "parameters", []) or [])
                                          if hasattr(prm, "str_for_value"))
                devs.append(item)
            tracks.append({"name": _safe_str(getattr(tr, "name", "")), "devices": devs})
        song = self.song()
        return {"ok": True, "tracks": tracks, "status": self._status,
                "beat": round(float(getattr(song, "current_song_time", 0.0) or 0.0), 2),
                "playing": bool(getattr(song, "is_playing", False))}

    def _cmd_stop(self):
        self._probe_stop_params()
        self._probe = None
        self._is_inserting = False
        self._is_pinging = False
        self._spot_end()
        self._insert_steps = []
        self._ping_devices = []
        self._resume_playback = False
        self._status = "Stopped."
        return {"ok": True, "status": self._status, "busy": False}

    def _cmd_select_track(self, tid):
        tr = self._find_track_by_id(tid)
        if tr is not None:
            try:
                self.song().view.selected_track = tr
                return {"ok": True}
            except Exception as exc:
                return {"ok": False, "error": _safe_str(exc)}
        return {"ok": False, "error": "track_not_found"}

    def _cmd_set_phase_fix(self, tid, on, mode=0, bypass=0):
        """P1-4: align every frequency of one VAR track (switching it on measures the track again, twice)."""
        if self._is_inserting or self._is_pinging:
            return {"ok": False, "busy": True, "status": "Still busy: wait for it or press STOP."}
        tr = self._find_track_by_id(tid)
        if tr is None:
            return {"ok": False, "error": "track_not_found"}
        end = _classify_listeners(list(getattr(tr, "devices", []) or []), self._intended)["end"]
        p = _param_map(end).get("phaseFix") if end is not None else None
        name = _safe_str(getattr(tr, "name", "Track"))
        if p is None:
            status = "Click AUTO ADD LISTENERS first: the listener on '%s' is from before Phase Fix." % name
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = status
            return res
        if on and any(e["isMaster"] and _obj_key(e["track"]) == _obj_key(tr) for e in self._all_entries()):
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = "Phase Fix lines tracks up with each other: the Main doesn't need it."
            return res
        _set_param_norm(p, 1.0 if on else 0.0)
        if on and not bypass:
            return self._cmd_ping_all(mode=mode, bypass=bypass, only_track=tr,
                                      prefix_status="Phase Fix on '%s'." % name)
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status = "Phase Fix %s on '%s'." % ("on" if on else "off", name)
        return res

    def _cmd_set_bypass(self, bypass, mode=0):
        self._status = "BYPASS ON (0-latency passthrough)" if bypass else "BYPASS OFF (PDCFIX active)"
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status
        return res

    def _cmd_remove_all(self, mode=0, bypass=0):
        self._cmd_stop()
        removed = [0]

        def delete_from_container(container):
            devs = list(getattr(container, "devices", []))
            for idx in range(len(devs) - 1, -1, -1):
                d = devs[idx]
                if _is_pdc_listener(d):
                    try:
                        container.delete_device(idx)
                        removed[0] += 1
                    except Exception:
                        pass
                elif getattr(d, "can_have_chains", False):
                    for ch in _rack_chains(d):
                        delete_from_container(ch)

        for entry in self._get_target_tracks(True, True, False):
            delete_from_container(entry["track"])
        self._intended = {}
        self._listener_ids = {}
        self._probed = {}
        self._probe_done = set()
        self._probe_warnings = []

        self._status = "Removed %d PDCFixer Listener VST3(s)." % removed[0]
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status
        return res

    # ---- model ------------------------------------------------------------------
    def _all_entries(self):
        return self._get_target_tracks(True, True, False)

    def _song_timing(self):
        song = self.song()
        tempo, num, den = 120.0, 4, 4
        try:
            tempo = float(getattr(song, "tempo", 120.0) or 120.0)
            num = int(getattr(song, "signature_numerator", 4) or 4)
            den = int(getattr(song, "signature_denominator", 4) or 4)
        except Exception:
            pass
        return tempo, num, den

    def _sample_rate_guess(self, nodes):
        if self._sample_rate > 8000.0:
            return self._sample_rate
        for n in nodes:
            for d in n.devs:
                try:
                    smp = float(getattr(d, "latency_in_samples", 0) or 0)
                    ms = float(getattr(d, "latency_in_ms", 0) or 0)
                    if smp >= 32 and ms > 0.0:
                        est = smp * 1000.0 / ms
                        best = min(_STANDARD_RATES, key=lambda r: abs(r - est))
                        if abs(best - est) / best < 0.02:
                            return best
                except Exception:
                    pass
        return 48000.0

    def _version_warnings(self, model):
        """Listeners not on this Remote Script's version: saved before v0.3.2 (no 'Listener Version' parameter:
        AUTO ADD LISTENERS replaces them) or running another plug-in build (the installer wasn't rerun)."""
        old = 0
        other = set()
        for node in model.nodes:
            for d in node.plan["cls"]["all"]:
                code = _listener_version(d)
                if code == 0:
                    old += 1
                elif code != VERSION_CODE:
                    other.add(code)
        out = []
        if other:
            out.append("PDCFixer Listener plug-in is v%s but the Remote Script is v%s: run the installer again "
                       "and restart Live." % ("/".join(_version_str(c) for c in sorted(other)), VERSION))
        if old:
            out.append("%d PDCFixer Listener(s) are older than v%s: click AUTO ADD LISTENERS to upgrade them." % (
                old, VERSION))
        return out

    def _carry_listener_state(self, old, new):
        """An upgraded listener keeps the replaced one's Listener ID and Probe Key."""
        om = _param_map(old)
        nm = _param_map(new)
        for name in _CARRIED_PARAMS:
            src = om.get(name)
            dst = nm.get(name)
            if src is None or dst is None:
                continue
            norm = _get_param_norm(src)
            if norm >= 0.0:
                _set_param_norm(dst, norm)
        lid = self._listener_ids.pop(_obj_key(old), None)
        if lid:
            self._listener_ids[_obj_key(new)] = lid

    def _ensure_listener_ids(self, entries):
        """Every Chain End gets a stable, unique Listener ID: a Sync Point saves its probed key as that ID."""
        ends = []
        for e in entries:
            cls = _classify_listeners(list(getattr(e["track"], "devices", []) or []), self._intended)
            if cls["end"] is not None:
                ends.append(cls["end"])
        used = set()
        pending = []
        for d in ends:
            p = _param_map(d).get("listenerId")
            if p is None:
                continue
            k = _obj_key(d)
            cur = _param_samples(p, MAX_LISTENER_ID)
            want = self._listener_ids.get(k)
            if want and want not in used:
                if cur != want:
                    _set_samples(p, want, MAX_LISTENER_ID)  # Live reset a fresh listener: re-assert
                used.add(want)
            elif cur > 0 and cur not in used:
                self._listener_ids[k] = cur
                used.add(cur)
            else:
                pending.append((k, p))  # new, or a duplicated track's copy
        for k, p in pending:
            lid = random.randint(1, MAX_LISTENER_ID)
            while lid in used:
                lid = random.randint(1, MAX_LISTENER_ID)
            used.add(lid)
            self._listener_ids[k] = lid
            _set_samples(p, lid, MAX_LISTENER_ID)

    def _sidechain_keys(self, entries):
        """Keys the LOM can't show: Audio To routing plus keys found by the sidechain probe (this session's
        results, else the Probe Key saved on the Sync Point in front of the plug-in). Returns
        (device key -> [(key track, tap)], device key -> key End Listener ID)."""
        ext = _collect_ext_keys([e["track"] for e in entries])
        by_id = {}
        for e in entries:
            for d in list(getattr(e["track"], "devices", []) or []):
                if _is_pdc_listener(d):
                    lid = _param_samples(_param_map(d).get("listenerId"), MAX_LISTENER_ID)
                    if lid > 0 and lid not in by_id:
                        by_id[lid] = e["track"]
        ids = {}
        for e in entries:
            devs = list(getattr(e["track"], "devices", []) or [])
            for i, d in enumerate(devs):
                if not _is_pdc_listener(d):
                    continue
                pk = _param_samples(_param_map(d).get("probeKey"), MAX_LISTENER_ID)
                if pk <= 0 or pk not in by_id:
                    continue
                nxt = next((x for x in devs[i + 1:] if not _is_pdc_listener(x)), None)
                if nxt is None:
                    continue
                dk = _obj_key(nxt)
                if dk in self._probe_done or dk in ext:
                    continue
                ext[dk] = [(by_id[pk], "Post FX")]
                ids[dk] = pk
        live = set(_obj_key(e["track"]) for e in entries)
        for dk, (trk, lid) in self._probed.items():
            if dk not in ext or dk in ids:
                if _obj_key(trk) in live:
                    ext[dk] = [(trk, "Post FX")]
                    ids[dk] = lid
        return ext, ids

    def _build_model(self, mode, relayout):
        song = self.song()
        entries = self._all_entries()
        if not self._is_inserting:
            self._ensure_listener_ids(entries)
        ext_keys, probe_ids = self._sidechain_keys(entries)

        nodes = []
        for i, entry in enumerate(entries):
            ch = MAX_CHANNELS if entry["isMaster"] else min(i + 1, MAX_CHANNELS - 1)
            if relayout and (not self._is_inserting):
                _layout_track(song, entry["track"], ext_keys, self._intended)
            node = _Node(entry, ch)
            node.plan = _plan_track(node.devs, ext_keys, self._intended)
            for t, (tc_dev, _info) in enumerate(node.plan["tcs"]):
                lst = node.plan["assign"].get(_obj_key(tc_dev))
                if lst is not None:
                    node.sync_tc[_obj_key(lst)] = t
            node.pingable = _ping_eligible(entry, node.devs, node.plan["cls"])
            end = node.plan["cls"]["end"]
            if end is not None and node.plan["cls"]["start"] is not None and node.pingable:
                ep = _param_map(end)
                meas = _param_samples(ep.get("measuredLat"), MAX_MANUAL_LAT)
                manual = _param_samples(ep.get("manualLat"), MAX_MANUAL_LAT)
                if meas > 0 and manual >= 0 and meas > manual:
                    # Phase Fix reports the delay it adds as part of the measured latency
                    if meas - manual <= MAX_PING_UNREPORTED + (MAX_PHASE_DELAY if _phase_fix_on(end) else 0):
                        raw_unrep = meas - manual
                        prev = self._settled_unrep.get(node.key)
                        if prev is not None and prev[0] == manual and abs(raw_unrep - prev[1]) <= 1:
                            node.unreported = prev[1]
                        else:
                            node.unreported = raw_unrep
                            self._settled_unrep[node.key] = (manual, raw_unrep)
                    else:
                        node.ping_rejected = meas - manual
                else:
                    self._settled_unrep.pop(node.key, None)
            nodes.append(node)

        by_key = dict((n.key, n) for n in nodes)
        returns = [n for n in nodes if n.entry["isReturn"]]
        master = [n for n in nodes if n.entry["isMaster"]]
        master_track = getattr(song, "master_track", None) if song is not None else None
        for n in nodes:
            if n.entry["isMaster"] or n.entry["isReturn"]:
                continue
            try:
                grp = getattr(n.track, "group_track", None)
                kind, bus = _output_bus(n.track, master_track)
                if kind == "master":
                    grp = None  # a grouped track routed straight to the Master skips its group
                elif kind == "track":
                    grp = bus
                if grp is not None and _obj_key(grp) in by_key:
                    by_key[_obj_key(grp)].children.append(n.key)
                elif master:
                    master[0].children.append(n.key)
            except Exception:
                pass
        for n in nodes:
            if n.entry["isMaster"]:
                continue
            try:
                sends = list(getattr(getattr(n.track, "mixer_device", None), "sends", []) or [])
                for idx, s in enumerate(sends):
                    if idx < len(returns) and returns[idx].key != n.key and _get_param_norm(s) > 0.0:
                        returns[idx].senders.append(n.key)
            except Exception:
                pass
            try:
                if (not n.entry["isReturn"]) and int(getattr(n.track, "current_monitoring_state", 1)) == 0:
                    src = _routing_source(getattr(n.track, "input_routing_type", None),
                                          getattr(n.track, "input_routing_channel", None))
                    if src is not None and _obj_key(src[0]) in by_key and _obj_key(src[0]) != n.key:
                        n.input_src = src
            except Exception:
                pass
        if master:
            for r in returns:
                master[0].children.append(r.key)

        tempo, num, den = self._song_timing()
        delay_comp = getattr(song, "delay_compensation", True) if song is not None else True
        model = LatencyModel(nodes, mode, tempo, self._sample_rate_guess(nodes), num, den, delay_comp=delay_comp)
        model.probe_ids = probe_ids
        model.solve()
        # Remember every listener's identity (also prunes deleted devices); _push_listener_params then
        # re-asserts any parameter Live has reset.
        self._intended = dict((k, v["pos"]) for k, v in model.listener_params.items())
        return model

    def _push_listener_params(self, model, bypass):
        for node in model.nodes:
            ch_norm = float(node.channel - 1) / float(MAX_CHANNELS - 1)
            for d in node.plan["cls"]["all"]:
                lp = model.listener_params.get(_obj_key(d))
                if lp is None:
                    continue
                pm = _param_map(d)
                if bypass:
                    role = ROLE_BYPASS
                elif lp["pos"] == POS_START:
                    # A passthrough Start is not registered on the channel, so the End ignores any stale
                    # (echo / reverb) ping stored in the set and keeps Live's own latency figures.
                    role = ROLE_START if node.pingable else ROLE_BYPASS
                else:
                    role = ROLE_END
                _set_param_norm(pm.get("position"), _POS_NORM[lp["pos"]])
                _set_param_norm(pm.get("channel"), ch_norm)
                _set_param_norm(pm.get("mode"), 1.0 if lp["mode"] else 0.0)
                _set_param_norm(pm.get("grid"), lp.get("grid", 0.5))
                if lp["pos"] != POS_START:
                    _set_samples(pm.get("manualLat"), lp["manual"], MAX_MANUAL_LAT)
                    _set_samples(pm.get("preLat"), lp["pre"], MAX_MANUAL_LAT)
                    _set_samples(pm.get("alignDelay"), lp["align"], MAX_DELAY_SAMPLES)
                if "probeKey" in lp:
                    _set_samples(pm.get("probeKey"), lp["probeKey"], MAX_LISTENER_ID)
                _set_param_norm(pm.get("role"), role)

    def _cmd_scan(self, mode=0, bypass=0, with_returns=True, with_master=True, skip_groups=False):
        self._last_solve_ts = time.time()
        model = self._build_model(mode, relayout=True)
        self._last_model = model
        self._push_listener_params(model, bypass)
        self._sync_mixer_listeners(model)
        self._switches.sync(model)

        rows = []
        on_count = 0
        ping_count = 0
        miss_count = 0
        scan_max_lat = 0
        null_delays = _null_delays(model)
        returns = [n for n in model.nodes if n.entry["isReturn"]]
        extra_warnings = []
        song = self.song()
        master_track = getattr(song, "master_track", None) if song is not None else None
        for node in model.nodes:
            e = node.entry
            if e["isReturn"] and not with_returns:
                continue
            if e["isMaster"] and not with_master:
                continue
            if e["isGroup"] and skip_groups:
                continue
            cls = node.plan["cls"]
            # Live auto-names unnamed return tracks after their devices ("A-PDCFixer Listener | Reverb"): hide ours.
            raw_name = _safe_str(getattr(node.track, "name", "Track")).replace(LISTENER_NAME + " | ", "").replace(
                " | " + LISTENER_NAME, "")
            t_name = ("[MSTR] " + raw_name) if e["isMaster"] else (
                     ("[RET] " + raw_name) if e["isReturn"] else (
                     ("[GRP] " + raw_name) if e["isGroup"] else raw_name))
            pad = model.pad_by_track.get(node.key, 0)
            if pad > 0 and not bypass:
                t_name += "  [ALIGN +%d]" % pad
            if cls["end"] is not None:
                on_count += 1
                status = "PING" if (cls["start"] is not None and node.pingable) else "LOM"
                if status == "PING":
                    ping_count += 1
            else:
                status = "NONE"
                miss_count += 1
            own = _sum_devices_latency(node.devs) + node.unreported
            g_ll, g_lr, g_rl, g_rr = _effective_mix_matrix(node, master_track)
            gain_lq = int(round(g_ll * 10000.0))
            gain_rq = int(round(g_rr * 10000.0))
            gain_lrq = int(round(g_lr * 10000.0))
            gain_rlq = int(round(g_rl * 10000.0))
            gain_q = int(round(0.5 * (gain_lq + gain_rq)))
            send_routes, nonlinear_send = _send_null_routes(node, returns, null_delays, master_track)
            group_nontransparent = _group_has_nontransparent_devices(node)
            child_unrep = any(
                model.by_key.get(ck) is not None and model.by_key[ck].unreported > 0
                for ck in node.children
            )
            approx_null = bool(
                (node.unreported > 0 and (group_nontransparent or nonlinear_send))
                or (e["isGroup"] and group_nontransparent and child_unrep)
            )
            if node.unreported > 0 and nonlinear_send:
                extra_warnings.append("'%s' sends to a non-linear/time-based return (send path not nulled)." % raw_name)
            if node.unreported > 0 and group_nontransparent and not e["isGroup"]:
                extra_warnings.append("NULL on '%s' is approximate (group track holds audio FX)." % raw_name)
            codes = [_listener_version(d) for d in cls["all"]]
            row = {"trackId": node.key, "name": t_name, "type": status, "samples": own,
                   "ch": int(node.channel), "gainQ": gain_q, "gainLQ": gain_lq, "gainRQ": gain_rq,
                   "gainLRQ": gain_lrq, "gainRLQ": gain_rlq, "nullDelay": null_delays.get(node.key, 0),
                   "lv": min(codes) if codes else -1}
            if approx_null:
                row["approx"] = True
            if cls["end"] is not None and _phase_fix_on(cls["end"]):
                row["phaseFix"] = True
                auto = _automated_device(node.devs)
                if auto:
                    extra_warnings.append("'%s': '%s' is automated. Phase Fix only fits the setting it was measured at." % (
                        raw_name, auto))
            if send_routes:
                row["sends"] = send_routes
            rows.append(row)
            if not e["isMaster"] and not e["isGroup"]:
                scan_max_lat = max(scan_max_lat, model.out(node))

        ordered = [r for r in rows if r["type"] != "NONE"] + [r for r in rows if r["type"] == "NONE"]
        if sum(1 for n in model.nodes for d in n.devs if _is_pdc_master(d)) > 1:
            extra_warnings.insert(0, "More than one PDCFixer Control: keep only the one on the Master.")
        warnings = self._version_warnings(model) + list(model.warnings) + extra_warnings + list(self._probe_warnings)
        for node in model.nodes:
            if node.ping_rejected:
                warnings.append("Ping on '%s' measured %d smp more than Live reports - ignored (echo/reverb tail?)." % (
                    _safe_str(getattr(node.track, "name", "")), node.ping_rejected))
        if on_count == 0 and (not self._is_inserting):
            self._status = "Click AUTO ADD LISTENERS to insert PDCFixer Listener across tracks."
        elif not self._is_inserting and (not self._is_pinging):
            if bypass:
                self._status = "BYPASS ON (0-latency passthrough)"
            else:
                base = "Synced (MAX LATENCY)." if mode else "Synced (MIN LATENCY - 0 extra delay)."
                if model.aligned:
                    base = "%s %d sidechain key(s) sample-aligned." % (base, model.aligned)
                if warnings:
                    base = "%s %s" % (base, warnings[0])
                elif model.drifting:
                    base = "%s %d tempo-synced ducker(s) drift in MIN LATENCY mode: use MAX LATENCY." % (base, model.drifting)
                self._status = base

        return {
            "ok": True,
            "status": self._status,
            "maxLat": 0 if bypass else int(scan_max_lat),
            "onCount": on_count,
            "pingCount": ping_count,
            "missCount": miss_count,
            "scAligned": model.aligned,
            "warnings": warnings[:8],
            "busy": bool(self._is_inserting or self._is_pinging),
            "rows": ordered,
        }

    def _find_pdc_browser_item(self):
        if self._pdc_browser_item is not None:
            return self._pdc_browser_item
        app = self.application()
        if app is None:
            return None
        browser = getattr(app, "browser", None)
        if browser is None:
            return None
        plugins_root = getattr(browser, "plugins", None)
        if plugins_root is None:
            return None

        def search_tree(root_item, depth_limit=4):
            stack = [(root_item, 0)]
            while stack:
                node, depth = stack.pop(0)
                try:
                    nm = _safe_str(getattr(node, "name", "")).strip()
                    loadable = bool(getattr(node, "is_loadable", False))
                    if loadable and nm == LISTENER_NAME:
                        return node
                    if depth < depth_limit:
                        children = list(getattr(node, "children", []))
                        vst3_first = [c for c in children if "vst3" in _safe_str(getattr(c, "name", "")).lower()]
                        others = [c for c in children if c not in vst3_first]
                        for child in vst3_first + others:
                            stack.append((child, depth + 1))
                except Exception:
                    pass
            return None

        found = search_tree(plugins_root, depth_limit=4)
        if found is not None:
            self._pdc_browser_item = found
        return found

    def _cmd_auto_insert(self, with_start=False, with_returns=True, with_master=True, skip_groups=False,
                         mode=0, bypass=0, auto_ping=True):
        if self._is_inserting:
            return self._cmd_stop()
        if self._is_pinging:
            return {"ok": False, "busy": True, "status": "Ping still running: wait for it or press STOP."}

        pdc_item = self._find_pdc_browser_item()
        if pdc_item is None:
            self._status = "PDCFixer Listener VST3 not found in Live Browser (rescan plugins in Preferences)."
            return {"ok": False, "error": self._status, "status": self._status}

        ext_keys, probe_ids = self._sidechain_keys(self._all_entries())
        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        steps = []
        end_total = 0
        start_total = 0
        sync_total = 0
        upgrade_total = 0

        for entry in entries:
            tr = entry["track"]
            if (not entry["isReturn"]) and (not entry["isMaster"]):
                try:
                    if not bool(getattr(tr, "has_audio_output", True)):
                        continue
                except Exception:
                    pass
            devs = list(getattr(tr, "devices", []))
            if (not entry["isMaster"]) and _is_midi_track_without_instrument(tr, devs, entry["isReturn"]):
                continue
            plan = _plan_track(devs, ext_keys, self._intended)
            cls = plan["cls"]
            if cls["end"] is None:
                steps.append({"track": tr, "role": "end"})
                end_total += 1
            if with_start and cls["start"] is None:
                steps.append({"track": tr, "role": "start"})
                start_total += 1
            for _d in plan["missing"]:
                steps.append({"track": tr, "role": "sync"})
                sync_total += 1
            # Live restores a saved plug-in with the parameters it had when the set was saved, so older listeners
            # miss the ones added since (see _needs_upgrade): replace them (same role; the layout re-places them;
            # Listener ID and Probe Key carry over).
            for d in cls["all"]:
                if _needs_upgrade(d):
                    pos = self._intended.get(_obj_key(d), _listener_position(d))
                    steps.append({"track": tr, "role": {POS_START: "start", POS_SYNC: "sync"}.get(pos, "end"),
                                  "replace": d})
                    upgrade_total += 1

        if not steps:
            self._status = "All audio tracks already have PDCFixer Listener VST3!"
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status
            return res
        if upgrade_total:
            # A replaced Sync Point sits at the chain's end until the layout moves it, where its saved Probe Key
            # matches nothing: keep the keys found so far for this session so the layout still aligns them.
            for dk, lid in probe_ids.items():
                if dk in ext_keys and ext_keys[dk]:
                    self._probed.setdefault(dk, (ext_keys[dk][0][0], lid))

        self._insert_steps = steps
        self._insert_end_total = end_total
        self._insert_start_total = start_total
        self._insert_sync_total = sync_total
        self._insert_upgrade_total = upgrade_total
        self._insert_mode = mode
        self._insert_bypass = bypass
        self._insert_auto_ping = bool(auto_ping)
        self._is_inserting = True
        self._hold_playback()
        self._status = "Inserting %d PDCFixer Listener VST3(s) via Live Browser..." % len(steps)
        self.schedule_message(1, self._run_next_insert_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_insert_step(self):
        if not self._is_inserting:
            return
        if not self._insert_steps:
            self._finish_auto_insert()
            return

        step = self._insert_steps.pop(0)
        tr = step["track"]
        song = self.song()
        app = self.application()
        browser = getattr(app, "browser", None) if app is not None else None
        pdc_item = self._pdc_browser_item

        if song is None or browser is None or pdc_item is None:
            self._is_inserting = False
            self._status = "Browser load unavailable."
            self._write_response(seq=max(0, self._last_seq), payload={"ok": False, "busy": False, "status": self._status})
            return

        try:
            before = set(_obj_key(d) for d in list(getattr(tr, "devices", [])) if _is_pdc_listener(d))
            song.view.selected_track = tr
            try:
                tr.view.device_insert_mode = 0
            except Exception:
                pass
            browser.load_item(pdc_item)
            added = [d for d in list(getattr(tr, "devices", []))
                     if _is_pdc_listener(d) and _obj_key(d) not in before]
            if not added:
                self._log("insert: no new listener on '%s' after load_item (role %s)" % (
                    _safe_str(getattr(tr, "name", "")), step["role"]))
            if added:
                pos = {"start": POS_START, "sync": POS_SYNC}.get(step["role"], POS_END)
                self._intended[_obj_key(added[-1])] = pos
                pm = _param_map(added[-1])
                _set_param_norm(pm.get("position"), _POS_NORM[pos], force=True)
                _set_param_norm(pm.get("role"), ROLE_START if pos == POS_START else ROLE_END)
                old = step.get("replace")
                if old is not None:
                    self._carry_listener_state(old, added[-1])
                    for i, x in enumerate(list(getattr(tr, "devices", []))):
                        if _same(x, old):
                            tr.delete_device(i)
                            break
                    self._intended.pop(_obj_key(old), None)
            _layout_track(song, tr, self._sidechain_keys(self._all_entries())[0], self._intended)
            self._status = "Inserting listeners (%d left)..." % len(self._insert_steps)
        except Exception as exc:
            self._status = "Insert error: %s" % _safe_str(exc)

        self.schedule_message(1, self._run_next_insert_step)

    def _finish_auto_insert(self):
        self._is_inserting = False
        song = self.song()
        try:
            if song is not None and song.master_track is not None:
                song.view.selected_track = song.master_track
        except Exception:
            pass
        status = "Inserted %d End + %d Start + %d Sync Point VST3(s)." % (
            getattr(self, "_insert_end_total", 0), getattr(self, "_insert_start_total", 0),
            getattr(self, "_insert_sync_total", 0))
        if getattr(self, "_insert_upgrade_total", 0):
            status += " Upgraded %d older listener(s)." % self._insert_upgrade_total
        mode = getattr(self, "_insert_mode", 0)
        bypass = getattr(self, "_insert_bypass", 0)
        res = self._cmd_scan(mode=mode, bypass=bypass)
        if getattr(self, "_insert_auto_ping", True) and not bypass:
            ping_res = self._cmd_ping_all(
                mode=mode, bypass=bypass, drain_min_ticks=6, prefix_status=status, quiet_if_empty=True)
            if ping_res.get("busy"):
                self._write_response(seq=max(0, self._last_seq), payload=ping_res)
                return
        self._status = status
        res["status"] = status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()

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

    # ---- sidechain probe (runs at the end of PING ALL) ------------------------------
    def _probe_begin(self):
        """Plans the probe. False when there's nothing to test (no plug-in with a hidden key) or the
        listeners are too old to probe."""
        self._probe = None
        model = self._build_model(getattr(self, "_ping_mode", 0), relayout=False)
        # Only live 'Audio To' routes are certain: keys found by an earlier probe are tested again
        ext_keys = _collect_ext_keys([e["track"] for e in self._all_entries()])
        returns = [n.track for n in model.nodes if n.entry["isReturn"]]
        master_end = None
        keys = []    # (node, Chain End, Listener ID): every track that could key something
        ducked = []  # (node, devices with a hidden key)
        for node in model.nodes:
            cls = node.plan["cls"]
            if node.entry["isMaster"]:
                master_end = cls["end"]
                continue
            if cls["end"] is None:
                continue
            if not _reaches_ext_out(node.track, returns):  # anything heading to Ext. Out never bursts
                keys.append((node, cls["end"],
                             _param_samples(_param_map(cls["end"]).get("listenerId"), MAX_LISTENER_ID)))
            if cls["start"] is not None:
                hidden = _probe_hidden_devices(node.devs, cls, ext_keys)
                if hidden:
                    ducked.append((node, hidden))
        if not ducked or not keys:
            return False
        if master_end is None or _param_map(master_end).get("probeRounds") is None:
            self._probe_warnings = ["Sidechain probe skipped: Master needs an up-to-date End listener "
                                    "(AUTO ADD) so the test bursts never reach the speakers."]
            return False
        if any(_param_map(d).get("probeRounds") is None for n in model.nodes for d in n.plan["cls"]["all"]):
            self._probe_warnings = ["Sidechain probe needs v0.3.0 listeners: click AUTO ADD LISTENERS once to "
                                    "upgrade the older ones."]
            return False
        song = self.song()
        if not getattr(song, "solo_in_place", True) and any(
                getattr(t, "solo", False) for t in list(song.tracks) + list(song.return_tracks)):
            self._probe_warnings = ["Sidechain probe skipped: a track is soloed in Cue mode, so the test bursts "
                                    "could reach the headphones. Unsolo and PING ALL again."]
            return False
        rounds, weight, codes = _probe_codes(len(keys))
        if rounds + 2 > MAX_PROBE_ROUNDS:
            self._probe_warnings = ["Sidechain probe skipped: too many tracks (%d)." % len(keys)]
            return False
        self._probe_warnings = []
        self._probe = {"model": model, "keys": keys, "ducked": ducked, "all_ducked": list(ducked),
                       "phase": 1, "found": {}, "pending": {}, "unclear": set(), "warn": []}
        self._probe_run(list(range(len(keys))), rounds, weight, codes)
        return True

    def _probe_listeners(self):
        out = []
        if self._probe is None:
            return out
        for node in self._probe["model"].nodes:
            cls = node.plan["cls"]
            for d in (cls["start"], cls["end"]):
                if d is not None:
                    out.append(d)
        return out

    def _probe_run(self, key_idx, rounds, weight, codes):
        pr = self._probe
        if pr is None or not self._is_pinging:
            return
        pr.update({"idx": key_idx, "rounds": rounds, "weight": weight, "codes": codes})
        # Round 0 is a silent warm-up (chains settle on the test noise, reverbs fill up), so code bit b plays in
        # round b + 1; the last round is the silent control round.
        code_of = dict((_obj_key(pr["keys"][i][1]), codes[j] << 1) for j, i in enumerate(key_idx))
        listeners = self._probe_listeners()
        for d in listeners:
            _set_samples(_param_map(d).get("probeCode"), code_of.get(_obj_key(d), 0), MAX_PROBE_MASK)
        for d in listeners:  # codes first, then the start trigger
            _set_samples(_param_map(d).get("probeRounds"), rounds + 2, MAX_PROBE_ROUNDS)
        secs = (rounds + 2) * PROBE_ROUND_S
        pr["ready_at"] = self._probe_clock() + secs + 0.4  # Live's ticks aren't exactly TICK_S
        self._status = "Probing sidechains: %d track(s) at once in %d round(s) (~%.0f s)..." % (
            len(key_idx), rounds + 2, secs)
        self.schedule_message(int(math.ceil(secs / TICK_S)) + 4, self._probe_collect)

    def _probe_clock(self):
        return time.time()

    def _probe_stop_params(self):
        if self._probe is not None:
            for d in self._probe_listeners():
                _set_samples(_param_map(d).get("probeRounds"), 0, MAX_PROBE_ROUNDS)

    def _probe_collect(self):
        pr = self._probe
        if pr is None:
            return
        if not self._is_pinging:  # STOP
            self._probe_stop_params()
            self._probe = None
            return
        if self._probe_clock() < pr.get("ready_at", 0):
            self.schedule_message(2, self._probe_collect)
            return
        results = dict((n.key, _param_samples(_param_map(n.plan["cls"]["end"]).get("probeResult"), MAX_PROBE_MASK))
                       for n, _h in pr["ducked"])
        self._probe_stop_params()
        self._log("sidechain probe phase %d: %d round(s), codes %s, results %s" % (
            pr["phase"], pr["rounds"],
            dict((_safe_str(getattr(pr["keys"][i][0].track, "name", "")), pr["codes"][j])
                 for j, i in enumerate(pr["idx"])),
            dict((_safe_str(getattr(n.track, "name", "")), results[n.key] >> 1 if results[n.key] >= 0 else -1)
                 for n, _h in pr["ducked"])))
        retest = set()
        for node, _hidden in pr["ducked"]:
            obs = results[node.key]
            if obs < 0:
                pr["unclear"].add(node.key)
                continue
            obs >>= 1  # drop the warm-up round
            own = [j for j, i in enumerate(pr["idx"]) if pr["keys"][i][0].key == node.key]
            found, problem = _probe_decode(obs, pr["rounds"], pr["weight"], pr["codes"], own)
            keys = [pr["idx"][j] for j in found]
            tname = _safe_str(getattr(node.track, "name", ""))
            if problem:
                pr["unclear"].add(node.key)
            else:
                pr["unclear"].discard(node.key)
            if problem == "unstable":
                pr["warn"].append("Sidechain probe: '%s' changes level by itself (LFO / modulation?) - not tested."
                                  % tname)
            elif problem == "ambiguous" and pr["phase"] == 1 and keys:
                pr["pending"][node.key] = keys
                retest.update(keys)
            elif problem == "ambiguous":
                pr["warn"].append("Sidechain probe: '%s' gave an unclear result - run PING ALL again." % tname)
            elif keys:
                pr["found"][node.key] = keys
        if retest and len(retest) + 2 <= MAX_PROBE_ROUNDS:
            # Re-test only the candidates, one per round (still all chains at once)
            idx = sorted(retest)
            pr["phase"] = 2
            pr["ducked"] = [(n, h) for n, h in pr["ducked"] if n.key in pr["pending"]]
            self.schedule_message(3, lambda: self._probe_run(idx, len(idx), 1, [1 << j for j in range(len(idx))]))
            return
        self._probe_finish()

    def _probe_finish(self):
        pr = self._probe
        self._probe = None
        if pr is None:
            return
        notes = []
        for node, hidden in pr["all_ducked"]:
            # Only a clean, positive answer replaces what an earlier probe found: an unclear or silent re-test
            # keeps it (a raised threshold must not throw away a real key). REMOVE ALL forgets everything.
            if node.key in pr["unclear"] or not pr["found"].get(node.key):
                continue
            for d in hidden:
                self._probe_done.add(_obj_key(d))
                self._probed.pop(_obj_key(d), None)
        ext_keys = self._sidechain_keys(self._all_entries())[0]
        for node, hidden in pr["all_ducked"]:
            keys = pr["found"].get(node.key)
            if not keys:
                continue
            tname = _safe_str(getattr(node.track, "name", ""))
            # A dip from a key this track already uses (Live's Compressor, Audio To) is that device's doing
            known = set()
            for d in node.devs:
                for src, _tap, _prefix in _tc_info(d, ext_keys)["sc"]:  # racks included
                    known.add(_obj_key(src))
            keys = [k for k in keys if pr["keys"][k][0].key not in known]
            if not keys:
                continue
            if len(keys) > 1:
                pr["warn"].append("Sidechain probe: %d tracks key '%s' - can't tell which plug-in each one drives."
                                  % (len(keys), tname))
                continue
            key_node, _key_end, lid = pr["keys"][keys[0]]
            dev, guessed = _probe_pick_device(hidden)
            self._probed[_obj_key(dev)] = (key_node.track, lid)
            notes.append("'%s' on '%s' is keyed from '%s'" % (
                _dev_name(dev), tname, _safe_str(getattr(key_node.track, "name", ""))))
            if guessed:
                pr["warn"].append("Sidechain probe: several plug-ins on '%s' could be keyed - assumed '%s'."
                                  % (tname, _dev_name(dev)))
        self._probe_warnings = pr["warn"]
        self._finish_ping(notes)
