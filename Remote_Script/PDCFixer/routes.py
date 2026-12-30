"""What Live doesn't tell a script about the wiring of a set, read from the saved .als (read-only): the sidechain
source of plug-ins and of Glue / Gate / Multiband / Auto Filter, the exact place inside a rack a sidechain listens
at, Track Delays, and which sends are pre-fader or disabled.

Right after a set is opened or saved the file is what is in Live, so that is when it is read, a slice at a time. What
is changed later counts from the next save on; the sidechain probe of PING ALL finds a changed key before that.
"""
from __future__ import absolute_import, division, unicode_literals

import os
import re
import time

from .constants import MAX_LISTENER_ID
from .lom import _dev_name, _is_pdc_listener, _is_pdc_master, _obj_key, _rack_chains, _safe_str
from .params import _param_map, _param_samples
from .setfile import SetFileError
from .sidechain import _plain_path, _sidechain_sources

CHECK_S = 2.0         # how often to look whether the set was saved
READ_S = 0.02         # per tick, on Live's main thread
_TAPS = {"PreFxOut": "Pre FX", "PostFxOut": "Post FX", "TrackOut": "Post Mixer", "ChainOut": "Post Mixer"}
_STEP_RE = re.compile(r"^(\d+)\.([BR])(\d+)$")


def _walk(chain, path=()):
    """(device, its place as SavedTrack.device wants it) for a device chain, racks included."""
    ours = [d for d in chain if not _is_pdc_listener(d)]
    for i, d in enumerate(ours):
        here = path + ((i, len(ours)),)
        yield d, here
        chains = _rack_chains(d)
        for k, ch in enumerate(chains):
            for x in _walk(list(getattr(ch, "devices", []) or []), here + ((k, len(chains)),)):
                yield x


class SavedRoutes(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _routes_reset(self):
        self._routes_file = None      # (path, time of the save) that was read
        self._routes_seen = None      # ... that was seen at the last look: a file still being written changes
        self._routes_next = 0.0
        self._routes_job = None
        self._routes_failed = None
        self._routes_clear()

    def _routes_clear(self):
        self._saved_keys = {}         # device key -> [(key track, tap)]; [] = it has no key
        self._saved_taps = {}         # (key track, tap as shown) -> ([(rack key, chain number)], tap)
        self._saved_delays = {}       # track key -> (Track Delay, is it in samples)
        self._saved_pre = []          # per return track: is its send pre-fader
        self._saved_sends = {}        # (track key, send number) -> is it enabled

    def _routes_close(self):
        if self._routes_job is not None and self._routes_job["reader"] is not None:
            self._routes_job["reader"].close()
        self._routes_job = None

    def _routes_poll(self):
        """Called about ten times a second."""
        if self._is_inserting or self._is_pinging or not self._settings.read_set:
            return
        try:
            if self._routes_job is not None:
                self._routes_step(self._routes_job)
                return
            now = time.time()
            if now < self._routes_next:
                return
            self._routes_next = now + CHECK_S
            path = _safe_str(getattr(self.song(), "file_path", "") or "")
            seen = (path, os.path.getmtime(path)) if path and os.path.isfile(path) else None
            settled, self._routes_seen = seen == self._routes_seen, seen
            if seen is None:
                if self._routes_file is not None:  # another, unsaved set
                    self._routes_file = None
                    self._routes_clear()
            elif settled and seen != self._routes_file:
                self._routes_job = {"reader": self._settings.open_set(path), "file": seen, "todo": None,
                                    "found": ({}, {}, {}), "ids": None, "sends": {}}
        except Exception as exc:
            self._routes_give_up(exc)

    def _routes_give_up(self, exc):
        self._routes_file = self._routes_seen  # not again before the next save
        self._routes_close()
        self._routes_clear()
        self._log("routing not read from the saved set: %s" % _safe_str(exc))

    def _routes_step(self, job):
        reader = job["reader"]
        if job["todo"] is None:
            if reader.step(READ_S):
                job["todo"] = self._all_entries()
                job["ids"] = self._routes_tracks(reader)
            return
        if job["todo"]:  # one track per tick
            entry = job["todo"].pop(0)
            self._routes_track(reader.track(*self._spot_where(entry)), entry["track"], job)
            return
        self._saved_keys, taps, self._saved_delays = job["found"]
        self._saved_taps = dict((k, v) for k, v in taps.items() if v is not None)
        self._saved_pre = reader.sends_pre()
        self._saved_sends = job["sends"]
        for dk in self._saved_keys:  # newer than what a probe found before the save
            self._probed.pop(dk, None)
            self._probe_done.discard(dk)
        self._routes_file = job["file"]
        self._routes_close()
        self._last_solve_ts = 0.0
        keyed = sum(1 for v in self._saved_keys.values() if v)
        if keyed or self._saved_delays or any(self._saved_pre):
            self._log("from the saved set: %d hidden sidechain(s), %d Track Delay(s), %d pre-fader return(s)" % (
                keyed, len(self._saved_delays), sum(1 for p in self._saved_pre if p)))

    def _routes_tracks(self, reader):
        """Track Id in the file -> (Live's track, SavedTrack)."""
        out = {}
        for e in self._all_entries():
            if not e["isMaster"]:
                saved = reader.track(*self._spot_where(e))
                out[saved.track_id] = (e["track"], saved)
        return out

    def _routes_track(self, saved, track, job):
        for i, on in enumerate(saved.sends()):
            job["sends"][(_obj_key(track), i)] = on
        delays = job["found"][2]
        delay = saved.delay()
        if delay[0]:
            delays[_obj_key(track)] = delay
        for d, place in _walk(list(getattr(track, "devices", []) or [])):
            if _is_pdc_master(d):
                continue
            try:
                self._routes_device(saved, d, place, job)
            except SetFileError as exc:  # changed since the save: nothing known about this one
                self._log("sidechain of '%s' on '%s' not read from the saved set: %s" % (
                    _dev_name(d), _safe_str(getattr(track, "name", "")), _safe_str(exc)))

    def _routes_device(self, saved, d, place, job):
        keys, taps, _delays = job["found"]
        shown = _sidechain_sources(d)
        hidden = not hasattr(d, "input_routing_type") and not list(getattr(d, "audio_inputs", []) or [])
        if not (shown or hidden):
            return
        el, _racks = saved.device(place, _safe_str(getattr(d, "class_name", "")))
        target = saved.sidechain(el)
        if target is None:
            return
        source = self._routes_source(target, job["ids"])
        if hidden:
            if source is None and target[0] and not target[0].startswith("AudioIn/None"):
                return  # an external input, the Main, ...: nothing that could be lined up
            keys[_obj_key(d)] = [source[:2]] if source is not None else []
        if source is None or source[2] is None:
            return
        for src, tap in [source[:2]] if hidden else shown:
            # Live's own text may be newer than the file: the two have to mean the same kind of place
            if _obj_key(src) != _obj_key(source[0]) or "|" not in tap or (
                    tap.split("|")[-1].strip() != source[1].split("|")[-1].strip()):
                continue
            k = (_obj_key(src), _plain_path(tap))
            taps[k] = source[2] if taps.get(k, source[2]) == source[2] else None  # two chains of the same name

    @staticmethod
    def _routes_source(target, tracks):
        """(key track, tap as Live shows it, place inside its racks or None) of a saved sidechain."""
        parts = target[0].split("/")
        if len(parts) != 3 or parts[0] != "AudioIn" or not parts[1].startswith("Track."):
            return None
        if parts[1][6:] not in tracks:
            return None
        track, saved = tracks[parts[1][6:]]
        if parts[2] in _TAPS:
            return track, _TAPS[parts[2]], None
        steps = parts[2].split(",")
        tail = _TAPS.get(steps.pop())
        if not parts[2].startswith("DeviceOut.") or tail is None:
            return None
        steps[0] = steps[0][len("DeviceOut."):]
        numbers = saved.chain_place([_STEP_RE.match(s).groups() if _STEP_RE.match(s) else None for s in steps])
        # The same way through Live's racks
        devs, place, names = list(getattr(track, "devices", []) or []), [], []
        for dev_no, dev_count, chain_no, chain_count in numbers:
            devs = [d for d in devs if not _is_pdc_listener(d)]
            chains = _rack_chains(devs[dev_no]) if len(devs) == dev_count else []
            if len(chains) != chain_count:
                raise SetFileError("the saved set has other devices")
            place.append((_obj_key(devs[dev_no]), chain_no))
            names.append(_safe_str(getattr(devs[dev_no], "name", "")))
            devs = list(getattr(chains[chain_no], "devices", []) or [])
            last = _safe_str(getattr(chains[chain_no], "name", ""))
        return track, " | ".join(names + [last, tail]), (tuple(place), tail)

    def _sends_off(self):
        """(track key, send number) of every disabled send."""
        return set(k for k, on in self._saved_sends.items() if not on)

    def _routes_apply(self, ext, ids):
        """Adds the saved sidechains to the keys the script knows (see _sidechain_keys)."""
        ends = {}
        live = set()
        for e in self._all_entries() if self._saved_keys else ():
            live.add(_obj_key(e["track"]))
            for d in list(getattr(e["track"], "devices", []) or []):
                lid = _param_samples(_param_map(d).get("listenerId"), MAX_LISTENER_ID) if _is_pdc_listener(d) else 0
                if lid > 0:
                    ends[_obj_key(e["track"])] = lid
        for dk, keys in self._saved_keys.items():
            if dk in self._probed or dk in self._probe_done or (dk in ext and dk not in ids):
                continue  # a probe since the save, or a track's Audio To, says more
            keys = [(src, tap) for src, tap in keys if _obj_key(src) in live]  # deleted since the save
            ext.pop(dk, None)
            ids.pop(dk, None)
            if keys:
                ext[dk] = keys
                if keys[0][1] in ("Post FX", "Post Mixer") and _obj_key(keys[0][0]) in ends:
                    ids[dk] = ends[_obj_key(keys[0][0])]
