from __future__ import absolute_import, division, unicode_literals

import itertools
import re
from fractions import Fraction

from .constants import LISTENER_NAME
from .lom import (
    _dev_name, _device_latency, _is_instrument_device, _is_pdc_listener, _is_pdc_master,
    _obj_key, _rack_chains, _safe_str, _same,
)
from .params import _get_param_norm


# -----------------------------------------------------------------------------
# Time-critical device detection (sidechain users and tempo/transport-synced duckers)
# -----------------------------------------------------------------------------

# Plug-ins that follow Live's song position (LFO/shape duckers, gates, stutters). Live hands them a
# position that ignores the latency before them -> they run early. Fixed exactly by MAX LATENCY.
_SYNCED_DUCKER_KEYWORDS = (
    "lfotool", "lfo tool", "shaperbox", "volumeshaper", "filtershaper", "kickstart", "pancake",
    "midishaper", "timestop", "halftime", "gross beat", "grossbeat", "trancegate", "trance gate",
    "tremolator", "timeshaper", "panshaper", "widthshaper", "gatekeeper", "effectrix",
)

# Words that only mean "tempo-synced ducker" on a third-party / Max device with no audio key: people also name
# keyed compressors, racks and Utilities "Sidechain", and those must never get a bar of delay.
_GENERIC_DUCKER_KEYWORDS = ("duck", "sidechain")


# Plug-ins whose audio sidechain is configured inside Live's plug-in sidechain panel, which the
# LOM does not expose. They are aligned exactly when the key track's Audio To targets the plug-in.
_HIDDEN_KEY_SC_KEYWORDS = (
    "trackspacer", "pro-c", "pro-mb", "pro-q 4", "compactor", "smart:comp", "smartcomp",
    "pro-g", "dynamic eq", "soothe", "smooth operator", "sculpt", "dynone", "ducker",
)


def _device_names_lower(dev):
    return " ".join([
        _safe_str(getattr(dev, "name", "")),
        _safe_str(getattr(dev, "class_display_name", "")),
        _safe_str(getattr(dev, "class_name", "")),
    ]).lower()


def _device_class(dev):
    return _safe_str(getattr(dev, "class_name", "")).lower()


def _automated_device(devs):
    """Name of the first device (racks included) with a parameter that Live is automating, or None."""
    for d in devs:
        if _is_pdc_listener(d) or _is_pdc_master(d):
            continue
        try:
            if any(int(getattr(p, "automation_state", 0) or 0) == 1 for p in list(getattr(d, "parameters", []) or [])):
                return _dev_name(d)
        except Exception:
            pass
        for ch in _rack_chains(d):
            name = _automated_device(list(getattr(ch, "devices", []) or []))
            if name:
                return name
    return None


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
        if (("plugin" in cls or cls.startswith("mx")) and any(kw in names for kw in _GENERIC_DUCKER_KEYWORDS)
                and not _is_hidden_key_sidechain(dev) and not _sidechain_sources(dev)):
            return True
        if cls.startswith("autopan") or cls.startswith("autofilter"):
            mode = _lfo_mode(dev)
            synced = mode in _LFO_MODE_LENGTH
            amount = False
            for p in list(getattr(dev, "parameters", []) or []):
                pn = _safe_str(getattr(p, "name", "")).strip().lower()
                # Auto Pan calls its Frequency / Beats switch "LFO Type"
                is_switch = ("sync" in pn and "rate" not in pn) or (pn == "lfo type" and cls.startswith("autopan"))
                if mode is None and is_switch and _get_param_norm(p) >= 0.5:
                    synced = True
                elif "amount" in pn and _get_param_norm(p) > 0.0:
                    amount = True
            return synced and amount
    except Exception:
        pass
    return False


# Auto Pan-Tremolo (Live 12.2+) has one "LFO Mode" instead of a sync switch: the time modes play the length shown by
# "LFO Synced" (in bars: "1/16", "2") as it is, as triplets or dotted, and "16th" counts sixteenths in "LFO 16th".
_LFO_MODE_LENGTH = {"synced": Fraction(1), "triplet": Fraction(2, 3), "dotted": Fraction(3, 2), "16th": Fraction(1)}


def _lfo_mode(dev):
    """Value of the device's LFO Mode in lower case; None when it has no such parameter."""
    p = _find_param(dev, "lfo mode")
    if p is None or not hasattr(p, "str_for_value"):
        return None
    mode = _safe_str(p.str_for_value(p.value)).strip().lower()
    return "16th" if mode.startswith(("16th", "sixteenth")) else mode


def _lfo_mode_bars(dev, mode):
    """Whole bars after which an LFO with an LFO Mode is back at the same phase on a bar line (2 bars -> 2,
    1/8 -> 1, dotted 1/4 = 3/8 of a bar -> 3)."""
    p = _find_param(dev, "lfo 16th" if mode == "16th" else "lfo synced")
    m = re.match(r"^\s*(\d+)\s*(?:/\s*(\d+))?\s*$", _safe_str(p.str_for_value(p.value))) if p is not None else None
    if not m or int(m.group(1)) == 0 or int(m.group(2) or 1) == 0:
        return 1
    return (Fraction(int(m.group(1)), int(m.group(2) or 1)) * _LFO_MODE_LENGTH[mode]).numerator


_BARS_RE = re.compile(r"^\s*(\d+)\s*(bars?)?\s*$", re.IGNORECASE)


def _cycle_bars(dev):
    """Length in bars of a synced device's LFO cycle as Live displays it ("2 Bars", or a plain "2" on a synced-rate
    parameter, where fractions are parts of a bar); 1 when it is shorter or isn't shown."""
    best = 1
    try:
        mode = _lfo_mode(dev)
        if mode is not None:
            bars = _lfo_mode_bars(dev, mode) if mode in _LFO_MODE_LENGTH else 1
            return bars if bars <= 32 else 1
        for p in list(getattr(dev, "parameters", []) or []):
            pn = _safe_str(getattr(p, "name", "")).strip().lower()
            if "rate" not in pn and "length" not in pn:
                continue
            if not hasattr(p, "str_for_value"):
                continue
            m = _BARS_RE.match(_safe_str(p.str_for_value(p.value)))
            if m and (m.group(2) or ("sync" in pn and "rate" in pn)):
                best = max(best, int(m.group(1)))
    except Exception:
        return 1
    return best if best <= 32 else 1


def _is_hidden_key_sidechain(dev):
    names = _device_names_lower(dev)
    for kw in _HIDDEN_KEY_SC_KEYWORDS:
        if kw in names:
            return True
    return False


def _plain_path(text):
    """Live's name of a place inside racks, "Rack | Chain | Post FX". Unnamed chains are called after their devices:
    ours don't count, so that adding a listener doesn't rename the place."""
    ours = LISTENER_NAME.lower()
    return " | ".join(x for x in [x.strip() for x in _safe_str(text).lower().split("|")] if x != ours)


def _named_chains(devs, steps=(), path=""):
    """(((rack key, chain number), ...), its path of names as Live shows it) of every chain in the racks here."""
    for d in devs:
        for k, ch in enumerate(_rack_chains(d)):
            here = steps + ((_obj_key(d), k),)
            name = "%s%s | %s" % (path, _dev_name(d), _safe_str(getattr(ch, "name", "")))
            yield here, _plain_path(name)
            for x in _named_chains(list(getattr(ch, "devices", []) or []), here, name + " | "):
                yield x


def _tap_place(track, tap, saved):
    """(chain inside the racks of `track` that a sidechain listens at, is it certain); (None, _) when not found.
    Live tells only names. saved: what the saved set says about them, see routes.py."""
    plain = _plain_path(tap)
    chains = list(_named_chains(list(getattr(track, "devices", []) or [])))
    place = saved.get((_obj_key(track), plain), (None,))[0]
    if any(steps == place for steps, _name in chains):  # else it was deleted since
        return place, True
    want = plain.rpartition(" | ")[0]
    found = [c for c, name in chains if name == want] or [c for c, name in chains if name.endswith(" | " + want)]
    return (found[0], len(found) == 1) if found else (None, False)


def _tc_info(dev, ext_keys, known=None):
    """Time-critical info for one device of a chain (racks: of everything in them):
    sc: [(source_track, tap, latency in front of it inside the rack, the device it keys)], synced: prefix or None, hidden: [names],
    bars: longest LFO cycle of the synced devices. known: device key -> info, filled as we go."""
    if known is None:
        known = {}
    key = _obj_key(dev)
    if key not in known:
        known[key] = _find_tc_info(dev, ext_keys, known)
    return known[key]


def _find_tc_info(dev, ext_keys, known):
    info = {"sc": [], "synced": None, "hidden": [], "bars": 1}
    if _is_pdc_listener(dev) or _is_pdc_master(dev):
        return info
    for src, tap in _sidechain_sources(dev) + list(ext_keys.get(_obj_key(dev), [])):
        info["sc"].append((src, tap, 0, dev))
    if _is_synced_ducker(dev):
        info["synced"] = 0
        info["bars"] = _cycle_bars(dev)
    if getattr(dev, "can_have_chains", False):
        for ch in _rack_chains(dev):
            prefix = 0
            for d in list(getattr(ch, "devices", []) or []):
                sub = _tc_info(d, ext_keys, known)
                for src, tap, p, by in sub["sc"]:
                    info["sc"].append((src, tap, prefix + p, by))
                if sub["synced"] is not None:
                    sp = prefix + sub["synced"]
                    info["synced"] = sp if info["synced"] is None else min(info["synced"], sp)
                    info["bars"] = max(info["bars"], sub["bars"])
                info["hidden"].extend(sub["hidden"])
                prefix += _device_latency(d)
    elif (not info["sc"]) and info["synced"] is None:
        # Glue Compressor / Gate / Multiband Dynamics / Auto Filter have a sidechain but no LOM routing
        sc_param = None if hasattr(dev, "input_routing_type") else _find_param(dev, "s/c on")
        if _is_hidden_key_sidechain(dev) or (sc_param is not None and _get_param_norm(sc_param) >= 0.5):
            info["hidden"].append(_dev_name(dev))
    return info


def _is_midi_effect(dev):
    try:
        return int(getattr(dev, "type", 2)) == 4
    except Exception:
        return False


def _is_time_critical(dev, info):
    if _is_instrument_device(dev) or _is_midi_effect(dev):
        return False  # an audio listener can never sit in front of an instrument (or a MIDI effect)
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


def _hears_its_input(track):
    """True when a track plays what comes in from its Audio From: monitoring In, or Auto while it is armed."""
    state = int(getattr(track, "current_monitoring_state", 1))
    try:
        return state == 0 or (state == 1 and bool(getattr(track, "arm", False)))
    except Exception:  # group tracks can't be armed
        return False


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


def _output_bus(track, master_track=None):
    """Where a track's audio goes next: ('track', t) for its group or an 'Audio To' bus track, ('master', None),
    or ('none', None) when it never reaches the mix (Ext. Out, Sends Only, a device's sidechain input)."""
    group = getattr(track, "group_track", None)
    ort = getattr(track, "output_routing_type", None)
    name = _safe_str(getattr(ort, "display_name", "")).strip().lower()
    if _routes_out_of_live(track) or name == "sends only":
        return "none", None
    if name in ("master", "main"):
        return "master", None
    dst = getattr(ort, "attached_object", None) if ort is not None else None
    if dst is not None and not _same(dst, track):
        if master_track is not None and _same(dst, master_track):
            return "master", None
        if group is not None and _same(dst, group):
            return "track", group
        channel = _safe_str(getattr(getattr(track, "output_routing_channel", None), "display_name", ""))
        if channel.strip().lower() in ("", "track in"):
            return "track", dst
        return "none", None
    if group is not None:
        return "track", group
    return "master", None


def _reaches_ext_out(track, returns, master_track=None, off=()):
    """True when any path from this track (its group, an 'Audio To' bus, an open send) leaves Live around the
    Master, where a probe burst would be heard. off: (track key, send number) of the sends that are disabled."""
    todo = [track]
    seen = set()
    while todo:
        cur = todo.pop()
        key = _obj_key(cur)
        if key in seen:
            continue
        seen.add(key)
        if _routes_out_of_live(cur):
            return True
        try:
            kind, nxt = _output_bus(cur, master_track)
            if kind == "track":
                todo.append(nxt)
            sends = list(getattr(getattr(cur, "mixer_device", None), "sends", []) or [])
            for i, s in enumerate(sends):
                if i < len(returns) and _get_param_norm(s) > 0.0 and (key, i) not in off:
                    todo.append(returns[i])
        except Exception:
            return True
    return False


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
            # The longest device name in the channel's name wins ("Dynamic EQ" over "EQ"), racks included
            todo = list(getattr(dst, "devices", []) or [])
            best = None
            while todo:
                d = todo.pop(0)
                if getattr(d, "can_have_chains", False):
                    for ch in _rack_chains(d):
                        todo.extend(list(getattr(ch, "devices", []) or []))
                nm = _dev_name(d).lower()
                if nm and (not _is_pdc_listener(d)) and nm in och and (best is None or len(nm) > len(best[0])):
                    best = (nm, d)
            if best is not None:
                res.setdefault(_obj_key(best[1]), []).append((t, "Post Mixer"))
        except Exception:
            pass
    return res
