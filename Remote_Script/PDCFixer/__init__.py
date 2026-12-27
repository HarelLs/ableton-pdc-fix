# Ableton Live MIDI Remote Script for PDCFixer (Live 11 & Live 12, macOS & Windows)
# Runs 100% inside Ableton's main thread using portless per-user local file IPC (0700):
# - No exposed TCP/UDP ports, no firewall prompts, no admin/root, no Accessibility prompts.
# - Direct browser.load_item() + song.move_device() Auto-Add without Cmd+C/Cmd+V.
#
# Sidechain alignment model (v0.2.3)
# ----------------------------------
# Live delay-compensates track OUTPUTS, but it never aligns a sidechain KEY with the main input of
# the device that uses it, and it feeds song-position to plug-ins without subtracting the latency of
# the devices before them. With every latency in samples measured from the timeline:
#   - main input of a sidechain device D on track B:  L_main = L_in(B) + latency of B's devices before D
#   - key tapped from track A:                        L_key  = L_in(A) [+ A's chain latency for Post FX/Mixer]
#   - D ducks (L_main - L_key) samples EARLY (late if negative).
#   - A tempo-synced ducker (LFOTool, ShaperBox, Kickstart, ...) runs L_main samples AHEAD of its audio.
# This script builds that latency graph (groups, returns, sends, monitored inputs, racks) from the LOM,
# then solves exact integer pads:
#   - a "Sync Point" PDCFixer Listener right before D delays the main input when the key is later, and
#   - the key track's "Chain End" listener delays the Post FX / Post Mixer key when the main is later.
# Every pad is applied by the listener and reported to Live as plug-in latency, so the overall mix stays
# compensated. In SNAP TO BAR the Sync Point before a tempo-synced ducker also rounds its accumulated
# latency up to a whole bar, so the ducker's song-position offset is an exact number of bars.

from __future__ import absolute_import, division, unicode_literals

import json
import os
import time

try:
    from _Framework.ControlSurface import ControlSurface
except ImportError:
    class ControlSurface(object):
        def __init__(self, c_instance=None):
            self._c_instance = c_instance

        def song(self):
            return None

        def application(self):
            return None

        def schedule_message(self, ticks, callback):
            pass

        def log_message(self, msg):
            pass

        def show_message(self, msg):
            pass

        def update_display(self):
            pass

        def disconnect(self):
            pass


MAX_CHANNELS = 128
MAX_MANUAL_LAT = 240000
MAX_DELAY_SAMPLES = 262143
MAX_PING_UNREPORTED = 2048  # mirrors kMaxPingUnreported in pdc_ids.h
AUTO_SOLVE_INTERVAL_S = 2.0

LISTENER_NAME = "PDCFixer Listener"
CONTROL_NAME = "PDCFixer Control"

# Normalized VST3 parameter values understood by PDCFixer Listener
ROLE_END = 0.0
ROLE_START = 0.5
ROLE_BYPASS = 1.0   # "Master Hub" role = true 0-latency A/B bypass
POS_END = 0
POS_START = 1
POS_SYNC = 2
_POS_NORM = {POS_END: 0.0, POS_START: 0.5, POS_SYNC: 1.0}

_STANDARD_RATES = (22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 352800.0, 384000.0)


def get_ipc_dir():
    override = os.environ.get("PDCFIXER_IPC_DIR", "").strip()
    if override:
        base = override
    elif os.name == "nt":
        local_app = os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
        base = os.path.join(local_app, "PDCFixer", "ipc")
    elif os.uname().sysname == "Darwin":
        base = os.path.join(os.path.expanduser("~"), "Library", "Caches", "PDCFixer", "ipc")
    else:
        base = os.path.join(os.path.expanduser("~"), ".cache", "pdcfixer", "ipc")

    os.makedirs(base, exist_ok=True)
    if os.name != "nt":
        try:
            os.chmod(base, 0o700)
        except Exception:
            pass
    return base


def _atomic_write_json(path, obj):
    tmp_path = path + ".tmp." + str(os.getpid())
    data = json.dumps(obj, separators=(",", ":"))
    with open(tmp_path, "w", encoding="utf-8") as f:
        f.write(data)
    os.replace(tmp_path, path)


def _safe_str(val):
    try:
        return str(val)
    except Exception:
        return ""


def _obj_key(obj):
    try:
        ptr = getattr(obj, "_live_ptr", None)
        if ptr is not None:
            return int(ptr)
    except Exception:
        pass
    return id(obj)


def _same(a, b):
    if a is None or b is None:
        return False
    return a is b or _obj_key(a) == _obj_key(b)


def _dev_name(dev):
    return _safe_str(getattr(dev, "name", "")).strip()


def _is_pdc_listener(dev):
    try:
        return _dev_name(dev) == LISTENER_NAME
    except Exception:
        return False


def _is_pdc_master(dev):
    try:
        return _dev_name(dev) == CONTROL_NAME
    except Exception:
        return False


def _is_instrument_device(dev):
    try:
        t = getattr(dev, "type", 0)
        if isinstance(t, (list, tuple)) and t:
            t = t[0]
        if int(t) == 1 or _safe_str(t).lower() == "instrument":
            return True
    except Exception:
        pass
    try:
        cls = _safe_str(getattr(dev, "class_name", ""))
        if cls in ("InstrumentGroupDevice", "DrumGroupDevice"):
            return True
    except Exception:
        pass
    return False


def _find_instrument_index(devices):
    for idx, dev in enumerate(devices):
        if _is_instrument_device(dev):
            return idx
    return -1


def _is_midi_track_without_instrument(track, devices, is_return):
    if is_return:
        return False
    try:
        has_midi_in = bool(getattr(track, "has_midi_input", False))
        has_audio_in = bool(getattr(track, "has_audio_input", False))
        is_foldable = bool(getattr(track, "is_foldable", False))
        if has_midi_in and (not has_audio_in) and (not is_foldable):
            return _find_instrument_index(devices) == -1
    except Exception:
        pass
    return False


def _rack_chains(dev):
    out = []
    try:
        if getattr(dev, "can_have_chains", False):
            out.extend(list(getattr(dev, "chains", []) or []))
            out.extend(list(getattr(dev, "return_chains", []) or []))
    except Exception:
        pass
    return out


def _device_latency(dev):
    """LOM latency of one non-listener device (racks: slowest chain, as Live compensates chains)."""
    try:
        if _is_pdc_listener(dev) or _is_pdc_master(dev):
            return 0
        if getattr(dev, "can_have_chains", False):
            best = 0
            for ch in _rack_chains(dev):
                best = max(best, _sum_devices_latency(list(getattr(ch, "devices", []) or [])))
            return best
        lat = int(getattr(dev, "latency_in_samples", 0) or 0)
        return lat if lat > 0 else 0
    except Exception:
        return 0


def _sum_devices_latency(devices):
    total = 0
    for dev in devices:
        total += _device_latency(dev)
    return total



def _param_map(dev):
    out = {}
    try:
        for p in list(getattr(dev, "parameters", [])):
            pn = _safe_str(getattr(p, "name", "")).strip().lower()
            if pn == "role":
                out["role"] = p
            elif pn == "channel":
                out["channel"] = p
            elif pn == "mode":
                out["mode"] = p
            elif pn == "grid":
                out["grid"] = p
            elif pn == "position":
                out["position"] = p
            elif "manual" in pn:
                out["manualLat"] = p
            elif "ping" in pn:
                out["ping"] = p
            elif "measured" in pn:
                out["measuredLat"] = p
            elif "pre-start" in pn or "pre_start" in pn:
                out["preLat"] = p
            elif "align" in pn:
                out["alignDelay"] = p
    except Exception:
        pass
    return out


def _set_param_norm(p, norm01, force=False, tol=1e-7):
    """Sets a parameter by normalized value. Only writes when the value changes (keeps Live's undo
    history clean). The tolerance is far below one sample step (1 / 262143 ~= 3.8e-6)."""
    if p is None:
        return
    try:
        mn = float(getattr(p, "min", 0.0))
        mx = float(getattr(p, "max", 1.0))
        clamped = max(0.0, min(1.0, float(norm01)))
        target = mn + clamped * (mx - mn)
        cur = float(getattr(p, "value", target))
        if force or abs(cur - target) > tol * max(1e-12, abs(mx - mn)):
            p.value = target
    except Exception:
        pass


def _get_param_norm(p):
    if p is None:
        return -1.0
    try:
        mn = float(getattr(p, "min", 0.0))
        mx = float(getattr(p, "max", 1.0))
        val = float(getattr(p, "value", mn))
        if mx <= mn:
            return -1.0
        return max(0.0, min(1.0, (val - mn) / (mx - mn)))
    except Exception:
        return -1.0


def _param_samples(p, max_samples):
    norm = _get_param_norm(p)
    if norm < 0.0:
        return -1
    return int(round(norm * max_samples))


def _set_samples(p, samples, max_samples):
    _set_param_norm(p, float(max(0, min(max_samples, int(samples)))) / float(max_samples))


def _listener_position(dev):
    p = _param_map(dev).get("position")
    if p is None:
        return None
    norm = _get_param_norm(p)
    if norm < 0.0:
        return None
    return int(round(norm * 2.0))


def closest_bar_delay(latency, tempo, sample_rate, sig_num=4, sig_den=4, max_delay=MAX_DELAY_SAMPLES):
    """Mirror of computeClosestBarDelay() in pdc_hub.h (must stay bit-identical)."""
    if latency <= 0 or tempo <= 0.0 or sample_rate <= 0.0:
        return 0
    num = float(sig_num) if sig_num > 0 else 4.0
    den = float(sig_den) if sig_den > 0 else 4.0
    bar = int((60.0 / float(tempo)) * (num * (4.0 / den)) * float(sample_rate) + 0.5)
    if bar <= 0:
        return 0
    rem = int(latency) % bar
    if rem == 0:
        return 0
    return min(bar - rem, max_delay)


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


# -----------------------------------------------------------------------------
# Per-track listener classification + layout
# -----------------------------------------------------------------------------

# Time-based effects: an impulse ping through them measures an echo / pre-delay, not latency (in Live a
# Delay return "measured" 11025 smp). Tracks containing one keep Live's own latency figures.
_TIME_BASED_CLASSES = ("Delay", "Echo", "FilterDelay", "GrainDelay", "PingPongDelay", "CrossDelay", "SimpleDelay",
                       "Reverb", "Hybrid", "HybridReverb", "BeatRepeat", "SpectralTime", "Looper", "AlignDelay")
_TIME_BASED_KEYWORDS = ("delay", "echo", "reverb", "verb", "convol", "looper", "beat repeat", "grain",
                        "spectral time", "shimmer", "pro-r", "blackhole", "supermassive", "raum", "replika",
                        "timeless", "portal")


def _is_time_based(dev):
    if _is_pdc_listener(dev):
        return False
    cls = _safe_str(getattr(dev, "class_name", ""))
    if cls in _TIME_BASED_CLASSES:
        return True
    names = (_dev_name(dev) + " " + _safe_str(getattr(dev, "class_display_name", ""))).lower()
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


# -----------------------------------------------------------------------------
# Latency graph + exact sidechain pad solver
# -----------------------------------------------------------------------------

class _Node(object):
    def __init__(self, entry, channel):
        self.entry = entry
        self.track = entry["track"]
        self.key = _obj_key(self.track)
        self.channel = channel
        self.devs = list(getattr(self.track, "devices", []) or [])
        self.plan = None
        self.children = []
        self.senders = []
        self.input_src = None
        self.unreported = 0
        self.pingable = True     # see _ping_eligible
        self.ping_rejected = 0   # implausible ping result that was ignored (samples)
        self.sync_tc = {}   # listener key -> index into plan["tcs"]


class LatencyModel(object):
    def __init__(self, nodes, mode, tempo=120.0, sample_rate=48000.0, sig_num=4, sig_den=4):
        self.nodes = nodes
        self.by_key = dict((n.key, n) for n in nodes)
        self.mode = 1 if mode else 0
        self.tempo = tempo
        self.sr = sample_rate
        self.sig_num = sig_num
        self.sig_den = sig_den
        self.p = dict((n.key, 0) for n in nodes)   # Chain End (key-side) pads
        self.q = {}                                  # (track_key, tc_index) -> Sync Point delay
        self.listener_params = {}
        self.warnings = []
        self.aligned = 0
        self.drifting = 0
        self.pad_by_track = {}
        self._upstream_cache = {}

    # ---- graph helpers ---------------------------------------------------------
    def _bar(self, latency):
        return closest_bar_delay(latency, self.tempo, self.sr, self.sig_num, self.sig_den, MAX_DELAY_SAMPLES)

    def upstream(self, key):
        """All tracks whose audio flows into this track's input (recursive)."""
        if key in self._upstream_cache:
            return self._upstream_cache[key]
        self._upstream_cache[key] = set()  # cycle guard
        res = set()
        node = self.by_key.get(key)
        if node is not None:
            feeders = list(node.children) + list(node.senders)
            if node.input_src is not None:
                feeders.append(_obj_key(node.input_src[0]))
            for fk in feeders:
                if fk == key:
                    continue
                res.add(fk)
                res |= self.upstream(fk)
        self._upstream_cache[key] = res
        return res

    def _in_lat(self, node, memo, visiting):
        feeders = list(node.children) + list(node.senders)
        best = 0
        for fk in feeders:
            fn = self.by_key.get(fk)
            if fn is not None:
                best = max(best, self._out(fn, memo, visiting))
        if node.input_src is not None:
            src, tap = node.input_src
            lk, _kind = self._key_lat(src, tap, memo, visiting)
            if lk is not None:
                best = max(best, lk)
        return best

    def _listener_delay(self, node, dev):
        k = _obj_key(dev)
        cls = node.plan["cls"]
        if _same(dev, cls["end"]):
            return self.p.get(node.key, 0) + node.unreported
        t = node.sync_tc.get(k)
        if t is not None:
            return self.q.get((node.key, t), 0)
        return 0

    def _out(self, node, memo, visiting):
        if node.key in memo:
            return memo[node.key]
        if node.key in visiting:
            return 0
        visiting.add(node.key)
        run = self._in_lat(node, memo, visiting)
        for d in node.devs:
            run += self._listener_delay(node, d) if _is_pdc_listener(d) else _device_latency(d)
        visiting.discard(node.key)
        memo[node.key] = run
        return run

    def _key_lat(self, src_track, tap, memo, visiting):
        """(latency, kind) of a sidechain key; kind: 'pre' | 'post' | 'chain'."""
        node = self.by_key.get(_obj_key(src_track))
        if node is None:
            return None, None
        parts = [x.strip().lower() for x in _safe_str(tap).split("|")]
        kind_txt = parts[-1] if parts else ""
        if len(parts) <= 1:
            if "pre" in kind_txt:
                return self._in_lat(node, memo, visiting), "pre"
            return self._out(node, memo, visiting), "post"
        rack_name = parts[0]
        chain_name = parts[1] if len(parts) >= 3 else ""
        run = self._in_lat(node, memo, visiting)
        for d in node.devs:
            if _is_pdc_listener(d):
                run += self._listener_delay(node, d)
                continue
            if getattr(d, "can_have_chains", False) and _dev_name(d).lower() == rack_name:
                for ch in _rack_chains(d):
                    if (not chain_name) or _safe_str(getattr(ch, "name", "")).strip().lower() == chain_name:
                        inner = 0 if "pre" in kind_txt else _sum_devices_latency(list(getattr(ch, "devices", []) or []))
                        return run + inner, "chain"
                return run + _device_latency(d), "chain"
            run += _device_latency(d)
        return self._out(node, memo, visiting), "post"

    # ---- solver ---------------------------------------------------------------
    def solve(self, max_passes=16):
        for _ in range(max_passes):
            new_q, bumps = self._pass(record=False)
            changed = (new_q != self.q)
            self.q = new_q
            for k, r in bumps.items():
                old = self.p.get(k, 0)
                newp = min(MAX_DELAY_SAMPLES, old + r)
                if newp != old:
                    self.p[k] = newp
                    changed = True
            if not changed:
                break
        self._pass(record=True)

    def _pass(self, record):
        memo = {}
        visiting = set()
        new_q = {}
        bumps = {}
        if record:
            self.listener_params = {}
            self.warnings = []
            self.aligned = 0
            self.drifting = 0
            self.pad_by_track = {}
        for node in self.nodes:
            cls = node.plan["cls"]
            run = self._in_lat(node, memo, visiting)
            seg_lom = 0
            pads = 0
            pre_start_lom = None
            for d in node.devs:
                if not _is_pdc_listener(d):
                    run += _device_latency(d)
                    seg_lom += _device_latency(d)
                    continue
                lk = _obj_key(d)
                if _same(d, cls["start"]):
                    pre_start_lom = seg_lom
                    if record:
                        self.listener_params[lk] = {"pos": POS_START, "manual": seg_lom, "pre": 0, "align": 0, "mode": 0}
                    continue
                if _same(d, cls["end"]):
                    p = self.p.get(node.key, 0)
                    if record:
                        self.listener_params[lk] = {
                            "pos": POS_END, "manual": seg_lom,
                            "pre": pre_start_lom if pre_start_lom is not None else 0,
                            "align": p, "mode": 0,
                        }
                    pads += p
                    run += p + node.unreported
                    continue
                t = node.sync_tc.get(lk)
                if t is None:
                    if record:
                        self.listener_params[lk] = {"pos": POS_SYNC, "manual": seg_lom, "pre": 0, "align": 0, "mode": 0}
                    continue
                tc_dev, info = node.plan["tcs"][t]
                need = 0
                keys = []
                for src, tap, prefix in info["sc"]:
                    if _obj_key(src) == node.key or node.key in self.upstream(_obj_key(src)):
                        if record:
                            self.warnings.append("'%s' is keyed from its own signal path (feedback): skipped." % _dev_name(tc_dev))
                        continue
                    lkey, kind = self._key_lat(src, tap, memo, visiting)
                    if lkey is None:
                        continue
                    keys.append((src, tap, prefix, lkey, kind))
                    need = max(need, lkey - (run + prefix))
                q = max(0, need)
                wrap = 0
                # Master stays in Playhead Sync (mode 0) so the mix and analyzer never lag a bar.
                is_master = bool(node.entry.get("isMaster", False))
                bar_wrap = (self.mode == 1 and info["synced"] is not None and not is_master)
                if bar_wrap:
                    wrap = self._bar(run + info["synced"] + q)
                delay = min(MAX_DELAY_SAMPLES, q + wrap)
                new_q[(node.key, t)] = delay
                for src, tap, prefix, lkey, kind in keys:
                    resid = run + delay + prefix - lkey
                    sk = _obj_key(src)
                    src_node = self.by_key.get(sk)
                    if resid > 0:
                        fixable = (kind == "post" and src_node is not None and src_node.plan["cls"]["end"] is not None
                                   and node.key not in self.upstream(sk) and sk not in self.upstream(node.key))
                        if fixable:
                            bumps[sk] = max(bumps.get(sk, 0), resid)
                        elif record:
                            why = ("its Pre FX tap cannot be delayed - switch the sidechain to Post FX"
                                   if kind == "pre" else
                                   ("rack-chain taps cannot be delayed" if kind == "chain" else
                                    "add listeners to '%s'" % _safe_str(getattr(src, "name", "key"))))
                            self.warnings.append("'%s' on '%s' ducks %d smp early: %s." % (
                                _dev_name(tc_dev), _safe_str(getattr(node.track, "name", "")), resid, why))
                    elif record and resid == 0:
                        self.aligned += 1
                if record:
                    if not bar_wrap and info["synced"] is not None and (run + info["synced"]) > 0:
                        self.drifting += 1
                        if is_master and self.mode == 1:
                            self.warnings.append(
                                "'%s' on Master runs %d smp early: Master stays in Playhead Sync - move it to a "
                                "group or return track to snap it." % (_dev_name(tc_dev), run + info["synced"]))
                    self.listener_params[lk] = {
                        "pos": POS_SYNC, "manual": seg_lom,
                        "pre": max(0, run - seg_lom) + (info["synced"] or 0) if bar_wrap else 0,
                        "align": q, "mode": 1 if bar_wrap else 0,
                    }
                pads += delay
                run += delay
            if record:
                self.pad_by_track[node.key] = pads
                for d in node.plan["missing"]:
                    self.warnings.append("'%s' on '%s' needs a listener: click AUTO ADD LISTENERS." % (
                        _dev_name(d), _safe_str(getattr(node.track, "name", ""))))
                for nm in node.plan["hidden"]:
                    self.warnings.append(
                        "'%s' on '%s': sidechain source is hidden from Live's API - set the key track's "
                        "Audio To to this plug-in for exact alignment." % (nm, _safe_str(getattr(node.track, "name", ""))))
        if record:
            self._out_memo = memo
        return new_q, bumps

    def out(self, node):
        memo = getattr(self, "_out_memo", None)
        if memo is None:
            memo = {}
            self._out_memo = memo
        return self._out(node, memo, set())


class PDCFixerControlSurface(ControlSurface):
    def __init__(self, c_instance):
        super(PDCFixerControlSurface, self).__init__(c_instance)
        self._ipc_dir = get_ipc_dir()
        self._req_path = os.path.join(self._ipc_dir, "req.json")
        self._resp_path = os.path.join(self._ipc_dir, "resp.json")
        self._last_seq = -1
        self._last_hb_ts = 0.0
        self._sample_rate = 0.0
        # (mode, bypass) last requested by PDCFixer Control. While set, the script keeps re-solving
        # the alignment by itself so pads follow edits even when the Control window is closed.
        self._auto_state = None
        self._last_solve_ts = 0.0
        # listener key -> POS_* decided by this script (see _classify_listeners)
        self._intended = {}

        self._pdc_browser_item = None
        self._insert_steps = []
        self._is_inserting = False
        self._ping_devices = []
        self._is_pinging = False
        self._ping_stage = 0
        self._resume_playback = False
        self._last_model = None
        self._last_resp = {"ok": True, "seq": 0, "status": "Connected to Ableton Live. Ready.",
                           "maxLat": 0, "onCount": 0, "pingCount": 0, "missCount": 0, "busy": False, "rows": []}
        self._status = "Connected to Ableton Live. Ready."

        self._write_response(seq=0, payload=self._last_resp)
        try:
            self.log_message("PDCFixer Remote Script active (portless IPC: %s)" % self._ipc_dir)
        except Exception:
            pass

    def _log(self, msg):
        try:
            self.log_message("PDCFixer: " + msg)
        except Exception:
            pass

    def disconnect(self):
        self._is_inserting = False
        self._is_pinging = False
        for p in (self._req_path, self._resp_path):
            try:
                if os.path.exists(p):
                    os.remove(p)
            except Exception:
                pass
        super(PDCFixerControlSurface, self).disconnect()

    def _write_response(self, seq, payload):
        out = dict(payload)
        out["seq"] = int(seq)
        out["ts"] = int(time.time() * 1000)
        self._last_resp = out
        self._last_hb_ts = time.time()
        try:
            _atomic_write_json(self._resp_path, out)
        except Exception:
            pass

    def update_display(self):
        super(PDCFixerControlSurface, self).update_display()
        self._poll_ipc()

    def _poll_ipc(self):
        if os.path.exists(self._req_path):
            req = None
            try:
                with open(self._req_path, "r", encoding="utf-8") as f:
                    req = json.load(f)
            except Exception:
                req = None
            try:
                os.remove(self._req_path)  # also drops malformed requests instead of re-reading them forever
            except Exception:
                pass
            if isinstance(req, dict):
                try:
                    seq = int(req.get("seq", 0))
                except Exception:
                    seq = 0
                if seq != self._last_seq:
                    self._last_seq = seq
                    try:
                        sr = float(req.get("sr", 0) or 0)
                        if sr > 8000.0:
                            self._sample_rate = sr
                    except Exception:
                        pass
                    self._remember_auto_state(req)
                    try:
                        resp = self._handle_request(req)
                    except Exception as exc:
                        resp = {"ok": False, "error": _safe_str(exc)}
                    self._write_response(seq=seq, payload=resp)
                    return

        now = time.time()
        if (self._auto_state is not None and not (self._is_inserting or self._is_pinging)
                and now - self._last_solve_ts >= AUTO_SOLVE_INTERVAL_S):
            try:
                resp = self._cmd_scan(mode=self._auto_state[0], bypass=self._auto_state[1])
                self._write_response(seq=max(0, self._last_seq), payload=resp)
                return
            except Exception:
                self._last_solve_ts = now

        # Refresh heartbeat timestamp every 2s so Master VST3 always knows Remote Script is alive
        if now - self._last_hb_ts >= 2.0:
            self._write_response(seq=max(0, self._last_seq), payload=self._last_resp)

    def _remember_auto_state(self, req):
        cmd = _safe_str(req.get("cmd", ""))
        if cmd == "remove_all":
            self._auto_state = None
            return
        if "mode" in req or "bypass" in req:
            try:
                self._auto_state = (int(req.get("mode", 0)), int(req.get("bypass", 0)))
            except Exception:
                pass

    def _get_target_tracks(self, with_returns=True, with_master=True, skip_groups=False):
        song = self.song()
        entries = []
        if song is None:
            return entries
        for idx, tr in enumerate(list(song.tracks)):
            is_grp = bool(getattr(tr, "is_foldable", False))
            if skip_groups and is_grp:
                continue
            entries.append({"track": tr, "index": idx, "isGroup": is_grp, "isReturn": False, "isMaster": False})
        if with_returns:
            for tr in list(song.return_tracks):
                entries.append({"track": tr, "index": -1, "isGroup": False, "isReturn": True, "isMaster": False})
        if with_master:
            mtr = getattr(song, "master_track", None)
            if mtr is not None:
                entries.append({"track": mtr, "index": -1, "isGroup": False, "isReturn": False, "isMaster": True})
        return entries

    def _track_id(self, tr):
        return _obj_key(tr)

    def _find_track_by_id(self, tid):
        for e in self._get_target_tracks(True, True, False):
            if self._track_id(e["track"]) == tid:
                return e["track"]
        return None

    def _hold_playback(self):
        song = self.song()
        try:
            if song is not None and bool(getattr(song, "is_playing", False)):
                self._resume_playback = True
                song.stop_playing()
        except Exception:
            pass

    def _resume_playback_if_held(self):
        if not self._resume_playback or self._is_inserting or self._is_pinging:
            return
        self._resume_playback = False
        try:
            song = self.song()
            if song is not None:
                song.start_playing()
        except Exception:
            pass

    def _handle_request(self, req):
        cmd = _safe_str(req.get("cmd", ""))
        if cmd == "ping_bridge":
            return {"ok": True, "version": "0.2.3", "status": self._status,
                    "busy": bool(self._is_inserting or self._is_pinging)}
        if cmd == "stop":
            return self._cmd_stop()
        if cmd == "scan":
            return self._cmd_scan(
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
            )
        if cmd == "auto_insert":
            return self._cmd_auto_insert(
                with_start=bool(req.get("with_start", False)),
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
            )
        if cmd == "ping_all":
            return self._cmd_ping_all(
                with_returns=bool(req.get("with_returns", True)),
                with_master=bool(req.get("with_master", True)),
                skip_groups=bool(req.get("skip_groups", False)),
                mode=int(req.get("mode", 0)),
                bypass=int(req.get("bypass", 0)),
            )
        if cmd == "remove_all":
            return self._cmd_remove_all(mode=int(req.get("mode", 0)), bypass=int(req.get("bypass", 0)))
        if cmd == "set_bypass":
            return self._cmd_set_bypass(int(req.get("bypass", 0)), int(req.get("mode", 0)))
        if cmd == "select_track":
            return self._cmd_select_track(int(req.get("track_id", 0)))
        if cmd == "describe":
            return self._cmd_describe()
        return {"ok": False, "error": "unknown cmd: " + cmd}

    def _cmd_describe(self):
        """Read-only diagnostics: every track's device chain with raw listener parameter values."""
        tracks = []
        for e in self._all_entries():
            tr = e["track"]
            devs = []
            for d in list(getattr(tr, "devices", []) or []):
                item = {"name": _dev_name(d), "lat": _device_latency(d), "key": _obj_key(d)}
                if _is_pdc_listener(d):
                    params = {}
                    for prm in list(getattr(d, "parameters", []) or []):
                        try:
                            params[_safe_str(prm.name)] = [float(prm.value), float(prm.min), float(prm.max),
                                                           bool(getattr(prm, "is_quantized", False)),
                                                           _safe_str(prm.str_for_value(prm.value))
                                                           if hasattr(prm, "str_for_value") else ""]
                        except Exception as exc:
                            params[_safe_str(getattr(prm, "name", "?"))] = ["err", _safe_str(exc)]
                    item["params"] = params
                    try:
                        item["lomLatency"] = int(getattr(d, "latency_in_samples", -1))
                    except Exception:
                        item["lomLatency"] = -1
                devs.append(item)
            tracks.append({"name": _safe_str(getattr(tr, "name", "")), "devices": devs})
        return {"ok": True, "tracks": tracks, "status": self._status}

    def _cmd_stop(self):
        self._is_inserting = False
        self._is_pinging = False
        self._insert_steps = []
        self._ping_devices = []
        self._resume_playback = False
        self._status = "Stopped."
        return {"ok": True, "status": self._status, "busy": False}

    def _cmd_select_track(self, tid):
        tr = self._find_track_by_id(tid)
        if tr is not None:
            try:
                self.song().view.selected_track = tr
                return {"ok": True}
            except Exception as exc:
                return {"ok": False, "error": _safe_str(exc)}
        return {"ok": False, "error": "track_not_found"}

    def _cmd_set_bypass(self, bypass, mode=0):
        self._status = "BYPASS ON (0-latency passthrough)" if bypass else "BYPASS OFF (PDCFIX active)"
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status
        return res

    def _cmd_remove_all(self, mode=0, bypass=0):
        self._cmd_stop()
        removed = [0]

        def delete_from_container(container):
            devs = list(getattr(container, "devices", []))
            for idx in range(len(devs) - 1, -1, -1):
                d = devs[idx]
                if _is_pdc_listener(d):
                    try:
                        container.delete_device(idx)
                        removed[0] += 1
                    except Exception:
                        pass
                elif getattr(d, "can_have_chains", False):
                    for ch in _rack_chains(d):
                        delete_from_container(ch)

        for entry in self._get_target_tracks(True, True, False):
            delete_from_container(entry["track"])
        self._intended = {}

        self._status = "Removed %d PDCFixer Listener VST3(s)." % removed[0]
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status
        return res

    # ---- model ------------------------------------------------------------------
    def _all_entries(self):
        return self._get_target_tracks(True, True, False)

    def _song_timing(self):
        song = self.song()
        tempo, num, den = 120.0, 4, 4
        try:
            tempo = float(getattr(song, "tempo", 120.0) or 120.0)
            num = int(getattr(song, "signature_numerator", 4) or 4)
            den = int(getattr(song, "signature_denominator", 4) or 4)
        except Exception:
            pass
        return tempo, num, den

    def _sample_rate_guess(self, nodes):
        if self._sample_rate > 8000.0:
            return self._sample_rate
        for n in nodes:
            for d in n.devs:
                try:
                    smp = float(getattr(d, "latency_in_samples", 0) or 0)
                    ms = float(getattr(d, "latency_in_ms", 0) or 0)
                    if smp >= 32 and ms > 0.0:
                        est = smp * 1000.0 / ms
                        best = min(_STANDARD_RATES, key=lambda r: abs(r - est))
                        if abs(best - est) / best < 0.02:
                            return best
                except Exception:
                    pass
        return 48000.0

    def _build_model(self, mode, relayout):
        song = self.song()
        entries = self._all_entries()
        tracks = [e["track"] for e in entries]
        ext_keys = _collect_ext_keys(tracks)

        nodes = []
        for i, entry in enumerate(entries):
            ch = MAX_CHANNELS if entry["isMaster"] else min(i + 1, MAX_CHANNELS - 1)
            if relayout and (not self._is_inserting):
                _layout_track(song, entry["track"], ext_keys, self._intended)
            node = _Node(entry, ch)
            node.plan = _plan_track(node.devs, ext_keys, self._intended)
            for t, (tc_dev, _info) in enumerate(node.plan["tcs"]):
                lst = node.plan["assign"].get(_obj_key(tc_dev))
                if lst is not None:
                    node.sync_tc[_obj_key(lst)] = t
            node.pingable = _ping_eligible(entry, node.devs, node.plan["cls"])
            end = node.plan["cls"]["end"]
            if end is not None and node.plan["cls"]["start"] is not None and node.pingable:
                ep = _param_map(end)
                meas = _param_samples(ep.get("measuredLat"), MAX_MANUAL_LAT)
                manual = _param_samples(ep.get("manualLat"), MAX_MANUAL_LAT)
                if meas > 0 and manual >= 0 and meas > manual:
                    if meas - manual <= MAX_PING_UNREPORTED:
                        node.unreported = meas - manual
                    else:
                        node.ping_rejected = meas - manual
            nodes.append(node)

        by_key = dict((n.key, n) for n in nodes)
        returns = [n for n in nodes if n.entry["isReturn"]]
        master = [n for n in nodes if n.entry["isMaster"]]
        for n in nodes:
            if n.entry["isMaster"] or n.entry["isReturn"]:
                continue
            try:
                grp = getattr(n.track, "group_track", None)
                if grp is not None and _obj_key(grp) in by_key:
                    by_key[_obj_key(grp)].children.append(n.key)
                elif master:
                    master[0].children.append(n.key)
            except Exception:
                pass
        for n in nodes:
            if n.entry["isMaster"]:
                continue
            try:
                sends = list(getattr(getattr(n.track, "mixer_device", None), "sends", []) or [])
                for idx, s in enumerate(sends):
                    if idx < len(returns) and returns[idx].key != n.key and _get_param_norm(s) > 0.0:
                        returns[idx].senders.append(n.key)
            except Exception:
                pass
            try:
                if (not n.entry["isReturn"]) and int(getattr(n.track, "current_monitoring_state", 1)) == 0:
                    src = _routing_source(getattr(n.track, "input_routing_type", None),
                                          getattr(n.track, "input_routing_channel", None))
                    if src is not None and _obj_key(src[0]) in by_key and _obj_key(src[0]) != n.key:
                        n.input_src = src
            except Exception:
                pass
        if master:
            for r in returns:
                master[0].children.append(r.key)

        tempo, num, den = self._song_timing()
        model = LatencyModel(nodes, mode, tempo, self._sample_rate_guess(nodes), num, den)
        model.solve()
        # Remember every listener's identity (also prunes deleted devices); _push_listener_params then
        # re-asserts any parameter Live has reset.
        self._intended = dict((k, v["pos"]) for k, v in model.listener_params.items())
        return model

    def _push_listener_params(self, model, bypass):
        for node in model.nodes:
            ch_norm = float(node.channel - 1) / float(MAX_CHANNELS - 1)
            for d in node.plan["cls"]["all"]:
                lp = model.listener_params.get(_obj_key(d))
                if lp is None:
                    continue
                pm = _param_map(d)
                if bypass:
                    role = ROLE_BYPASS
                elif lp["pos"] == POS_START:
                    # A passthrough Start is not registered on the channel, so the End ignores any stale
                    # (echo / reverb) ping stored in the set and keeps Live's own latency figures.
                    role = ROLE_START if node.pingable else ROLE_BYPASS
                else:
                    role = ROLE_END
                _set_param_norm(pm.get("position"), _POS_NORM[lp["pos"]])
                _set_param_norm(pm.get("channel"), ch_norm)
                _set_param_norm(pm.get("mode"), 1.0 if lp["mode"] else 0.0)
                _set_param_norm(pm.get("grid"), 0.5)
                if lp["pos"] != POS_START:
                    _set_samples(pm.get("manualLat"), lp["manual"], MAX_MANUAL_LAT)
                    _set_samples(pm.get("preLat"), lp["pre"], MAX_MANUAL_LAT)
                    _set_samples(pm.get("alignDelay"), lp["align"], MAX_DELAY_SAMPLES)
                _set_param_norm(pm.get("role"), role)

    def _cmd_scan(self, mode=0, bypass=0, with_returns=True, with_master=True, skip_groups=False):
        self._last_solve_ts = time.time()
        model = self._build_model(mode, relayout=True)
        self._last_model = model
        self._push_listener_params(model, bypass)

        rows = []
        on_count = 0
        ping_count = 0
        miss_count = 0
        scan_max_lat = 0
        for node in model.nodes:
            e = node.entry
            if e["isReturn"] and not with_returns:
                continue
            if e["isMaster"] and not with_master:
                continue
            if e["isGroup"] and skip_groups:
                continue
            cls = node.plan["cls"]
            # Live auto-names unnamed return tracks after their devices ("A-PDCFixer Listener | Reverb"): hide ours.
            raw_name = _safe_str(getattr(node.track, "name", "Track")).replace(LISTENER_NAME + " | ", "").replace(
                " | " + LISTENER_NAME, "")
            t_name = ("[MSTR] " + raw_name) if e["isMaster"] else (
                     ("[RET] " + raw_name) if e["isReturn"] else (
                     ("[GRP] " + raw_name) if e["isGroup"] else raw_name))
            pad = model.pad_by_track.get(node.key, 0)
            if pad > 0 and not bypass:
                t_name += "  [ALIGN +%d]" % pad
            if cls["end"] is not None:
                on_count += 1
                status = "PING" if (cls["start"] is not None and node.pingable) else "LOM"
                if status == "PING":
                    ping_count += 1
            else:
                status = "NONE"
                miss_count += 1
            own = _sum_devices_latency(node.devs) + node.unreported
            rows.append({"trackId": node.key, "name": t_name, "type": status, "samples": own})
            if not e["isMaster"] and not e["isGroup"]:
                scan_max_lat = max(scan_max_lat, model.out(node))

        ordered = [r for r in rows if r["type"] != "NONE"] + [r for r in rows if r["type"] == "NONE"]
        warnings = list(model.warnings)
        for node in model.nodes:
            if node.ping_rejected:
                warnings.append("Ping on '%s' measured %d smp more than Live reports - ignored (echo/reverb tail?)." % (
                    _safe_str(getattr(node.track, "name", "")), node.ping_rejected))
        if on_count == 0 and (not self._is_inserting):
            self._status = "Click AUTO ADD LISTENERS to insert PDCFixer Listener across tracks."
        elif not self._is_inserting and (not self._is_pinging):
            if bypass:
                self._status = "BYPASS ON (0-latency passthrough)"
            else:
                base = "Synced (Snap to Bar)." if mode else "Synced to playhead (0 extra delay)."
                if model.aligned:
                    base = "%s %d sidechain key(s) sample-aligned." % (base, model.aligned)
                if warnings:
                    base = "%s %s" % (base, warnings[0])
                elif model.drifting:
                    base = "%s %d tempo-synced ducker(s) drift in LOCK mode: use SNAP TO BAR." % (base, model.drifting)
                self._status = base

        return {
            "ok": True,
            "status": self._status,
            "maxLat": 0 if bypass else int(scan_max_lat),
            "onCount": on_count,
            "pingCount": ping_count,
            "missCount": miss_count,
            "scAligned": model.aligned,
            "warnings": warnings[:8],
            "busy": bool(self._is_inserting or self._is_pinging),
            "rows": ordered,
        }

    def _find_pdc_browser_item(self):
        if self._pdc_browser_item is not None:
            return self._pdc_browser_item
        app = self.application()
        if app is None:
            return None
        browser = getattr(app, "browser", None)
        if browser is None:
            return None
        plugins_root = getattr(browser, "plugins", None)
        if plugins_root is None:
            return None

        def search_tree(root_item, depth_limit=4):
            stack = [(root_item, 0)]
            while stack:
                node, depth = stack.pop(0)
                try:
                    nm = _safe_str(getattr(node, "name", "")).strip()
                    loadable = bool(getattr(node, "is_loadable", False))
                    if loadable and nm == LISTENER_NAME:
                        return node
                    if depth < depth_limit:
                        children = list(getattr(node, "children", []))
                        vst3_first = [c for c in children if "vst3" in _safe_str(getattr(c, "name", "")).lower()]
                        others = [c for c in children if c not in vst3_first]
                        for child in vst3_first + others:
                            stack.append((child, depth + 1))
                except Exception:
                    pass
            return None

        found = search_tree(plugins_root, depth_limit=4)
        if found is not None:
            self._pdc_browser_item = found
        return found

    def _cmd_auto_insert(self, with_start=False, with_returns=True, with_master=True, skip_groups=False, mode=0, bypass=0):
        if self._is_inserting:
            return self._cmd_stop()

        pdc_item = self._find_pdc_browser_item()
        if pdc_item is None:
            self._status = "PDCFixer Listener VST3 not found in Live Browser (rescan plugins in Preferences)."
            return {"ok": False, "error": self._status, "status": self._status}

        all_tracks = [e["track"] for e in self._all_entries()]
        ext_keys = _collect_ext_keys(all_tracks)
        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        steps = []
        end_total = 0
        start_total = 0
        sync_total = 0

        for entry in entries:
            tr = entry["track"]
            if (not entry["isReturn"]) and (not entry["isMaster"]):
                try:
                    if not bool(getattr(tr, "has_audio_output", True)):
                        continue
                except Exception:
                    pass
            devs = list(getattr(tr, "devices", []))
            if (not entry["isMaster"]) and _is_midi_track_without_instrument(tr, devs, entry["isReturn"]):
                continue
            plan = _plan_track(devs, ext_keys, self._intended)
            cls = plan["cls"]
            if cls["end"] is None:
                steps.append({"track": tr, "role": "end"})
                end_total += 1
            if with_start and cls["start"] is None:
                steps.append({"track": tr, "role": "start"})
                start_total += 1
            for _d in plan["missing"]:
                steps.append({"track": tr, "role": "sync"})
                sync_total += 1

        if not steps:
            self._status = "All audio tracks already have PDCFixer Listener VST3!"
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status
            return res

        self._insert_steps = steps
        self._insert_end_total = end_total
        self._insert_start_total = start_total
        self._insert_sync_total = sync_total
        self._insert_mode = mode
        self._insert_bypass = bypass
        self._is_inserting = True
        self._hold_playback()
        self._status = "Inserting %d PDCFixer Listener VST3(s) via Live Browser..." % len(steps)
        self.schedule_message(1, self._run_next_insert_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_insert_step(self):
        if not self._is_inserting:
            return
        if not self._insert_steps:
            self._finish_auto_insert()
            return

        step = self._insert_steps.pop(0)
        tr = step["track"]
        song = self.song()
        app = self.application()
        browser = getattr(app, "browser", None) if app is not None else None
        pdc_item = self._pdc_browser_item

        if song is None or browser is None or pdc_item is None:
            self._is_inserting = False
            self._status = "Browser load unavailable."
            self._write_response(seq=max(0, self._last_seq), payload={"ok": False, "busy": False, "status": self._status})
            return

        try:
            before = set(_obj_key(d) for d in list(getattr(tr, "devices", [])) if _is_pdc_listener(d))
            song.view.selected_track = tr
            try:
                tr.view.device_insert_mode = 0
            except Exception:
                pass
            browser.load_item(pdc_item)
            added = [d for d in list(getattr(tr, "devices", []))
                     if _is_pdc_listener(d) and _obj_key(d) not in before]
            if not added:
                self._log("insert: no new listener on '%s' after load_item (role %s)" % (
                    _safe_str(getattr(tr, "name", "")), step["role"]))
            if added:
                pos = {"start": POS_START, "sync": POS_SYNC}.get(step["role"], POS_END)
                self._intended[_obj_key(added[-1])] = pos
                pm = _param_map(added[-1])
                _set_param_norm(pm.get("position"), _POS_NORM[pos], force=True)
                _set_param_norm(pm.get("role"), ROLE_START if pos == POS_START else ROLE_END)
            all_tracks = [e["track"] for e in self._all_entries()]
            _layout_track(song, tr, _collect_ext_keys(all_tracks), self._intended)
            self._status = "Inserting listeners (%d left)..." % len(self._insert_steps)
        except Exception as exc:
            self._status = "Insert error: %s" % _safe_str(exc)

        self.schedule_message(1, self._run_next_insert_step)

    def _finish_auto_insert(self):
        self._is_inserting = False
        song = self.song()
        try:
            if song is not None and song.master_track is not None:
                song.view.selected_track = song.master_track
        except Exception:
            pass
        status = "Inserted %d End + %d Start + %d Sync Point VST3(s)." % (
            getattr(self, "_insert_end_total", 0), getattr(self, "_insert_start_total", 0),
            getattr(self, "_insert_sync_total", 0))
        res = self._cmd_scan(mode=getattr(self, "_insert_mode", 0), bypass=getattr(self, "_insert_bypass", 0))
        self._status = status
        res["status"] = status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()

    def _cmd_ping_all(self, with_returns=True, with_master=True, skip_groups=False, mode=0, bypass=0):
        if self._is_inserting:
            return {"ok": False, "error": "busy inserting"}
        if bypass:
            self._status = "Turn BYPASS OFF before running Ping."
            return {"ok": False, "error": self._status, "status": self._status}

        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        ping_steps = []
        skipped = 0
        for entry in entries:
            tr = entry["track"]
            if (not entry["isMaster"]) and bool(getattr(tr, "mute", False)):
                continue
            devs = list(getattr(tr, "devices", []))
            cls = _classify_listeners(devs, self._intended)
            if cls["start"] is not None and not _ping_eligible(entry, devs, cls):
                skipped += 1
                continue
            if cls["start"] is not None and cls["end"] is not None:
                seg_lom = _sum_devices_latency(devs)
                wait_ticks = max(6, min(36, int(seg_lom / 2200) + 5))
                ping_steps.append((cls["end"], wait_ticks))

        if not ping_steps:
            self._status = "No Start+End pairs yet. Enable ADD PRE-FX LISTENERS + AUTO ADD."
            return {"ok": False, "error": self._status, "status": self._status}

        self._ping_devices = ping_steps
        self._ping_mode = mode
        self._ping_bypass = bypass
        self._ping_stage = 0
        self._is_pinging = True
        self._hold_playback()
        self._status = "Pinging %d channel(s)..." % len(ping_steps)
        if skipped:
            self._status += " (%d with delay/reverb or returns keep Live's timing)" % skipped
        self.schedule_message(1, self._run_next_ping_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_ping_step(self):
        if not self._is_pinging:
            return
        if not self._ping_devices:
            self._is_pinging = False
            res = self._cmd_scan(mode=getattr(self, "_ping_mode", 0), bypass=getattr(self, "_ping_bypass", 0))
            self._write_response(seq=max(0, self._last_seq), payload=res)
            self._resume_playback_if_held()
            return

        dev, wait_ticks = self._ping_devices[0]
        p_ping = _param_map(dev).get("ping")
        if self._ping_stage == 0:
            _set_param_norm(p_ping, 1.0, force=True)
            self._ping_stage = 1
            self.schedule_message(wait_ticks, self._run_next_ping_step)
        else:
            _set_param_norm(p_ping, 0.0, force=True)
            self._ping_devices.pop(0)
            self._ping_stage = 0
            self.schedule_message(2, self._run_next_ping_step)


def create_instance(c_instance):
    return PDCFixerControlSurface(c_instance)
