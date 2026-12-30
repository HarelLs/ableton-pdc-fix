"""Hidden latency that goes away while automation has an effect switched off.

Live keeps the latency a plug-in reports when it is switched off, but latency a plug-in hides is gone: the track
then plays early. PING ALL measures such a track in each on/off combination that occurs in the song. The longest one
is what gets reported to Live (so its delay compensation never restarts), and while another one is active the listeners'
'Switch Delay' holds the track back by the difference: at the first Sync Point behind the effect, so a compressor
keyed from another track stays in time too, or else at the Chain End.

The measurements are kept in the set (Song.set_data), under the Chain End's Listener ID.
"""
from __future__ import absolute_import, division, unicode_literals

import json

from .constants import MAX_LISTENER_ID, MAX_LONG_UNREPORTED, MAX_MANUAL_LAT, MAX_PING_UNREPORTED
from .layout import _chain_path
from .lom import _obj_key, _same
from .params import (
    _get_param_norm, _match_count, _most_hidden, _param_map, _param_samples, _set_samples,
)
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


def _forget_long(end, hidden):
    """The long latency the user once confirmed is gone: something new that is as late has to be confirmed again."""
    if 0 <= hidden <= MAX_PING_UNREPORTED:
        _set_samples(_param_map(end).get("longLat"), 0, MAX_LONG_UNREPORTED)


def _hidden_at(sync, start):
    """Hidden latency between the Chain Start and a Sync Point in the last ping."""
    declared = [max(0, _param_samples(_param_map(d).get("manualLat"), MAX_MANUAL_LAT)) for d in (sync, start)]
    return max(0, _param_samples(_param_map(sync).get("measuredLat"), MAX_MANUAL_LAT) - (declared[0] - declared[1]))


def _agree(a, b):
    """Two pings: ([hidden latency at each Sync Point or None, ..., at the Chain End], reported latency)"""
    return all((x is None) == (y is None) and (x is None or abs(x - y) <= _JITTER) for x, y in zip(a[0], b[0]))


def _holds(longest, now):
    """What each Sync Point and the Chain End have to hold back so that the hidden latencies 'now' become 'longest'.
    None if that would be too much further down the chain."""
    out, held = [], 0
    for want, h in zip(longest, now):
        if want - h - held < -_JITTER:
            return None
        out.append(max(0, want - h - held))
        held += out[-1]
    return out


def _listener_id(end):
    return _param_samples(_param_map(end).get("listenerId"), MAX_LISTENER_ID)


class SwitchTable(object):
    def __init__(self, surface):
        self._surface = surface
        self._saved = None       # Listener ID (text) -> {"devs": [...], "table": [[states, [hidden...]]...], "manual"}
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
                                        "table": [([bool(x) for x in s], [int(x) for x in h])
                                                  for s, h in e["table"]]}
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
        self._release()
        saved = self._load()
        gone = [k for k in (str(_listener_id(e)) for e in ends) if saved.pop(k, None) is not None]
        if gone:
            self._store()
            self._sig = None

    def _release(self):
        """Stops following the switches and holds nothing back: a ping has to measure the chain as it is."""
        for end, _entry, _params, syncs in self._watched:
            for d in list(syncs) + [end]:
                try:
                    self._hold(d, 0)
                except Exception:
                    pass  # deleted meanwhile
        self.detach()

    def restart(self, ends):
        """What was recorded for these so far doesn't count."""
        for end in ends:
            self._running.pop(_obj_key(end), None)

    def expect(self, end, name, ts, moving):
        self._running[_obj_key(end)] = {"end": end, "name": name, "start": ts.start,
                                        "syncs": [(d, [_match_count(d)]) for d in ts.syncs], "devs": [ts.switch(i)[1] for i in moving],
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
        now = _hidden(end)
        at = []
        for d, seen in r["syncs"]:  # a Sync Point that found nothing: None
            count = _match_count(d)
            at.append(_hidden_at(d, r["start"]) if count != seen[0] else None)
            seen[0] = count
        tries.append((at + [now[0]], now[1]) if arrived and now is not None else None)
        if len(tries) > 1 and None not in tries[-2:] and _agree(tries[-1], tries[-2]):
            r["found"][combo] = tries[-1][0]
            return True
        if len(tries) >= _MAX_TRIES or tries.count(None) >= _MAX_MISSED:
            r["found"].pop(combo, None)
            self._surface._log("ping: '%s' gives no steady result with its effects switched like this (%s)" % (
                r["name"], ", ".join("-" if t is None else str(t[0][-1]) for t in tries)))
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
            longest = max(h[-1] for h in found.values())
            shortest = min(h[-1] for h in found.values())
            now = _hidden(r["end"])
            if longest - shortest > _JITTER and (now is None or abs(now[0] - longest) > _JITTER) and not r["again"]:
                r["again"] = True
                r["tries"] = {}
                again.append(r["steps"][next(c for c, v in found.items() if v[-1] == longest)])
                continue
            del self._running[key]
            lid = _listener_id(r["end"])
            _forget_long(r["end"], longest)
            if longest > _most_hidden(r["end"]):
                continue  # not used unless the user confirms it (LONG), which measures the track again
            if longest - shortest <= _JITTER or now is None or abs(now[0] - longest) > _JITTER or lid <= 0:
                continue
            for i in range(len(r["syncs"])):  # one that couldn't always measure doesn't take part
                if any(h[i] is None for h in found.values()):
                    for h in found.values():
                        h[i] = 0
            most = next(h for _c, h in sorted(found.items()) if h[-1] == longest)
            if any(_holds(most, h) is None for h in found.values()):
                for h in found.values():  # not at the Sync Points then: the Chain End does it alone
                    h[:-1] = [0] * (len(h) - 1)
            self._load()[str(lid)] = {"devs": r["devs"], "manual": now[1],
                                      "table": [(list(c), h) for c, h in sorted(found.items())]}
            changed = True
            self._surface._log("ping: '%s' hides %s samples, depending on which effects are on" % (
                r["name"], " / ".join(str(h) for h in sorted(set(h[-1] for h in found.values())))))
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
        sig = tuple((n.key, tuple(_obj_key(d) for d in n.devs),
                     tuple((c["steps"], tuple(_obj_key(d) for d in c["devs"])) for c in n.plan["chains"]))
                    for n in model.nodes)
        if sig != self._sig:
            self.detach()
            self._sig = sig
            for n in model.nodes if saved else ():
                cls = n.plan["cls"]
                segments = [(cls["end"], cls["start"], n.devs, (), (), n.pingable)]
                for c in n.plan["chains"]:
                    c_cls = c["cls"]
                    path, racks = _chain_path(n.devs, c["steps"]) if c_cls["end"] is not None else ((), ())
                    segments.append((c_cls["end"], c_cls["start"], c["devs"], path, racks,
                                     c["pingable"] and c["channel"] > 0))
                for end, start, devs, path, racks, pingable in segments:
                    entry = saved.get(str(_listener_id(end))) if end is not None else None
                    if entry is None or start is None or not pingable:
                        continue
                    first, last = [next(i for i, d in enumerate(devs) if _same(d, x)) for x in (start, end)]
                    ts = TrackSpots(devs, first + 1, last, path, racks)
                    params = [ts.find_switch(k) for k in entry["devs"]]
                    if None in params:
                        continue  # the chain was changed: until the next PING ALL there's nothing to go by
                    if any(len(h) != len(ts.syncs) + 1 for _s, h in entry["table"]):
                        continue
                    self._watched.append((end, entry, params, ts.syncs))
                    for p in params:
                        try:
                            p.add_value_listener(self._on_switch)
                            self._listening.append((p, self._on_switch))
                        except Exception:
                            pass
        self.apply()
        busy = [d for w in self._watched for d in [w[0]] + w[3]]
        for n in model.nodes:  # nothing (any more) to make up for
            for d in n.listeners():
                if not any(_same(d, b) for b in busy):
                    self._hold(d, 0)

    @staticmethod
    def _hold(listener, samples, ahead=0):
        pm = _param_map(listener)
        _set_samples(pm.get("switchDelay"), samples, MAX_LONG_UNREPORTED)
        _set_samples(pm.get("heldAhead"), ahead, MAX_LONG_UNREPORTED)

    def _on_switch(self):
        self.apply()
        self._surface.schedule_message(1, self.apply)  # Live can refuse changes made inside a notification

    def apply(self):
        for end, entry, params, syncs in self._watched:
            holds = self._missing(end, entry, params)
            for d, h in zip(syncs, holds):
                self._hold(d, h)
            self._hold(end, holds[-1], sum(holds[:-1]))

    @staticmethod
    def _missing(end, entry, params):
        """What each Sync Point and the Chain End have to hold back now."""
        now = _hidden(end)
        most = max((h for _s, h in entry["table"]), key=lambda h: h[-1])
        nothing = [0] * len(most)
        # The chain's latency or its ping result has changed since: the table no longer belongs to it
        if now is None or now[1] != entry["manual"] or abs(now[0] - most[-1]) > _JITTER or (
                now[0] > _most_hidden(end)):
            return nothing
        states = [_get_param_norm(p) >= 0.5 for p in params]
        return next((_holds(most, h) or nothing for s, h in entry["table"] if list(s) == states), nothing)
