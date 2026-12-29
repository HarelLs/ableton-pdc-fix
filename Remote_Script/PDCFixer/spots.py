"""Where in the song to ping a track whose effects are automated (PING ALL).

A ping needs the chain to let sound through: behind a low-pass that automation has closed to 50 Hz there is
nothing left to measure. Live gives scripts no access to automation curves, but a stopped set follows them
wherever the playhead is, so the surface steps the playhead through the song and reads the parameters here.
"""
from __future__ import absolute_import, division, unicode_literals

import re

from .lom import _is_pdc_listener, _is_pdc_master, _rack_chains, _safe_str
from .params import _get_param_norm

SPOT_COUNT = 24          # playhead positions looked at, evenly spread over the song
SPOT_LOOK_TICKS = 1      # wait before reading the parameters at a position
SPOT_SETTLE_TICKS = 5    # wait after moving the playhead for a ping (delay lines and Live's own PDC settle)
_TOLERANCE = 0.15        # a spot this close to the best score is as good (about half an octave of cutoff)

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

    def __init__(self, devs):
        self.automated = False
        self._state = []    # Device On
        self._filters = []  # (frequency, type, on)
        self._levels = []
        self._collect(devs)
        self._rows = []     # one per looked-at position: (states, openness of the rest)

    def _collect(self, devs):
        for d in devs:
            if _is_pdc_listener(d) or _is_pdc_master(d):
                continue
            by_name = {}
            for p in _params(d):
                name = _safe_str(getattr(p, "name", "")).strip().lower()
                by_name.setdefault(name, p)
                self.automated = self.automated or _is_automated(p)
            for name, p in by_name.items():
                m = _FREQ_RE.match(name)
                if name == "device on":
                    self._state.append(p)
                elif name in _LEVEL_NAMES:
                    self._levels.append(p)
                elif m is not None:
                    pre, post = m.group(1) or "", m.group(2) or ""
                    kind = by_name.get(pre + "filter type" + post)
                    if kind is not None:
                        self._filters.append((p, kind, by_name.get(pre + "filter on" + post)))
            for ch in _rack_chains(d):  # a macro moves parameters inside the rack, so those count too
                self._collect(list(getattr(ch, "devices", []) or []))

    @property
    def searchable(self):
        return self.automated and bool(self._state or self._filters or self._levels)

    def look(self):
        """Reads the parameters at the playhead's current position."""
        states = tuple(_get_param_norm(p) >= 0.5 for p in self._state)
        score = 0.0
        for freq, kind, on in self._filters:
            side = _filter_side(kind)
            open_ = 1.0
            if side and (on is None or _get_param_norm(on) >= 0.5):
                v = _get_param_norm(freq)
                if v >= 0.0:
                    open_ = min(1.0, (v if side > 0 else 1.0 - v) / 0.85)  # the last octave or two don't matter
            score += _W_FILTER * open_
        for p in self._levels:
            v = _get_param_norm(p)
            score += _W_LEVEL * (min(1.0, v / 0.5) if v >= 0.0 else 1.0)
        self._rows.append((states, score))

    def scores(self):
        """One score per position. An effect that automation switches counts in the state it has for most of the
        song (on, if it's even): that is the state worth lining up."""
        n = len(self._rows)
        usual = [2 * sum(1 for r in self._rows if r[0][i]) >= n for i in range(len(self._state))]
        return [r[1] + _W_STATE * sum(1 for s, u in zip(r[0], usual) if s == u) for r in self._rows]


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
        for t in left:
            if fits[t][pos]:
                out[t] = pos
    return out
