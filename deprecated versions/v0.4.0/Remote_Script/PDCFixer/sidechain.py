from __future__ import absolute_import, division, unicode_literals

import itertools

from .lom import (
    _dev_name, _device_latency, _is_instrument_device, _is_pdc_listener, _is_pdc_master,
    _obj_key, _rack_chains, _safe_str, _same,
)
from .params import _get_param_norm


# -----------------------------------------------------------------------------
# Time-critical device detection (sidechain users and tempo/transport-synced duckers)
# -----------------------------------------------------------------------------

# Plug-ins that follow Live's song position (LFO/shape duckers, gates, stutters). Live hands them a
# position that ignores the latency before them -> they run early. Fixed exactly by SNAP TO BAR.
_SYNCED_DUCKER_KEYWORDS = (
    "lfotool", "lfo tool", "shaperbox", "volumeshaper", "filtershaper", "kickstart", "pancake",
    "midishaper", "timestop", "halftime", "gross beat", "grossbeat", "trancegate", "trance gate",
    "duck", "sidechain", "tremolator",
)


# Plug-ins whose audio sidechain is configured inside Live's plug-in sidechain panel, which the
# LOM does not expose. They are aligned exactly when the key track's Audio To targets the plug-in.
_HIDDEN_KEY_SC_KEYWORDS = (
    "trackspacer", "pro-c", "pro-mb", "compactor", "smart:comp", "smartcomp", "pro-g", "dynamic eq",
)


def _device_names_lower(dev):
    return " ".join([
        _safe_str(getattr(dev, "name", "")),
        _safe_str(getattr(dev, "class_display_name", "")),
        _safe_str(getattr(dev, "class_name", "")),
    ]).lower()


def _find_param(dev, *needles):
    try:
        for p in list(getattr(dev, "parameters", []) or []):
            pn = _safe_str(getattr(p, "name", "")).strip().lower()
            if pn in needles:
                return p
    except Exception:
        pass
    return None


def _sidechain_enabled(dev):
    p = _find_param(dev, "s/c on", "sidechain on", "sidechain")
    if p is None:
        return True
    return _get_param_norm(p) >= 0.5


def _routing_source(routing_type, routing_channel):
    try:
        if routing_type is None:
            return None
        src = getattr(routing_type, "attached_object", None)
        if src is None:
            return None
        tap = _safe_str(getattr(routing_channel, "display_name", "")) if routing_channel is not None else ""
        return (src, tap or "Post FX")
    except Exception:
        return None


def _sidechain_sources(dev):
    """(source_track, tap_display_name) for every sidechain key the LOM exposes on this device."""
    out = []
    if _is_pdc_listener(dev) or _is_pdc_master(dev):
        return out
    try:
        if hasattr(dev, "input_routing_type") and _sidechain_enabled(dev):
            src = _routing_source(getattr(dev, "input_routing_type", None),
                                  getattr(dev, "input_routing_channel", None))
            if src is not None:
                out.append(src)
    except Exception:
        pass
    try:
        for io in list(getattr(dev, "audio_inputs", []) or []):
            src = _routing_source(getattr(io, "routing_type", None), getattr(io, "routing_channel", None))
            if src is not None:
                out.append(src)
    except Exception:
        pass
    return out


def _is_synced_ducker(dev):
    try:
        if _is_pdc_listener(dev) or _is_pdc_master(dev):
            return False
        names = _device_names_lower(dev)
        for kw in _SYNCED_DUCKER_KEYWORDS:
            if kw in names:
                return True
        cls = _safe_str(getattr(dev, "class_name", "")).lower()
        if cls.startswith("autopan") or cls.startswith("autofilter"):
            synced = False
            amount = False
            for p in list(getattr(dev, "parameters", []) or []):
                pn = _safe_str(getattr(p, "name", "")).strip().lower()
                if "sync" in pn and "rate" not in pn and _get_param_norm(p) >= 0.5:
                    synced = True
                elif "amount" in pn and _get_param_norm(p) > 0.0:
                    amount = True
            return synced and amount
    except Exception:
        pass
    return False


def _is_hidden_key_sidechain(dev):
    names = _device_names_lower(dev)
    for kw in _HIDDEN_KEY_SC_KEYWORDS:
        if kw in names:
            return True
    return False


def _tc_info(dev, ext_keys):
    """Time-critical info for one top-level device:
    sc: [(source_track, tap, prefix_latency_inside_device)], synced: prefix or None, hidden: [names]."""
    info = {"sc": [], "synced": None, "hidden": []}
    if _is_pdc_listener(dev) or _is_pdc_master(dev):
        return info
    for src, tap in _sidechain_sources(dev) + list(ext_keys.get(_obj_key(dev), [])):
        info["sc"].append((src, tap, 0))
    if _is_synced_ducker(dev):
        info["synced"] = 0
    if getattr(dev, "can_have_chains", False):
        for ch in _rack_chains(dev):
            prefix = 0
            for d in list(getattr(ch, "devices", []) or []):
                sub = _tc_info(d, ext_keys)
                for src, tap, p in sub["sc"]:
                    info["sc"].append((src, tap, prefix + p))
                if sub["synced"] is not None:
                    sp = prefix + sub["synced"]
                    info["synced"] = sp if info["synced"] is None else min(info["synced"], sp)
                info["hidden"].extend(sub["hidden"])
                prefix += _device_latency(d)
    elif (not info["sc"]) and info["synced"] is None:
        # Glue Compressor / Gate / Multiband Dynamics / Auto Filter have a sidechain but no LOM routing
        sc_param = None if hasattr(dev, "input_routing_type") else _find_param(dev, "s/c on")
        if _is_hidden_key_sidechain(dev) or (sc_param is not None and _get_param_norm(sc_param) >= 0.5):
            info["hidden"].append(_dev_name(dev))
    return info


def _is_time_critical(dev, info):
    if _is_instrument_device(dev):
        return False  # a listener can never sit in front of an instrument
    return bool(info["sc"]) or info["synced"] is not None


# -----------------------------------------------------------------------------
# Sidechain probe (keys picked in Live's plug-in sidechain panel are hidden from the API)
# -----------------------------------------------------------------------------

def _comb(n, k):
    if k < 0 or k > n:
        return 0
    r = 1
    for i in range(1, k + 1):
        r = r * (n - k + i) // i
    return r


def _probe_codes(n):
    """(rounds, weight, codes) for n key tracks. All keys burst at once; key i bursts in the rounds of
    codes[i]. One-hot when that needs no more rounds, else every w-of-L pattern (w = L // 2): equal weight
    makes a chain that reacts to two keys (or to noise) stand out instead of decoding to a wrong key."""
    if n <= 0:
        return 0, 1, []
    rounds = 1
    while _comb(rounds, rounds // 2) < n:
        rounds += 1
    if n <= rounds:
        return n, 1, [1 << i for i in range(n)]
    weight = rounds // 2
    codes = []
    for combo in itertools.combinations(range(rounds), weight):
        codes.append(sum(1 << b for b in combo))
        if len(codes) == n:
            break
    return rounds, weight, codes


def _probe_decode(obs, rounds, weight, codes, exclude=()):
    """(key indices, problem) from the rounds a chain reacted in. problem: None (clean), 'unstable' (it also
    reacted in the silent control round) or 'ambiguous' (not exactly one code: several keys, or a missed /
    extra reaction - the candidates are then re-tested one at a time)."""
    if obs & (1 << rounds):
        return [], "unstable"
    obs &= (1 << rounds) - 1
    if obs == 0:
        return [], None
    inside = [i for i, c in enumerate(codes) if i not in exclude and (c & ~obs) == 0]
    if weight == 1:
        return inside, None
    exact = [i for i in inside if codes[i] == obs]
    if bin(obs).count("1") == weight and len(exact) == 1:
        return exact, None
    covering = [i for i, c in enumerate(codes) if i not in exclude and (obs & ~c) == 0]
    return sorted(set(inside) | set(covering)), "ambiguous"


def _routes_out_of_live(track):
    """True when a track's output leaves Live directly (Ext. Out), so a probe burst there would be heard."""
    try:
        ort = getattr(track, "output_routing_type", None)
        if ort is None:
            return False
        if "external" in _safe_str(getattr(ort, "category", "")).lower():
            return True
        return _safe_str(getattr(ort, "display_name", "")).strip().lower().startswith("ext")
    except Exception:
        return True


def _is_instrument_like(dev):
    try:
        return int(getattr(dev, "type", 2)) == 1
    except Exception:
        return False


def _probe_hidden_devices(devs, cls, ext_keys):
    """Devices between the Start and End whose sidechain key Live's API can't show: plug-ins (and Glue /
    Gate / Multiband / Auto Filter with S/C on) with no LOM routing and no Audio To key."""
    out = []
    started = False
    for d in devs:
        if _is_pdc_listener(d):
            if _same(d, cls["end"]):
                break
            if _same(d, cls["start"]):
                started = True
            continue
        if not started or _is_pdc_master(d) or _is_instrument_like(d):
            continue
        if _sidechain_sources(d) or _obj_key(d) in ext_keys:
            continue
        is_plugin = "plugin" in _safe_str(getattr(d, "class_name", "")).lower()
        if is_plugin or _tc_info(d, {})["hidden"]:
            out.append(d)
    return out


def _probe_pick_device(devs):
    """The probe tells which track keys a chain, not which device: prefer a known sidechain plug-in."""
    named = [d for d in devs if _is_hidden_key_sidechain(d)]
    return (named or devs)[0], len(devs) > 1


def _collect_ext_keys(tracks):
    """Keys routed the 'legacy' way: source track Audio To -> <track> | <device sidechain input>."""
    res = {}
    for t in tracks:
        try:
            ort = getattr(t, "output_routing_type", None)
            dst = getattr(ort, "attached_object", None) if ort is not None else None
            if dst is None or _same(dst, t):
                continue
            och = _safe_str(getattr(getattr(t, "output_routing_channel", None), "display_name", "")).strip().lower()
            if not och or och in ("track in", "master"):
                continue
            for d in list(getattr(dst, "devices", []) or []):
                nm = _dev_name(d).lower()
                if nm and (not _is_pdc_listener(d)) and nm in och:
                    res.setdefault(_obj_key(d), []).append((t, "Post Mixer"))
                    break
        except Exception:
            pass
    return res
