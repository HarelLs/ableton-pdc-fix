from __future__ import absolute_import, division, unicode_literals

from .constants import POS_START, POS_SYNC
from .lom import (
    _dev_name, _find_instrument_index, _is_pdc_listener, _obj_key, _rack_chains, _safe_str,
    _same,
)
from .params import _listener_position
from .sidechain import _is_time_critical, _tc_info


# -----------------------------------------------------------------------------
# Per-track listener classification + layout
# -----------------------------------------------------------------------------

# Time-based effects: an impulse ping through them measures an echo / pre-delay, not latency (in Live a
# Delay return "measured" 11025 smp). Tracks containing one keep Live's own latency figures.
_TIME_BASED_CLASSES = ("Delay", "Echo", "FilterDelay", "GrainDelay", "PingPongDelay", "CrossDelay", "SimpleDelay",
                       "Reverb", "Hybrid", "HybridReverb", "BeatRepeat", "SpectralTime", "Looper", "AlignDelay")


_TIME_BASED_KEYWORDS = ("delay", "echo", "reverb", "verb", "convol", "looper", "beat repeat", "grain",
                        "spectral time", "shimmer", "pro-r", "blackhole", "supermassive", "raum", "replika",
                        "timeless", "portal", "valhalla", "lexicon", "emt 140", "emt140", "emt 250", "emt250",
                        "seventh heaven", "crystalline", "space designer", " plate", "chamber", " spring")


def _is_time_based(dev):
    if _is_pdc_listener(dev):
        return False
    cls = _safe_str(getattr(dev, "class_name", ""))
    if cls in _TIME_BASED_CLASSES:
        return True
    names = (" " + _dev_name(dev) + " " + _safe_str(getattr(dev, "class_display_name", ""))).lower()
    if any(k in names for k in _TIME_BASED_KEYWORDS):
        return True
    for ch in _rack_chains(dev):
        if any(_is_time_based(d) for d in list(getattr(ch, "devices", []) or [])):
            return True
    return False


def _ping_eligible(entry, devs, cls):
    """A ping measures only the devices between the Start and End listener. Return tracks (usually 100% wet)
    and segments containing a time-based effect can't be measured: their first output is an echo / reverb,
    not the latency. Devices before the Start (e.g. a Drum Rack with reverb pads) don't matter: their
    latency comes from Live."""
    if entry.get("isReturn") or cls["start"] is None or cls["end"] is None:
        return False
    i_start = i_end = -1
    for i, d in enumerate(devs):
        if _same(d, cls["start"]):
            i_start = i
        elif _same(d, cls["end"]):
            i_end = i
    if i_start < 0 or i_end <= i_start:
        return False
    return not any(_is_time_based(d) for d in devs[i_start + 1:i_end])


def _classify_listeners(devs, intended=None):
    """Start / Sync Points / End of a chain. `intended` (listener key -> POS_*) is the Remote Script's own
    record for this session and wins over the plug-in's Position parameter: Live resets a freshly created
    plug-in's parameters to their defaults once, on the next change to the same track, so the parameter of
    a just-inserted listener cannot be trusted yet."""
    lst = [d for d in devs if _is_pdc_listener(d)]
    out = {"start": None, "end": None, "syncs": [], "all": lst}
    if not lst:
        return out
    positions = []
    for d in lst:
        pos = intended.get(_obj_key(d)) if intended else None
        positions.append(pos if pos is not None else _listener_position(d))
    explicit = any(p in (POS_START, POS_SYNC) for p in positions)
    if explicit:
        ends = []
        for d, p in zip(lst, positions):
            if p == POS_START and out["start"] is None:
                out["start"] = d
            elif p == POS_SYNC or p == POS_START:
                out["syncs"].append(d)
            else:
                ends.append(d)
        if ends:
            out["end"] = ends[-1]
            out["syncs"].extend(ends[:-1])
        elif out["syncs"]:
            out["end"] = out["syncs"].pop()
        else:
            out["end"], out["start"] = out["start"], None
    else:
        # Legacy (<= v0.2.2) layout: [Start] ... [End]
        out["end"] = lst[-1]
        if len(lst) >= 2:
            out["start"] = lst[0]
            out["syncs"] = lst[1:-1]
    return out


def _plan_track(devs, ext_keys, intended=None):
    cls = _classify_listeners(devs, intended)
    non = [d for d in devs if not _is_pdc_listener(d)]
    tcs = []
    hidden = []
    for d in non:
        info = _tc_info(d, ext_keys)
        hidden.extend(info["hidden"])
        if _is_time_critical(d, info):
            tcs.append((d, info))

    sync_keys = set(_obj_key(s) for s in cls["syncs"])
    assign = {}
    used = set()
    for d, _info in tcs:
        idx = -1
        for j, x in enumerate(devs):
            if _same(x, d):
                idx = j
                break
        if idx > 0:
            prev = devs[idx - 1]
            pk = _obj_key(prev)
            if pk in sync_keys and pk not in used:
                assign[_obj_key(d)] = prev
                used.add(pk)
    remaining = [s for s in cls["syncs"] if _obj_key(s) not in used]
    for d, _info in tcs:
        if _obj_key(d) not in assign and remaining:
            assign[_obj_key(d)] = remaining.pop(0)
    missing = [d for d, _info in tcs if _obj_key(d) not in assign]
    return {
        "cls": cls,
        "non": non,
        "tcs": tcs,
        "assign": assign,
        "spares": remaining,
        "missing": missing,
        "hidden": hidden,
    }


def _desired_order(plan):
    cls = plan["cls"]
    non = plan["non"]
    start = cls["start"]
    end = cls["end"]
    inst_idx = _find_instrument_index(non)
    start_at = inst_idx + 1 if inst_idx >= 0 else 0
    desired = []
    for i, d in enumerate(non):
        if start is not None and i == start_at:
            desired.append(start)
        s = plan["assign"].get(_obj_key(d))
        if s is not None:
            desired.append(s)
        desired.append(d)
    if start is not None and start_at >= len(non):
        desired.append(start)
    desired.extend(plan["spares"])
    if end is not None:
        desired.append(end)
    return desired


def _apply_order(song, track, desired):
    for i, d in enumerate(desired):
        cur = list(getattr(track, "devices", []))
        if i < len(cur) and _same(cur[i], d):
            continue
        try:
            song.move_device(d, track, i)
        except Exception:
            return False
    return True


def _layout_track(song, track, ext_keys=None, intended=None):
    """Moves this track's listeners to [Instrument][Start] ... [Sync][Device] ... [End]."""
    try:
        devs = list(getattr(track, "devices", []))
        if not any(_is_pdc_listener(d) for d in devs):
            return
        plan = _plan_track(devs, ext_keys or {}, intended)
        desired = _desired_order(plan)
        if len(desired) != len(devs):
            return
        if all(_same(a, b) for a, b in zip(desired, devs)):
            return
        _apply_order(song, track, desired)
    except Exception:
        pass


def _reposition_pdc_on_track(song, track):
    _layout_track(song, track, {})
