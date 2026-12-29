"""Where in the song to ping a track whose effects are automated (PING ALL).

A ping needs the chain to let sound through: behind a low-pass that automation has closed to 50 Hz there is
nothing left to measure. Live gives scripts no access to automation lines. The saved .als has them (setfile.py),
so the spot is looked up there; when the file doesn't match what's in Live, the surface steps the playhead through
the song instead (a stopped set follows its automation wherever the playhead is) and reads the parameters here.
"""
from __future__ import absolute_import, division, unicode_literals

import re

from .lom import _is_pdc_listener, _is_pdc_master, _rack_chains, _safe_str, _same
from .params import _get_param_norm
from .setfile import SetFileError

SPOT_COUNT = 24          # playhead positions looked at when stepping through the song
FILE_SPOT_COUNT = 600    # positions looked at in the saved set
FILE_READ_S = 0.04       # time per tick for reading it in Live's main thread
FILE_MAX_TICKS = 25      # a set that takes longer to read than stepping through the song isn't read
SPOT_LOOK_TICKS = 1      # wait before reading the parameters at a position
SPOT_SETTLE_TICKS = 5    # wait after moving the playhead for a ping (delay lines and Live's own PDC settle)
MAX_COMBOS = 4           # on/off combinations of its effects that a track is pinged in
_TOLERANCE = 0.15        # a spot this close to the best score is as good (about half an octave of cutoff)

_NEVER = -1e9
_W_STATE, _W_FILTER, _W_LEVEL = 4.0, 2.0, 1.0
_FREQ_RE = re.compile(r"^(\d+ )?(?:filter )?(?:frequency|freq|cutoff)( [ab])?$")
_LEVEL_NAMES = ("gain", "volume", "output", "output gain", "gainlow", "gainmid", "gainhi", "gainlo")


def _params(dev):
    try:
        return list(getattr(dev, "parameters", []) or [])
    except Exception:
        return []


def _is_automated(p):
    try:
        return int(getattr(p, "automation_state", 0) or 0) == 1  # 2 = overridden: doesn't follow the playhead
    except Exception:
        return False


def _text(p):
    try:
        return re.sub(r"[^a-z]", "", _safe_str(p.str_for_value(p.value)).lower())
    except Exception:
        return ""


def _filter_side(p):
    """+1: opens upwards (low-pass), -1: opens downwards (high-pass), 0: anything else or unknown."""
    t = _text(p) if p is not None else ""
    if t.startswith(("lowpass", "highcut")) or t == "lp":
        return 1
    if t.startswith(("highpass", "lowcut")) or t == "hp":
        return -1
    return 0


class TrackSpots(object):
    """The parameters between a track's Chain Start and Chain End that decide whether a ping gets through."""

    def __init__(self, devs, first=0, last=None, path=(), racks=()):
        """devs[first:last]: the devices between Chain Start and Chain End of the chain devs."""
        self.automated = any(_is_automated(p) for r in racks for p in _params(r))
        # Each with its place in the set last: (path for SavedTrack.device, class, name)
        self._state = []    # (Device On, place)
        self._filters = []  # (frequency, type, on, place)
        self._levels = []   # (level, place)
        self._collect(devs, devs[first:last], path)
        self.start = devs[first - 1] if first > 0 else None
        self.syncs = [d for d in devs[first:last] if _is_pdc_listener(d)]  # Sync Points: they measure as well
        self._rows = []     # one per looked-at position: (states, openness of the rest)

    def _collect(self, chain, devs, path):
        ours = [d for d in chain if not _is_pdc_listener(d)]
        for d in devs:
            if _is_pdc_listener(d) or _is_pdc_master(d):
                continue
            here = path + ((next(i for i, x in enumerate(ours) if _same(x, d)), len(ours)),)
            cls = _safe_str(getattr(d, "class_name", ""))
            by_name = {}
            for p in _params(d):
                name = _safe_str(getattr(p, "name", "")).strip().lower()
                by_name.setdefault(name, p)
                self.automated = self.automated or _is_automated(p)
            for name, p in by_name.items():
                m = _FREQ_RE.match(name)
                if name == "device on":
                    self._state.append((p, (here, cls, name)))
                elif name in _LEVEL_NAMES:
                    self._levels.append((p, (here, cls, name)))
                elif m is not None:
                    pre, post = m.group(1) or "", m.group(2) or ""
                    kind = by_name.get(pre + "filter type" + post)
                    if kind is not None:
                        self._filters.append((p, kind, by_name.get(pre + "filter on" + post), (here, cls, name)))
            chains = _rack_chains(d)
            for i, ch in enumerate(chains):  # a macro moves parameters inside the rack, so those count too
                inner = list(getattr(ch, "devices", []) or [])
                self._collect(inner, inner, here + ((i, len(chains)),))

    @property
    def searchable(self):
        return self.automated and bool(self._state or self._filters or self._levels)

    @staticmethod
    def _side(kind, on):
        return _filter_side(kind) if on is None or _get_param_norm(on) >= 0.5 else 0

    def most_closed(self):
        """Openness (0..1) of the most closed filter at the playhead."""
        return min([_open(_get_param_norm(f), self._side(kind, on)) for f, kind, on, _pl in self._filters] or [1.0])

    def reset(self):
        self._rows = []

    def look(self):
        """Reads the parameters at the playhead's current position."""
        states = tuple(_get_param_norm(p) >= 0.5 for p, _pl in self._state)
        score = 0.0
        for freq, kind, on, _pl in self._filters:
            score += _W_FILTER * _open(_get_param_norm(freq), self._side(kind, on))
        for p, _pl in self._levels:
            v = _get_param_norm(p)
            score += _W_LEVEL * (min(1.0, v / 0.5) if v >= 0.0 else 1.0)
        self._rows.append((states, score))

    def rows(self):
        """One (states, openness) per looked-at position."""
        return self._rows

    def switch(self, i):
        """(Device On parameter, a name for it that survives saving and reopening the set) of effect i."""
        p, (path, cls, _name) = self._state[i]
        return p, "%s:%s" % ("/".join("%d.%d" % step for step in path), cls)

    def find_switch(self, key):
        return next((p for i, (p, _pl) in enumerate(self._state) if self.switch(i)[1] == key), None)


def _open(v, side):
    if not side or v < 0.0:
        return 1.0
    return min(1.0, (v if side > 0 else 1.0 - v) / 0.85)  # the last octave or two don't matter


def ping_jobs(rows, usable, by_state):
    """What to ping on one track: (numbers of the effects that automation switches, [(their states, a score per
    position)]). Hidden latency can go away with the effect, so each combination that occurs in the song is one job.
    ([], [(None, scores)]) when nothing is switched, or by_state is False: then one ping has to do."""
    if by_state:
        seen = [r[0] for r, u in zip(rows, usable) if u]
        moving = [i for i in range(len(rows[0][0])) if len(set(s[i] for s in seen)) > 1]
        if moving:
            count = {}
            for s in seen:
                k = tuple(s[i] for i in moving)
                count[k] = count.get(k, 0) + 1
            combos = sorted(count, key=lambda k: (-count[k], k))[:MAX_COMBOS]
            most_on = max(count, key=lambda k: (sum(k), k))  # most likely the longest one
            if most_on not in combos:
                combos[-1] = most_on
            return moving, [(k, [r[1] if tuple(r[0][i] for i in moving) == k else _NEVER for r in rows])
                            for k in combos]
    return [], [(None, _scores(rows))]


def _scores(rows):
    """An effect that automation switches counts in the state it has for most of the song (on, if it's even):
    that is the state worth lining up."""
    n = len(rows)
    usual = [2 * sum(1 for r in rows if r[0][i]) >= n for i in range(len(rows[0][0]) if rows else 0)]
    return [r[1] + _W_STATE * sum(1 for s, u in zip(r[0], usual) if s == u) for r in rows]


class FileSpots(object):
    """The same as TrackSpots, from the automation lines in the saved set. Raises SetFileError when the file doesn't
    know one of the parameters that Live says are automated."""

    def __init__(self, ts, saved):
        self._ts = ts
        self._states, self._filters, self._levels = [], [], []  # (function of the beat, moves, ...)
        for p, (path, cls, _name) in ts._state:
            self._states.append(self._line(p, saved.switch(*saved.device(path, cls))))
        for p, kind, on, (path, cls, name) in ts._filters:
            self._filters.append(self._line(p, self._known(p, saved, saved.frequency, saved.device(path, cls), name))
                                 + (ts._side(kind, on),))
        for p, (path, cls, name) in ts._levels:
            self._levels.append(self._line(p, self._known(p, saved, saved.level, saved.device(path, cls), name)))

    @staticmethod
    def _known(p, saved, read, dev_racks, name):
        """A parameter this script can't find in the file is fine as long as nothing moves it."""
        try:
            return read(dev_racks[0], dev_racks[1], name)
        except SetFileError:
            if _is_automated(p) or saved.macros_move(dev_racks[1]):
                raise
            return None, False

    @staticmethod
    def _line(p, line):
        if _is_automated(p) and not line[1]:
            raise SetFileError("automation was added after the last save")
        return line

    def rows(self, beats):
        """One (states, openness) per beat."""
        total = [0.0] * len(beats)
        for (f, moves, side) in self._filters:
            for i, b in enumerate(beats) if moves else ():
                total[i] += _W_FILTER * _open(f(b), side)
        for f, moves in self._levels:
            for i, b in enumerate(beats) if moves else ():
                total[i] += _W_LEVEL * f(b)
        states = [[f(b) >= 0.5 for b in beats] if moves else [_get_param_norm(p) >= 0.5] * len(beats)
                  for (p, _pl), (f, moves) in zip(self._ts._state, self._states)]
        return [(tuple(s[i] for s in states), t) for i, t in enumerate(total)]

    def agrees(self, beat):
        """Do Live's own values at the playhead (which is at this beat) match the file?"""
        for (p, _pl), (f, moves) in zip(self._ts._state, self._states):
            if moves and (_get_param_norm(p) >= 0.5) != (f(beat) >= 0.5):
                return False
        for (p, _k, _o, _pl), (f, moves, _s) in zip(self._ts._filters, self._filters):
            if moves and abs(_get_param_norm(p) - f(beat)) > 0.03:
                return False
        return True


def positions(last_beat, count=SPOT_COUNT):
    """Evenly spread, in the middle of each step: automation likes to jump exactly on a bar line."""
    if not last_beat or last_beat <= 0.0:
        return []
    return [last_beat * (i + 0.5) / count for i in range(count)]


def choose(scores, usable):
    """Picks a position for every track with as few different positions as possible.
    scores: per track, a score for each position (0 = where the playhead was). usable: per position.
    Returns one position index per track; 0 (don't move) whenever that is about as good as the best one."""
    fits = []
    for sc in scores:
        best = max([s for s, u in zip(sc, usable) if u] or [sc[0]])
        fits.append([u and s >= best - _TOLERANCE for s, u in zip(sc, usable)])
    out = [0 if (not any(f) or f[0]) else None for f in fits]
    while None in out:
        left = [t for t, o in enumerate(out) if o is None]
        pos = max(range(1, len(usable)),
                  key=lambda i: (sum(1 for t in left if fits[t][i]), sum(scores[t][i] for t in left if fits[t][i])))
        group = [t for t in left if fits[t][pos]]
        lo = hi = pos  # the middle of the open stretch, not its edge
        while lo > 1 and all(fits[t][lo - 1] for t in group):
            lo -= 1
        while hi + 1 < len(usable) and all(fits[t][hi + 1] for t in group):
            hi += 1
        for t in group:
            out[t] = (lo + hi) // 2
    return out
