from __future__ import absolute_import, division, unicode_literals

from .constants import POS_START, POS_SYNC
from .lom import (
    _dev_name, _device_latency, _find_instrument_index, _instrument_has_sound, _is_instrument_device,
    _is_pdc_listener, _is_pdc_master, _obj_key, _rack_chains, _safe_str, _same,
)
from .params import _listener_position
from .sidechain import _is_time_critical, _routes_out_of_live, _tc_info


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


def _segment_pingable(devs, cls):
    """True when `cls` has a Start in front of an End with no time-based effect between them."""
    if cls["start"] is None or cls["end"] is None:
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


def _ping_eligible(entry, devs, cls):
    """A ping measures only the devices between the Start and End listener. Return tracks (usually 100% wet)
    and segments containing a time-based effect can't be measured: their first output is an echo / reverb,
    not the latency. Devices before the Start (e.g. a Drum Rack with reverb pads) don't matter: their
    latency comes from Live."""
    return (not entry.get("isReturn")) and _segment_pingable(devs, cls)


def _classify_chain_listeners(devs, intended=None):
    """Start / Sync Points / End of a chain inside a rack. Unlike a track, a rack chain need not have an End:
    its Sync Points stay Sync Points when no End is there."""
    lst = [d for d in devs if _is_pdc_listener(d)]
    out = {"start": None, "end": None, "syncs": [], "all": lst}
    ends = []
    for d in lst:
        pos = intended.get(_obj_key(d)) if intended else None
        pos = _listener_position(d) if pos is None else pos
        if pos == POS_START and out["start"] is None:
            out["start"] = d
        elif pos in (POS_SYNC, POS_START):
            out["syncs"].append(d)
        else:
            ends.append(d)
    if ends:
        out["end"] = ends[-1]
        out["syncs"].extend(ends[:-1])
    return out


def _chain_path(devs, steps):
    """(((device idx, devices), (chain idx, chains), ...), [enclosing racks]) for SavedTrack.device / TrackSpots."""
    path, racks, cur = (), [], devs
    for rack_key, no in steps:
        ours = [d for d in cur if not _is_pdc_listener(d)]
        idx = next(i for i, d in enumerate(ours) if _obj_key(d) == rack_key)
        rack = ours[idx]
        chains = _rack_chains(rack)
        path += ((idx, len(ours)), (no, len(chains)))
        racks.append(rack)
        cur = list(getattr(chains[no], "devices", []) or [])
    return path, racks


def _chain_muted(devs, steps):
    """True when any chain along `steps` is muted (directly or via solo)."""
    cur = devs
    for rack_key, no in steps:
        rack = next((d for d in cur if _obj_key(d) == rack_key), None)
        chains = _rack_chains(rack) if rack is not None else []
        if no >= len(chains):
            return True
        ch = chains[no]
        if bool(getattr(ch, "mute", False)) or bool(getattr(ch, "muted_via_solo", False)):
            return True
        cur = list(getattr(ch, "devices", []) or [])
    return False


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


def _may_hide_latency(dev):
    cls = _safe_str(getattr(dev, "class_name", "")).lower()
    nm = _dev_name(dev).lower()
    return ("plugin" in cls or cls.startswith("mx") or cls in ("shifter", "proxyaudioeffectdevice")
            or "externalaudioeffect" in cls or "external audio effect" in nm
            or any(_may_hide_latency(d) for ch in _rack_chains(dev)
                   for d in list(getattr(ch, "devices", []) or []) if not _is_pdc_listener(d)))


def _critical_inside(rack, ext_keys, known, keyed_only, prefix=0, unsure=False):
    """[(latency in front of it, needs its own Sync Point, info)] of the time-critical devices in a rack."""
    out = []
    for ch in _rack_chains(rack):
        run, alone, listener = prefix, unsure, False
        for d in list(getattr(ch, "devices", []) or []):
            if _is_pdc_listener(d):
                listener = True
                continue
            if getattr(d, "can_have_chains", False):
                out += _critical_inside(d, ext_keys, known, keyed_only, run, alone)
            else:
                info = _tc_info(d, ext_keys, known)
                if _is_time_critical(d, info) and (info["sc"] or not keyed_only):
                    out.append((run, alone or listener, info))
            run += _device_latency(d)
            alone = alone or _may_hide_latency(d)
            listener = False
    return out


def _critical_here(devs, ext_keys, known, keyed_only=False):
    """[(device, info)] that want a Sync Point right in front of them in this very chain. A rack is one of them when
    one Sync Point in front of it serves everything inside; otherwise the ones inside get their own (and also when
    a plug-in in front of them may have latency that only a measurement right there finds). keyed_only: tempo-synced
    devices in an instrument rack play with the instrument and are left alone."""
    out = []
    for d in devs:
        if _is_pdc_listener(d):
            continue
        info = _tc_info(d, ext_keys, known)
        if not getattr(d, "can_have_chains", False):
            if _is_time_critical(d, info) and (info["sc"] or not keyed_only):
                out.append((d, info))
            continue
        if _is_instrument_device(d):
            continue  # nothing can be put in front of an instrument
        inside = _critical_inside(d, ext_keys, known, keyed_only)
        kinds = set((run, x["synced"] is None, tuple(sorted((_obj_key(src), tap) for src, tap, _p, _by in x["sc"])))
                    for run, _alone, x in inside)
        if len(kinds) == 1 and not any(alone for _run, alone, _x in inside):
            out.append((d, dict(info, synced=None) if keyed_only else info))
    return out


def _give_sync_points(devs, tcs, syncs):
    """(device key -> its Sync Point, Sync Points left over, devices without one)"""
    sync_keys = set(_obj_key(s) for s in syncs)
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
    remaining = [s for s in syncs if _obj_key(s) not in used]
    for d, _info in tcs:
        if _obj_key(d) not in assign and remaining:
            assign[_obj_key(d)] = remaining.pop(0)
    return assign, remaining, [d for d, _info in tcs if _obj_key(d) not in assign]


def _plan_chains(devs, tcs, ext_keys, known, tapped, intended=None, steps=(), keyed_only=False):
    """The chains inside the racks here that have listeners or need some: Start + End around post-instrument
    devices that can hide latency in a populated instrument or drum rack chain, Sync Points in front of what is
    time-critical there, and one at the end of a chain that a sidechain listens at (tapped)."""
    out = []
    served = set(_obj_key(d) for d, _info in tcs)
    for d in devs:
        if _is_pdc_listener(d) or not getattr(d, "can_have_chains", False):
            continue
        alone = keyed_only or _is_instrument_device(d)
        normal = set(_obj_key(c) for c in list(getattr(d, "chains", []) or []))
        for k, ch in enumerate(_rack_chains(d)):
            here = steps + ((_obj_key(d), k),)
            inner = list(getattr(ch, "devices", []) or [])
            cls = _classify_chain_listeners(inner, intended)
            non = [x for x in inner if not _is_pdc_listener(x)]
            inst_idx = _find_instrument_index(non) if _obj_key(ch) in normal else -1
            empty_inst = inst_idx >= 0 and not _instrument_has_sound(non[inst_idx])
            has_sound = inst_idx >= 0 and not empty_inst
            after = non[inst_idx + 1:] if has_sound else []
            want_ping = (bool(after) and any(_may_hide_latency(x) for x in after)
                         and not any(_is_time_based(x) for x in after))
            want = [] if (_obj_key(d) in served or empty_inst) else _critical_here(inner, ext_keys, known, alone)
            is_tapped = (here in tapped) and not empty_inst
            ours = cls["all"]
            if want or ours or is_tapped or want_ping:
                assign, spares, missing = _give_sync_points(inner, want, cls["syncs"])
                out.append({"chain": ch, "steps": here, "devs": inner, "cls": cls, "non": non, "tcs": want,
                            "assign": assign, "all": ours, "spares": spares, "missing": missing,
                            "tapped": is_tapped, "want_ping": want_ping,
                            "pingable": (_obj_key(ch) in normal) and not empty_inst and _segment_pingable(inner, cls),
                            "channel": 0})
            if _obj_key(d) in served:
                want = [(x, None) for x in inner]  # one Sync Point in front of it all: nothing in here needs its own
            if not empty_inst:
                out += _plan_chains(inner, want, ext_keys, known, tapped, intended, here, alone)
    return out


def _track_needs_end(entry, non, key_tracks, probe_keys=False):
    """Bare 0-effect audio tracks (and tracks with only an empty instrument) need no End unless they key a
    sidechain (or an unresolved hidden sidechain may need to probe them when READ .ALS is off or unsaved)."""
    if entry.get("isMaster") or entry.get("isReturn") or entry.get("isGroup"):
        return True
    real = [d for d in non if not _is_pdc_master(d)]
    if not real:
        return (_obj_key(entry["track"]) in key_tracks) or (probe_keys and not _routes_out_of_live(entry["track"]))
    inst_idx = _find_instrument_index(real)
    if inst_idx >= 0 and len(real) == 1 and not _instrument_has_sound(real[inst_idx]):
        return _obj_key(entry["track"]) in key_tracks
    return True


def _track_wants_start(entry, non):
    """A track-level Chain Start only measures post-instrument / audio-track effects (Master keeps its Start)."""
    if entry.get("isMaster"):
        return True
    real = [d for d in non if not _is_pdc_master(d)]
    inst_idx = _find_instrument_index(real)
    after = real[inst_idx + 1:] if inst_idx >= 0 else real
    return bool(after)


def _plan_track(devs, ext_keys, intended=None, known=None, tapped=()):
    known = {} if known is None else known
    cls = _classify_listeners(devs, intended)
    non = [d for d in devs if not _is_pdc_listener(d)]
    hidden = [name for d in non for name in _tc_info(d, ext_keys, known)["hidden"]]
    tcs = _critical_here(non, ext_keys, known)
    assign, remaining, missing = _give_sync_points(devs, tcs, cls["syncs"])
    return {
        "cls": cls,
        "non": non,
        "tcs": tcs,
        "assign": assign,
        "spares": remaining,
        "missing": missing,
        "hidden": hidden,
        "chains": _plan_chains(non, tcs, ext_keys, known, tapped, intended),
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


def _apply_order(song, container, desired):
    for i, d in enumerate(desired):
        cur = list(getattr(container, "devices", []))
        if i < len(cur) and _same(cur[i], d):
            continue
        try:
            song.move_device(d, container, i)
        except Exception:
            return False
    return True


def _layout_track(song, track, ext_keys=None, intended=None, known=None, tapped=()):
    """Moves this track's listeners to [Instrument][Start] ... [Sync][Device] ... [End], and those inside its racks
    in front of their devices or to the end of their chains."""
    try:
        devs = list(getattr(track, "devices", []))
        plan = _plan_track(devs, ext_keys or {}, intended, known, tapped)
        orders = [(track, devs, _desired_order(plan))] if plan["cls"]["all"] else []
        for c in plan["chains"]:
            if c["all"]:
                orders.append((c["chain"], c["devs"], _desired_order(c)))
        for container, now, desired in orders:
            if len(desired) == len(now) and not all(_same(a, b) for a, b in zip(desired, now)):
                _apply_order(song, container, desired)
    except Exception:
        pass


def _reposition_pdc_on_track(song, track):
    _layout_track(song, track, {})
