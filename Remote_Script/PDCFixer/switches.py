"""Hidden latency that goes away while automation has an effect switched off.

Live keeps the latency a plug-in reports when it is switched off, but latency a plug-in hides is gone: the track
then plays early. PING ALL measures such a track in each on/off combination that occurs in the song. The longest one
is what gets reported to Live (so its delay compensation never restarts), and while another one is active the Chain
End's 'Switch Delay' holds the track back by the difference.

The measurements are kept in the set (Song.set_data), under the Chain End's Listener ID.
"""
from __future__ import absolute_import, division, unicode_literals

import json

from .constants import MAX_LISTENER_ID, MAX_MANUAL_LAT, MAX_PING_UNREPORTED
from .lom import _obj_key, _same
from .params import _get_param_norm, _param_map, _param_samples, _phase_fix_on, _set_samples
from .spots import TrackSpots

_DATA_KEY = "PDCFixerSwitches"
_MAX_TRIES = 5     # pings of one combination until two in a row agree
_MAX_MISSED = 3    # ... of which this many may find nothing
_JITTER = 2  # two pings of the same thing can differ by a sample or so


def _hidden(end):
    """(hidden latency of the Chain End's last ping, latency Live reported then) or None."""
    pm = _param_map(end)
    measured = _param_samples(pm.get("measuredLat"), MAX_MANUAL_LAT)
    manual = _param_samples(pm.get("manualLat"), MAX_MANUAL_LAT)
    if measured < 0 or manual < 0:
        return None
    return max(0, measured - manual), manual


def _listener_id(end):
    return _param_samples(_param_map(end).get("listenerId"), MAX_LISTENER_ID)


class SwitchTable(object):
    def __init__(self, surface):
        self._surface = surface
        self._saved = None       # Listener ID (text) -> {"devs": [...], "table": [[states, hidden]...], "manual"}
        self._running = {}       # Chain End key -> what this PING ALL found so far
        self._listening = []     # (parameter, callback)
        self._watched = []       # (Chain End, entry, [Device On parameters])
        self._sig = None

    # ---- stored in the set -------------------------------------------------------------
    def _load(self):
        if self._saved is None:
            self._saved = {}
            try:
                data = json.loads(self._surface.song().get_data(_DATA_KEY, "{}"))
                for lid, e in data.items():
                    self._saved[lid] = {"devs": [str(d) for d in e["devs"]], "manual": int(e["manual"]),
                                        "table": [([bool(x) for x in s], int(h)) for s, h in e["table"]]}
            except Exception:
                pass  # nothing saved yet, or not by this version
        return self._saved

    def _store(self):
        try:
            self._surface.song().set_data(_DATA_KEY, json.dumps(self._saved))
        except Exception as exc:
            self._surface._log("switched effects can't be saved with the set: %s" % exc)

    # ---- during PING ALL -----------------------------------------------------------------
    def forget(self, ends):
        """These are about to be measured again."""
        self._running = {}
        saved = self._load()
        gone = [k for k in (str(_listener_id(e)) for e in ends) if saved.pop(k, None) is not None]
        if gone:
            self._store()
            self._sig = None

    def expect(self, end, name, ts, moving):
        self._running[_obj_key(end)] = {"end": end, "name": name, "devs": [ts.switch(i)[1] for i in moving],
                                        "found": {}, "steps": {}, "tries": {}, "again": False}

    def record(self, step, arrived):
        """A ping of one combination is over. True if this combination is settled, False to ping it again: an effect
        that was only just switched on may still glide to its place, so two pings in a row have to agree. One that
        found nothing doesn't count (it isn't 'no latency')."""
        end, _wait, _beat, combo = step
        r = self._running.get(_obj_key(end))
        if r is None:
            return True
        r["steps"][combo] = step
        tries = r["tries"].setdefault(combo, [])
        tries.append(_hidden(end) if arrived else None)
        if len(tries) > 1 and None not in tries[-2:] and abs(tries[-1][0] - tries[-2][0]) <= _JITTER:
            r["found"][combo] = tries[-1]
            return True
        if len(tries) >= _MAX_TRIES or tries.count(None) >= _MAX_MISSED:
            r["found"].pop(combo, None)
            self._surface._log("ping: '%s' gives no steady result with its effects switched like this (%s)" % (
                r["name"], ", ".join("-" if t is None else str(t[0]) for t in tries)))
            return True
        return False

    def finish(self):
        """After the last ping: stores what was found. Returns pings still needed: the Chain End has to end up with
        the longest result, because that is the latency it reports."""
        again = []
        changed = False
        for key, r in list(self._running.items()):
            found = r["found"]
            if not found:
                del self._running[key]
                continue
            longest = max(h for h, _m in found.values())
            shortest = min(h for h, _m in found.values())
            now = _hidden(r["end"])
            if longest - shortest > _JITTER and (now is None or abs(now[0] - longest) > _JITTER) and not r["again"]:
                r["again"] = True
                r["tries"] = {}
                again.append(r["steps"][next(c for c, v in found.items() if v[0] == longest)])
                continue
            del self._running[key]
            lid = _listener_id(r["end"])
            if longest - shortest <= _JITTER or now is None or abs(now[0] - longest) > _JITTER or lid <= 0:
                continue
            self._load()[str(lid)] = {"devs": r["devs"], "manual": now[1],
                                      "table": [(list(c), v[0]) for c, v in sorted(found.items())]}
            changed = True
            self._surface._log("ping: '%s' hides %s samples, depending on which effects are on" % (
                r["name"], " / ".join(str(h) for h in sorted(set(v[0] for v in found.values())))))
        if changed:
            self._store()
        self._sig = None
        return again

    # ---- while playing -------------------------------------------------------------------
    def detach(self):
        for p, cb in self._listening:
            try:
                p.remove_value_listener(cb)
            except Exception:
                pass
        self._listening = []
        self._watched = []
        self._sig = None

    def sync(self, model):
        """Follows the switches of the tracks in the model (called with every solve)."""
        saved = self._load()
        sig = tuple((n.key, tuple(_obj_key(d) for d in n.devs)) for n in model.nodes)
        if sig != self._sig:
            self.detach()
            self._sig = sig
            for n in model.nodes if saved else ():
                cls = n.plan["cls"]
                entry = saved.get(str(_listener_id(cls["end"]))) if cls["end"] is not None else None
                if entry is None or cls["start"] is None or not n.pingable:
                    continue
                first, last = [next(i for i, d in enumerate(n.devs) if _same(d, x)) for x in (cls["start"], cls["end"])]
                ts = TrackSpots(n.devs, first + 1, last)
                params = [ts.find_switch(k) for k in entry["devs"]]
                if None in params:
                    continue  # the chain was changed: until the next PING ALL there's nothing to go by
                self._watched.append((cls["end"], entry, params))
                for p in params:
                    try:
                        p.add_value_listener(self._on_switch)
                        self._listening.append((p, self._on_switch))
                    except Exception:
                        pass
        self.apply()
        ends = [w[0] for w in self._watched]
        for n in model.nodes:  # nothing (any more) to make up for
            end = n.plan["cls"]["end"]
            if end is not None and not any(_same(end, e) for e in ends):
                _set_samples(_param_map(end).get("switchDelay"), 0, MAX_PING_UNREPORTED)

    def _on_switch(self):
        self.apply()
        self._surface.schedule_message(1, self.apply)  # Live can refuse changes made inside a notification

    def apply(self):
        for end, entry, params in self._watched:
            _set_samples(_param_map(end).get("switchDelay"), self._missing(end, entry, params), MAX_PING_UNREPORTED)

    @staticmethod
    def _missing(end, entry, params):
        now = _hidden(end)
        longest = max(h for _s, h in entry["table"])
        # The chain's latency or its ping result has changed since: the table no longer belongs to it
        if now is None or now[1] != entry["manual"] or abs(now[0] - longest) > _JITTER or _phase_fix_on(end):
            return 0
        states = [_get_param_norm(p) >= 0.5 for p in params]
        return next((longest - h for s, h in entry["table"] if list(s) == states), 0)
