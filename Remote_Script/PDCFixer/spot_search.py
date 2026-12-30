"""Moves the playhead to where automation lets a ping through (spots.py says where), and always back."""
from __future__ import absolute_import, division, unicode_literals

import time

from .constants import CONTROL_NAME
from .lom import _is_pdc_master, _obj_key, _safe_str, _same
from .params import _get_param_norm, _param_map
from .settings import ReadingIsOff
from .spots import (
    FILE_MAX_TICKS, FILE_READ_S, FILE_SPOT_COUNT, SPOT_LOOK_TICKS, SPOT_SETTLE_TICKS, FileSpots, TrackSpots, choose,
    ping_jobs, positions,
)


class SpotSearch(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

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
        """targets: [(name, Chain End, (kind, index, count) of the track, chain devices, first and last index
        between Start and End[, path, enclosing racks])]. True if there's something to search for."""
        song = self.song()
        found = []
        for item in targets:
            name, end, where, devs, first, last = item[:6]
            path = item[6] if len(item) > 6 else ()
            racks = item[7] if len(item) > 7 else ()
            ts = TrackSpots(devs, first, last, path, racks)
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
            if not self._settings.read_set:  # maybe switched off just now
                raise ReadingIsOff("READ .ALS is off")
            if s["reader"] is None:
                path = _safe_str(getattr(song, "file_path", "") or "")
                if not path:
                    raise RuntimeError("the set was never saved")
                s["reader"] = self._settings.open_set(path)
            s["ticks"] += 1
            if s["ticks"] > FILE_MAX_TICKS:
                raise RuntimeError("the set is too big")
            if not s["reader"].step(FILE_READ_S):
                self._later(1, lambda: self._spot_read(s))
                return
            home = float(song.current_song_time)
            beats = [home] + positions(s["last"], FILE_SPOT_COUNT)
            if len(s["files"]) < len(s["tracks"]):  # one track per call
                name, _end, ts, where = s["tracks"][len(s["files"])]
                f = FileSpots(ts, s["reader"].track(*where))
                if not f.agrees(home):
                    raise RuntimeError("'%s' has changed since the last save" % name)
                s["files"].append((f, f.rows(beats)))
                self._later(1, lambda: self._spot_read(s))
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
            self._later(1, self._run_next_ping_step)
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
        # tracks already measured keep their result: only the others are looked for again
        s["tracks"] = [t for t in s["tracks"] if any(_same(t[1], x[0]) for x in left)]
        self._switches.restart([t[1] for t in s["tracks"]])
        for _n, _e, ts, _where in s["tracks"]:
            ts.reset()
        s["at"], s["usable"] = 0, []
        self._spot_search = s
        self._later(SPOT_SETTLE_TICKS, lambda: self._spot_look(s))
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
                self._later(SPOT_LOOK_TICKS, lambda: self._spot_look(s))
                return
            jobs = self._spot_jobs(s, [ts.rows() for _n, _e, ts, _where in s["tracks"]], s["usable"])
            self._spot_share(s, jobs, s["beats"], "found by stepping through the song")
        except Exception as exc:
            self._log("ping: no search for the best spot: %s" % _safe_str(exc))
        self._spot_search = None
        self._status = "Pinging %d channel(s)..." % len(self._ping_devices)
        # Back to where the playhead was: the tracks that need no other spot come first
        moved = self._spot_restore()
        self._later(self._settle_ticks() if moved else 1, self._run_next_ping_step)
