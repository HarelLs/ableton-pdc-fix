"""Reads automation lines from the saved .als, so PING ALL knows where a filter is open without moving the
playhead around. Strictly read-only.

The file holds what was last saved, which may not be what is in Live now. So anything that doesn't match Live's
object model raises SetFileError here, and the surface compares the values at the playhead (before) and at the
chosen spot (after jumping there); if one is off, it steps through the song instead (spots.py).
"""
from __future__ import absolute_import, division, unicode_literals

import bisect
import gzip
import math
import re
import time

from .constants import LISTENER_NAME

_CHUNK = 1 << 19
_SKIP = (b"MainSequencer", b"FreezeSequencer")  # clips: most of a big set, and none of the automation we need
_MACRO_CHANNEL = 16


class SetFileError(Exception):
    pass


class SetReader(object):
    """Loads the file in slices that fit in Live's main thread: call step() until it returns True."""

    def __init__(self, path):
        import xml.etree.ElementTree as ET
        self._file = gzip.open(path, "rb")
        self._parser = ET.XMLParser()
        self._buf = b""
        self._skip = None
        self._root = None

    def close(self):
        if self._file is not None:
            self._file.close()
            self._file = None

    def step(self, budget_s):
        end = time.time() + budget_s
        while self._file is not None:
            data = self._file.read(_CHUNK)
            for part in self._without_clips(data):
                self._parser.feed(part)
            if not data:
                self._root = self._parser.close()
                self.close()
            elif time.time() >= end:
                return False
        return True

    def _without_clips(self, data):
        buf, self._buf = self._buf + data, b""
        out = []
        while buf:
            if self._skip is not None:
                i = buf.find(self._skip)
                if i < 0:
                    self._buf = buf[-(len(self._skip) - 1):] if data else b""
                    break
                buf = buf[i + len(self._skip):]
                self._skip = None
                continue
            hits = [(i, t) for i, t in ((buf.find(b"<" + t + b">"), t) for t in _SKIP) if i >= 0]
            if hits:
                i, tag = min(hits)
                out.append(buf[:i])
                buf = buf[i + len(tag) + 2:]
                self._skip = b"</" + tag + b">"
                continue
            keep = 0
            if data:  # the start of a tag may be split between two chunks
                i = buf.rfind(b"<", max(0, len(buf) - 24))
                keep = len(buf) - i if i >= 0 else 0
            out.append(buf[:len(buf) - keep])
            self._buf = buf[len(buf) - keep:]
            break
        return [p for p in out if p]

    def track(self, kind, index, count):
        """kind: 'track', 'return' or 'master'; count: how many of these Live has now."""
        live_set = self._root.find("LiveSet") if self._root is not None else None
        if live_set is None:
            raise SetFileError("not a Live set")
        if kind == "master":
            el = live_set.find("MainTrack")
            found = [el if el is not None else live_set.find("MasterTrack")]
        else:
            tracks = live_set.find("Tracks")
            found = [t for t in (tracks if tracks is not None else []) if (t.tag == "ReturnTrack") == (kind == "return")]
        if len(found) != count or found[index] is None:
            raise SetFileError("the saved set has other tracks")
        return SavedTrack(found[index])

    def sends_pre(self):
        """Per return track: True when the sends to it are pre-fader."""
        el = self._root.find("LiveSet/SendsPre")
        return [b.get("Value") == "true" for b in (el if el is not None else [])]


def _num(text):
    if text in ("true", "false"):
        return 1.0 if text == "true" else 0.0
    return float(text)


def _child_value(el, path, default=None):
    c = el.find(path) if el is not None else None
    return default if c is None else c.get("Value", default)


def _bezier(x, x1, y1, x2, y2):
    """Height of Live's automation curve at x (0..1); control points as Live stores them."""
    lo, hi = 0.0, 1.0
    for _ in range(20):
        u = 0.5 * (lo + hi)
        if 3 * u * (1 - u) ** 2 * x1 + 3 * u * u * (1 - u) * x2 + u ** 3 < x:
            lo = u
        else:
            hi = u
    return 3 * u * (1 - u) ** 2 * y1 + 3 * u * u * (1 - u) * y2 + u ** 3


class _Line(object):
    """One automation line."""

    def __init__(self, events):
        self.points = []
        for e in events:
            c = [e.get(k) for k in ("CurveControl1X", "CurveControl1Y", "CurveControl2X", "CurveControl2Y")]
            self.points.append((float(e.get("Time")), _num(e.get("Value")), e.tag == "FloatEvent",
                                [float(v) for v in c] if None not in c else None))
        self.times = [p[0] for p in self.points]

    def __call__(self, beat):
        i = bisect.bisect_right(self.times, beat) - 1
        if i < 0:
            return self.points[0][1]
        t, v, ramps, curve = self.points[i]
        if i + 1 == len(self.points) or not ramps:
            return v
        t2, v2 = self.points[i + 1][:2]
        x = (beat - t) / (t2 - t) if t2 > t else 1.0
        return v + (v2 - v) * (_bezier(x, *curve) if curve else x)


class SavedTrack(object):
    def __init__(self, el):
        self._el = el
        self._lines = {}
        for env in el.findall("AutomationEnvelopes/Envelopes/AutomationEnvelope"):
            events = env.find("Automation/Events")
            if events is not None and len(events):
                self._lines[_child_value(env, "EnvelopeTarget/PointeeId")] = _Line(events)

    @property
    def track_id(self):
        return self._el.get("Id")

    def delay(self):
        """(Track Delay, True if in samples, else in ms)"""
        return (_num(_child_value(self._el, "TrackDelay/Value", "0")),
                _child_value(self._el, "TrackDelay/IsValueSampleBased") == "true")

    def sends(self):
        """Per send: is it enabled? Live plays nothing through the others, wherever their knob is. Those between return
        tracks aren't until "Enable Send" is chosen."""
        return [_child_value(s, "EnabledByUser", "true") == "true"
                for s in self._el.findall("DeviceChain/Mixer/Sends/TrackSendHolder")]

    @staticmethod
    def sidechain(dev):
        """(routing target, "" when switched off) of a device's sidechain input; None when it has none."""
        sc = dev.find("SideChain")
        target = _child_value(sc, "RoutedInput/Routable/Target")
        if target is None:
            return None
        return ("" if _child_value(sc, "OnOff/Manual", "true") == "false" else target,)

    def chain_place(self, steps):
        """Live names a chain by Ids, [(device, "B" or "R" for a return chain, chain), ...] from the outside in.
        Returns [(device number, devices, chain number, chains)] without PDCFixer Listeners."""
        devs = self._el.find("DeviceChain/DeviceChain/Devices")
        out = []
        for step in steps:
            here = [d for d in (devs if devs is not None else []) if not self._is_ours(d)]
            dev = next((d for d in here if step is not None and d.get("Id") == step[0]), None)
            if dev is None:
                raise SetFileError("a sidechain comes from a device that isn't there")
            chains = [(k, b) for k in ("Branches", "ReturnBranches") for b in (dev.find(k) if dev.find(k) is not None else [])]
            at = next((i for i, (k, b) in enumerate(chains)
                       if b.get("Id") == step[2] and (k == "Branches") == (step[1] == "B")), None)
            if at is None:
                raise SetFileError("a sidechain comes from a chain that isn't there")
            out.append((here.index(dev), len(here), at, len(chains)))
            devs = chains[at][1].find("DeviceChain/*/Devices")
        return out

    @staticmethod
    def _is_ours(dev):
        return any(n.get("Value") == LISTENER_NAME for n in dev.findall("PluginDesc/Vst3PluginInfo/Name"))

    def device(self, path, class_name):
        """path: ((device index, devices in the chain), (chain index, chains), (device index, ...), ...), without
        PDCFixer Listeners. Returns (device element, racks around it)."""
        devs = self._el.find("DeviceChain/DeviceChain/Devices")
        racks = []
        el = None
        for depth, (i, n) in enumerate(path):
            if depth % 2 == 0:
                here = [d for d in (devs if devs is not None else []) if not self._is_ours(d)]
            else:
                racks.append(el)
                here = [b for k in ("Branches", "ReturnBranches") for b in (el.find(k) if el.find(k) is not None else [])]
            if len(here) != n:
                raise SetFileError("the saved set has other devices")
            el = here[i]
            if depth % 2:
                devs = el.find("DeviceChain/*/Devices")
        if el.tag.lower() != class_name.lower():
            raise SetFileError("the saved set has other devices")
        return el, racks

    def value(self, param, racks, log=False):
        """(function of the beat, is it automated) for a parameter element, following rack macros."""
        manual = _num(_child_value(param, "Manual"))
        key = param.find("KeyMidi")
        if key is not None and racks and _child_value(key, "Channel") == str(_MACRO_CHANNEL) \
                and _child_value(key, "IsNote") == "false":
            macro = racks[-1].find("MacroControls.%s" % _child_value(key, "NoteOrController"))
            if macro is None:
                raise SetFileError("a macro is missing")
            f, moves = self.value(macro, racks[:-1])
            if not moves:
                return (lambda _beat: manual), False
            switch = param.find("MidiCCOnOffThresholds")
            if switch is not None:
                lo, hi = float(_child_value(switch, "Min")), float(_child_value(switch, "Max"))
                return (lambda beat: 1.0 if min(lo, hi) <= f(beat) <= max(lo, hi) else 0.0), True
            rng = param.find("MidiControllerRange")
            if rng is None:
                raise SetFileError("a macro has no range")
            lo, hi = float(_child_value(rng, "Min")), float(_child_value(rng, "Max"))
            if log and lo > 0.0 and hi > 0.0:
                return (lambda beat: lo * (hi / lo) ** (f(beat) / 127.0)), True
            return (lambda beat: lo + (hi - lo) * f(beat) / 127.0), True
        target = param.find("AutomationTarget")
        line = self._lines.get(target.get("Id")) if target is not None else None
        if line is None:
            return (lambda _beat: manual), False
        return line, True

    def macros_move(self, racks):
        return any(p.tag.startswith("MacroControls.") and self.value(p, racks[:i])[1]
                   for i, r in enumerate(racks) for p in r)

    # ---- which element is which parameter of Live's object model ------------------------
    _FREQ = {"autofilter": ("Cutoff", 20.0, 135.0, False), "autofilter2": ("Filter_Frequency", 20.0, 20000.0, True)}
    _KIND = {"autofilter": "FilterType", "autofilter2": "Filter_Type"}
    _LEVEL = {("filtereq3", "gainlo"): "GainLo", ("filtereq3", "gainlow"): "GainLo", ("filtereq3", "gainmid"): "GainMid",
              ("filtereq3", "gainhi"): "GainHi", ("stereogain", "gain"): "Gain", ("autofilter2", "output"): "Output"}

    @staticmethod
    def _need(el):
        if el is None:
            raise SetFileError("a parameter isn't known")
        return el

    def switch(self, dev, racks):
        return self.value(self._need(dev.find("On")), racks)

    def frequency(self, dev, racks, lom_name):
        """The filter's frequency as Live's object model scales it (0..1). Its type and on switch must stand still."""
        cls = dev.tag.lower()
        band = re.match(r"^(\d+) .* ([ab])$", lom_name)
        if cls == "eq8" and band:
            p = self._need(dev.find("Bands.%d/Parameter%s" % (int(band.group(1)) - 1, band.group(2).upper())))
            (tag, lo, hi, log), still = ("Freq", 10.0, 22000.0, True), [p.find("Mode"), p.find("IsOn")]
        elif cls in self._FREQ:
            p, (tag, lo, hi, log), still = dev, self._FREQ[cls], [dev.find(self._KIND[cls])]
        else:
            raise SetFileError("a filter isn't known")
        if any(self.value(self._need(s), racks)[1] for s in still):
            raise SetFileError("a filter's type is automated")
        f, moves = self.value(self._need(p.find(tag)), racks, log)

        def norm(beat):
            v = min(hi, max(lo, f(beat)))
            return math.log(v / lo) / math.log(hi / lo) if log else (v - lo) / (hi - lo)
        return norm, moves

    def level(self, dev, racks, lom_name):
        """How open a level is, 0..1."""
        tag = self._LEVEL.get((dev.tag.lower(), lom_name))
        if tag is not None:
            f, moves = self.value(self._need(dev.find(tag)), racks)
            return (lambda beat: max(0.0, min(1.0, f(beat)))), moves  # linear gain: 0 dB and up is open
        for p in dev.findall("ParameterList/PluginFloatParameter"):
            if (_child_value(p, "ParameterName") or "").strip().lower() == lom_name:
                f, moves = self.value(self._need(p.find("ParameterValue")), racks)
                return (lambda beat: max(0.0, min(1.0, f(beat) / 0.5))), moves
        raise SetFileError("a level isn't known")

    def plugin_switch(self, plugin_name, param_name):
        """A 0/1 parameter of a plug-in on this track (PDCFixer Control's Bypass), or None."""
        for dev in self._el.findall("DeviceChain/DeviceChain/Devices/PluginDevice"):
            if any(n.get("Value") == plugin_name for n in dev.findall("PluginDesc/Vst3PluginInfo/Name")):
                for p in dev.findall("ParameterList/PluginFloatParameter"):
                    if _child_value(p, "ParameterName") == param_name:
                        return self.value(self._need(p.find("ParameterValue")), [])[0]
        return None
