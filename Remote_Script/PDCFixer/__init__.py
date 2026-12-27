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
import math
import itertools
import os
import random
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
MAX_NULL_DELAY = 49152      # mirrors PdcHub::kMaxNullDelay (live NULL timeline: 65536 - 16384 samples)
MAX_PROBE_ROUNDS = 16       # mirrors kMaxProbeRounds in pdc_ids.h (incl. the silent warm-up and control rounds)
MAX_PROBE_MASK = 65535
MAX_LISTENER_ID = 65535
VERSION = "0.3.2"           # mirrors PDCFIXER_VERSION_STR in pdc_version.h (bump both + CHANGELOG.md)
MAX_VERSION_CODE = 999999   # mirrors kMaxVersionCode in pdc_version.h


def _version_code(v):
    """'1.2.3' -> 10203, the code the listener's 'Listener Version' parameter carries (versionCodeFrom in C++)."""
    nums = [int("".join(c for c in x if c.isdigit()) or "0") for x in (str(v).split(".") + ["0", "0"])[:3]]
    return nums[0] * 10000 + nums[1] * 100 + nums[2]


def _version_str(code):
    return "%d.%d.%d" % (code // 10000, (code // 100) % 100, code % 100)


VERSION_CODE = _version_code(VERSION)
PROBE_ROUND_S = 0.7         # mirrors SidechainProbe::kRoundSec in sidechain_probe.h
TICK_S = 0.1                # Live's schedule_message tick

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
        if int(t) == 1 or _safe_str(t).lower() == "instrument":  # pyright: ignore[reportArgumentType]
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



def _track_linear_gain(track):
    """Best-effort linear mixer gain for a track (0.0 if muted/un-soloed, else volume fader gain)."""
    try:
        if bool(getattr(track, "mute", False)) or bool(getattr(track, "muted_via_solo", False)):
            return 0.0
        md = getattr(track, "mixer_device", None)
        vol = getattr(md, "volume", None) if md is not None else None
        if vol is None:
            return 1.0
        val = float(getattr(vol, "value", 0.85))
        if val <= 0.0001:
            return 0.0
        if hasattr(vol, "str_for_value"):
            s = _safe_str(vol.str_for_value(val)).lower().replace("db", "").strip()
            if "inf" in s:
                return 0.0
            try:
                db = float(s)
                return max(0.0, min(2.0, 10.0 ** (db / 20.0)))
            except Exception:
                pass
        # Live's default fader puts 0 dB at 0.85 and +6 dB at 1.0
        if val >= 0.85:
            db = (val - 0.85) / 0.15 * 6.0
            return max(0.0, min(2.0, 10.0 ** (db / 20.0)))
        return max(0.0, min(1.0, (val / 0.85) ** 3.0))
    except Exception:
        return 1.0


def _effective_mix_gain(node):
    """Linear gain of a track's signal at the Master: its own and every enclosing group's mute / solo /
    fader; 0 when the output never reaches the Master (Ext. Out, Sends Only)."""
    if node.entry["isMaster"]:
        return 0.0
    g = 1.0
    cur = node.track
    seen = set()
    while cur is not None and g > 0.0:
        k = _obj_key(cur)
        if not k or k in seen:
            break
        seen.add(k)
        out_name = _safe_str(getattr(getattr(cur, "output_routing_type", None), "display_name", "")).strip().lower()
        if _routes_out_of_live(cur) or out_name == "sends only":
            return 0.0
        g *= _track_linear_gain(cur)
        cur = getattr(cur, "group_track", None)
    return max(0.0, min(2.0, g))


def _null_delays(model):
    """Per track: samples Live's PDC delays its Chain End's INPUT before the Master, relative to the latest
    track (the constant cancels). At the End input a track carries out(node) minus the End's own pad: the
    unreported latency the End reports is real latency inside the chain, so it stays. Whatever the End adds
    itself (pad, bar wrap) is delayed on its output and reported to Live, so it cancels for its own residual."""
    ends_in = {}
    for node in model.nodes:
        if not node.entry["isMaster"]:
            ends_in[node.key] = model.out(node) - model.p.get(node.key, 0)
    latest = max(ends_in.values()) if ends_in else 0
    return dict((k, max(0, min(MAX_NULL_DELAY, latest - v))) for k, v in ends_in.items())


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
            elif pn == "probe rounds":
                out["probeRounds"] = p
            elif pn == "probe code":
                out["probeCode"] = p
            elif pn == "probe result":
                out["probeResult"] = p
            elif pn == "listener id":
                out["listenerId"] = p
            elif pn == "probe key":
                out["probeKey"] = p
            elif pn == "listener version":
                out["listenerVersion"] = p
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


def _listener_version(dev):
    """Version code of a listener's running build; 0 when it has no 'Listener Version' parameter (Live restored
    an instance saved before v0.3.2 with its old parameter list: AUTO ADD LISTENERS replaces it)."""
    p = _param_map(dev).get("listenerVersion")
    if p is None:
        return 0
    return max(0, _param_samples(p, MAX_VERSION_CODE))


# Listener state only the sidechain probe can rebuild: an upgraded listener takes it over from the one it replaces
# (everything else is rewritten by the next scan).
_CARRIED_PARAMS = ("listenerId", "probeKey")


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
        self.plan = {}  # _plan_track() result, set right after construction in _build_model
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
        self.p = dict((n.key, int(0)) for n in nodes)   # Chain End (key-side) pads
        self.q = {}                                  # (track_key, tc_index) -> Sync Point delay
        self.listener_params = {}
        self.warnings = []
        self.aligned = 0
        self.drifting = 0
        self.pad_by_track = {}
        self._upstream_cache = {}
        self.probe_ids = {}   # device key -> Listener ID of its probed key's Chain End (saved on the Sync Point)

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
                        self.listener_params[lk] = {"pos": POS_SYNC, "manual": seg_lom, "pre": 0, "align": 0, "mode": 0,
                                                    "probeKey": 0}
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
                        "probeKey": self.probe_ids.get(_obj_key(tc_dev), 0),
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


class PDCFixerControlSurface(ControlSurface):  # pyright: ignore[reportGeneralTypeIssues]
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
        # Chain End key -> Listener ID, re-asserted if Live resets a fresh plug-in (see _ensure_listener_ids)
        self._listener_ids = {}
        # Sidechain probe results: device key -> (key track, key End Listener ID); _probe_done holds every
        # device this session's probe tested (its result, even "no key", wins over a Probe Key saved earlier)
        self._probed = {}
        self._probe_done = set()
        self._probe_warnings = []
        self._probe = None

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
        out.setdefault("version", VERSION)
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
            return {"ok": True, "version": VERSION, "status": self._status,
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
        self._probe_stop_params()
        self._probe = None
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
        self._listener_ids = {}
        self._probed = {}
        self._probe_done = set()
        self._probe_warnings = []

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

    def _version_warnings(self, model):
        """Listeners not on this Remote Script's version: saved before v0.3.2 (no 'Listener Version' parameter:
        AUTO ADD LISTENERS replaces them) or running another plug-in build (the installer wasn't rerun)."""
        old = 0
        other = set()
        for node in model.nodes:
            for d in node.plan["cls"]["all"]:
                code = _listener_version(d)
                if code == 0:
                    old += 1
                elif code != VERSION_CODE:
                    other.add(code)
        out = []
        if other:
            out.append("PDCFixer Listener plug-in is v%s but the Remote Script is v%s: run the installer again "
                       "and restart Live." % ("/".join(_version_str(c) for c in sorted(other)), VERSION))
        if old:
            out.append("%d PDCFixer Listener(s) are older than v%s: click AUTO ADD LISTENERS to upgrade them." % (
                old, VERSION))
        return out

    def _carry_listener_state(self, old, new):
        """An upgraded listener keeps the replaced one's Listener ID and Probe Key."""
        om = _param_map(old)
        nm = _param_map(new)
        for name in _CARRIED_PARAMS:
            src = om.get(name)
            dst = nm.get(name)
            if src is None or dst is None:
                continue
            norm = _get_param_norm(src)
            if norm >= 0.0:
                _set_param_norm(dst, norm)
        lid = self._listener_ids.pop(_obj_key(old), None)
        if lid:
            self._listener_ids[_obj_key(new)] = lid

    def _ensure_listener_ids(self, entries):
        """Every Chain End gets a stable, unique Listener ID: a Sync Point saves its probed key as that ID."""
        ends = []
        for e in entries:
            cls = _classify_listeners(list(getattr(e["track"], "devices", []) or []), self._intended)
            if cls["end"] is not None:
                ends.append(cls["end"])
        used = set()
        pending = []
        for d in ends:
            p = _param_map(d).get("listenerId")
            if p is None:
                continue
            k = _obj_key(d)
            cur = _param_samples(p, MAX_LISTENER_ID)
            want = self._listener_ids.get(k)
            if want and want not in used:
                if cur != want:
                    _set_samples(p, want, MAX_LISTENER_ID)  # Live reset a fresh listener: re-assert
                used.add(want)
            elif cur > 0 and cur not in used:
                self._listener_ids[k] = cur
                used.add(cur)
            else:
                pending.append((k, p))  # new, or a duplicated track's copy
        for k, p in pending:
            lid = random.randint(1, MAX_LISTENER_ID)
            while lid in used:
                lid = random.randint(1, MAX_LISTENER_ID)
            used.add(lid)
            self._listener_ids[k] = lid
            _set_samples(p, lid, MAX_LISTENER_ID)

    def _sidechain_keys(self, entries):
        """Keys the LOM can't show: Audio To routing plus keys found by the sidechain probe (this session's
        results, else the Probe Key saved on the Sync Point in front of the plug-in). Returns
        (device key -> [(key track, tap)], device key -> key End Listener ID)."""
        ext = _collect_ext_keys([e["track"] for e in entries])
        by_id = {}
        for e in entries:
            for d in list(getattr(e["track"], "devices", []) or []):
                if _is_pdc_listener(d):
                    lid = _param_samples(_param_map(d).get("listenerId"), MAX_LISTENER_ID)
                    if lid > 0 and lid not in by_id:
                        by_id[lid] = e["track"]
        ids = {}
        for e in entries:
            devs = list(getattr(e["track"], "devices", []) or [])
            for i, d in enumerate(devs):
                if not _is_pdc_listener(d):
                    continue
                pk = _param_samples(_param_map(d).get("probeKey"), MAX_LISTENER_ID)
                if pk <= 0 or pk not in by_id:
                    continue
                nxt = next((x for x in devs[i + 1:] if not _is_pdc_listener(x)), None)
                if nxt is None:
                    continue
                dk = _obj_key(nxt)
                if dk in self._probe_done or dk in ext:
                    continue
                ext[dk] = [(by_id[pk], "Post FX")]
                ids[dk] = pk
        live = set(_obj_key(e["track"]) for e in entries)
        for dk, (trk, lid) in self._probed.items():
            if dk not in ext or dk in ids:
                if _obj_key(trk) in live:
                    ext[dk] = [(trk, "Post FX")]
                    ids[dk] = lid
        return ext, ids

    def _build_model(self, mode, relayout):
        song = self.song()
        entries = self._all_entries()
        if not self._is_inserting:
            self._ensure_listener_ids(entries)
        ext_keys, probe_ids = self._sidechain_keys(entries)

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
        model.probe_ids = probe_ids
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
                if "probeKey" in lp:
                    _set_samples(pm.get("probeKey"), lp["probeKey"], MAX_LISTENER_ID)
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
        null_delays = _null_delays(model)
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
            gain_q = int(round(_effective_mix_gain(node) * 10000.0))
            codes = [_listener_version(d) for d in cls["all"]]
            rows.append({"trackId": node.key, "name": t_name, "type": status, "samples": own,
                         "ch": int(node.channel), "gainQ": gain_q, "nullDelay": null_delays.get(node.key, 0),
                         "lv": min(codes) if codes else -1})
            if not e["isMaster"] and not e["isGroup"]:
                scan_max_lat = max(scan_max_lat, model.out(node))

        ordered = [r for r in rows if r["type"] != "NONE"] + [r for r in rows if r["type"] == "NONE"]
        warnings = self._version_warnings(model) + list(model.warnings) + list(self._probe_warnings)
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

        ext_keys, probe_ids = self._sidechain_keys(self._all_entries())
        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        steps = []
        end_total = 0
        start_total = 0
        sync_total = 0
        upgrade_total = 0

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
            # Live restores a saved plug-in with the parameters it had when the set was saved, so listeners from
            # before v0.3.2 never show 'Listener Version' (nor, before v0.2.4, the probe parameters): replace them
            # (same role; the layout re-places them; Listener ID and Probe Key carry over).
            for d in cls["all"]:
                if _listener_version(d) == 0:
                    pos = self._intended.get(_obj_key(d), _listener_position(d))
                    steps.append({"track": tr, "role": {POS_START: "start", POS_SYNC: "sync"}.get(pos, "end"),
                                  "replace": d})
                    upgrade_total += 1

        if not steps:
            self._status = "All audio tracks already have PDCFixer Listener VST3!"
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status
            return res
        if upgrade_total:
            # A replaced Sync Point sits at the chain's end until the layout moves it, where its saved Probe Key
            # matches nothing: keep the keys found so far for this session so the layout still aligns them.
            for dk, lid in probe_ids.items():
                if dk in ext_keys and ext_keys[dk]:
                    self._probed.setdefault(dk, (ext_keys[dk][0][0], lid))

        self._insert_steps = steps
        self._insert_end_total = end_total
        self._insert_start_total = start_total
        self._insert_sync_total = sync_total
        self._insert_upgrade_total = upgrade_total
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
                old = step.get("replace")
                if old is not None:
                    self._carry_listener_state(old, added[-1])
                    for i, x in enumerate(list(getattr(tr, "devices", []))):
                        if _same(x, old):
                            tr.delete_device(i)
                            break
                    self._intended.pop(_obj_key(old), None)
            _layout_track(song, tr, self._sidechain_keys(self._all_entries())[0], self._intended)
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
        if getattr(self, "_insert_upgrade_total", 0):
            status += " Upgraded %d older listener(s)." % self._insert_upgrade_total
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
        # Wait ~1.2s when playback was just stopped so latent plug-ins (linear-phase EQ, limiters)
        # completely drain their internal buffers before the first ping impulse fires.
        drain_ticks = 12 if self._resume_playback else 3
        self.schedule_message(drain_ticks, self._run_next_ping_step)
        return {"ok": True, "busy": True, "status": self._status}

    def _run_next_ping_step(self):
        if not self._is_pinging:
            return
        if not self._ping_devices:
            if self._probe is None and self._probe_begin():
                return  # the sidechain probe runs next and finishes the ping
            self._finish_ping()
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


    def _finish_ping(self, notes=None):
        self._is_pinging = False
        mode = getattr(self, "_ping_mode", 0)
        bypass = getattr(self, "_ping_bypass", 0)
        if self._probed:
            # A probed plug-in needs a Sync Point in front of it: add it right away
            model = self._build_model(mode, relayout=False)
            if any(_obj_key(d) in self._probed for n in model.nodes for d in n.plan["missing"]):
                res = self._cmd_auto_insert(with_start=False, mode=mode, bypass=bypass)
                if res.get("busy"):
                    self._write_response(seq=max(0, self._last_seq), payload=res)
                    return
        res = self._cmd_scan(mode=mode, bypass=bypass)
        if notes:
            self._status = "Sidechain probe: %s." % "; ".join(notes)
            res["status"] = self._status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()

    # ---- sidechain probe (runs at the end of PING ALL) ------------------------------
    def _probe_begin(self):
        """Plans the probe. False when there's nothing to test (no plug-in with a hidden key) or the
        listeners are too old to probe."""
        self._probe = None
        model = self._build_model(getattr(self, "_ping_mode", 0), relayout=False)
        ext_keys = self._sidechain_keys(self._all_entries())[0]
        master_end = None
        keys = []    # (node, Chain End, Listener ID): every track that could key something
        ducked = []  # (node, devices with a hidden key)
        for node in model.nodes:
            cls = node.plan["cls"]
            if node.entry["isMaster"]:
                master_end = cls["end"]
                continue
            if cls["end"] is None:
                continue
            if not _routes_out_of_live(node.track):  # an Ext. Out track never bursts (it would be heard)
                keys.append((node, cls["end"],
                             _param_samples(_param_map(cls["end"]).get("listenerId"), MAX_LISTENER_ID)))
            if cls["start"] is not None:
                hidden = _probe_hidden_devices(node.devs, cls, ext_keys)
                if hidden:
                    ducked.append((node, hidden))
        if not ducked or not keys:
            return False
        if master_end is None or _param_map(master_end).get("probeRounds") is None:
            self._probe_warnings = ["Sidechain probe skipped: Master needs an up-to-date End listener "
                                    "(AUTO ADD) so the test bursts never reach the speakers."]
            return False
        if any(_param_map(d).get("probeRounds") is None for n in model.nodes for d in n.plan["cls"]["all"]):
            self._probe_warnings = ["Sidechain probe needs v0.3.0 listeners: click AUTO ADD LISTENERS once to "
                                    "upgrade the older ones."]
            return False
        song = self.song()
        if not getattr(song, "solo_in_place", True) and any(
                getattr(t, "solo", False) for t in list(song.tracks) + list(song.return_tracks)):
            self._probe_warnings = ["Sidechain probe skipped: a track is soloed in Cue mode, so the test bursts "
                                    "could reach the headphones. Unsolo and PING ALL again."]
            return False
        rounds, weight, codes = _probe_codes(len(keys))
        if rounds + 2 > MAX_PROBE_ROUNDS:
            self._probe_warnings = ["Sidechain probe skipped: too many tracks (%d)." % len(keys)]
            return False
        self._probe_warnings = []
        self._probe = {"model": model, "keys": keys, "ducked": ducked, "all_ducked": list(ducked),
                       "phase": 1, "found": {}, "pending": {}, "warn": []}
        self._probe_run(list(range(len(keys))), rounds, weight, codes)
        return True

    def _probe_listeners(self):
        out = []
        if self._probe is None:
            return out
        for node in self._probe["model"].nodes:
            cls = node.plan["cls"]
            for d in (cls["start"], cls["end"]):
                if d is not None:
                    out.append(d)
        return out

    def _probe_run(self, key_idx, rounds, weight, codes):
        pr = self._probe
        if pr is None or not self._is_pinging:
            return
        pr.update({"idx": key_idx, "rounds": rounds, "weight": weight, "codes": codes})
        # Round 0 is a silent warm-up (chains settle on the test noise, reverbs fill up), so code bit b plays in
        # round b + 1; the last round is the silent control round.
        code_of = dict((_obj_key(pr["keys"][i][1]), codes[j] << 1) for j, i in enumerate(key_idx))
        listeners = self._probe_listeners()
        for d in listeners:
            _set_samples(_param_map(d).get("probeCode"), code_of.get(_obj_key(d), 0), MAX_PROBE_MASK)
        for d in listeners:  # codes first, then the start trigger
            _set_samples(_param_map(d).get("probeRounds"), rounds + 2, MAX_PROBE_ROUNDS)
        secs = (rounds + 2) * PROBE_ROUND_S
        pr["ready_at"] = self._probe_clock() + secs + 0.4  # Live's ticks aren't exactly TICK_S
        self._status = "Probing sidechains: %d track(s) at once in %d round(s) (~%.0f s)..." % (
            len(key_idx), rounds + 2, secs)
        self.schedule_message(int(math.ceil(secs / TICK_S)) + 4, self._probe_collect)

    def _probe_clock(self):
        return time.time()

    def _probe_stop_params(self):
        if self._probe is not None:
            for d in self._probe_listeners():
                _set_samples(_param_map(d).get("probeRounds"), 0, MAX_PROBE_ROUNDS)

    def _probe_collect(self):
        pr = self._probe
        if pr is None:
            return
        if not self._is_pinging:  # STOP
            self._probe_stop_params()
            self._probe = None
            return
        if self._probe_clock() < pr.get("ready_at", 0):
            self.schedule_message(2, self._probe_collect)
            return
        results = dict((n.key, _param_samples(_param_map(n.plan["cls"]["end"]).get("probeResult"), MAX_PROBE_MASK))
                       for n, _h in pr["ducked"])
        self._probe_stop_params()
        self._log("sidechain probe phase %d: %d round(s), codes %s, results %s" % (
            pr["phase"], pr["rounds"],
            dict((_safe_str(getattr(pr["keys"][i][0].track, "name", "")), pr["codes"][j])
                 for j, i in enumerate(pr["idx"])),
            dict((_safe_str(getattr(n.track, "name", "")), results[n.key] >> 1 if results[n.key] >= 0 else -1)
                 for n, _h in pr["ducked"])))
        retest = set()
        for node, _hidden in pr["ducked"]:
            obs = results[node.key]
            if obs < 0:
                continue
            obs >>= 1  # drop the warm-up round
            own = [j for j, i in enumerate(pr["idx"]) if pr["keys"][i][0].key == node.key]
            found, problem = _probe_decode(obs, pr["rounds"], pr["weight"], pr["codes"], own)
            keys = [pr["idx"][j] for j in found]
            tname = _safe_str(getattr(node.track, "name", ""))
            if problem == "unstable":
                pr["warn"].append("Sidechain probe: '%s' changes level by itself (LFO / modulation?) - not tested."
                                  % tname)
            elif problem == "ambiguous" and pr["phase"] == 1 and keys:
                pr["pending"][node.key] = keys
                retest.update(keys)
            elif problem == "ambiguous":
                pr["warn"].append("Sidechain probe: '%s' gave an unclear result - run PING ALL again." % tname)
            elif keys:
                pr["found"][node.key] = keys
        if retest and len(retest) + 2 <= MAX_PROBE_ROUNDS:
            # Re-test only the candidates, one per round (still all chains at once)
            idx = sorted(retest)
            pr["phase"] = 2
            pr["ducked"] = [(n, h) for n, h in pr["ducked"] if n.key in pr["pending"]]
            self.schedule_message(3, lambda: self._probe_run(idx, len(idx), 1, [1 << j for j in range(len(idx))]))
            return
        self._probe_finish()

    def _probe_finish(self):
        pr = self._probe
        self._probe = None
        if pr is None:
            return
        notes = []
        for _node, hidden in pr["all_ducked"]:
            for d in hidden:
                self._probe_done.add(_obj_key(d))
                self._probed.pop(_obj_key(d), None)
        ext_keys = self._sidechain_keys(self._all_entries())[0]
        for node, hidden in pr["all_ducked"]:
            keys = pr["found"].get(node.key)
            if not keys:
                continue
            tname = _safe_str(getattr(node.track, "name", ""))
            # A dip from a key this track already uses (Live's Compressor, Audio To) is that device's doing
            known = set()
            for d in node.devs:
                for src, _tap in _sidechain_sources(d) + list(ext_keys.get(_obj_key(d), [])):
                    known.add(_obj_key(src))
            keys = [k for k in keys if pr["keys"][k][0].key not in known]
            if not keys:
                continue
            if len(keys) > 1:
                pr["warn"].append("Sidechain probe: %d tracks key '%s' - can't tell which plug-in each one drives."
                                  % (len(keys), tname))
                continue
            key_node, _key_end, lid = pr["keys"][keys[0]]
            dev, guessed = _probe_pick_device(hidden)
            self._probed[_obj_key(dev)] = (key_node.track, lid)
            notes.append("'%s' on '%s' is keyed from '%s'" % (
                _dev_name(dev), tname, _safe_str(getattr(key_node.track, "name", ""))))
            if guessed:
                pr["warn"].append("Sidechain probe: several plug-ins on '%s' could be keyed - assumed '%s'."
                                  % (tname, _dev_name(dev)))
        self._probe_warnings = pr["warn"]
        self._finish_ping(notes)


def create_instance(c_instance):
    return PDCFixerControlSurface(c_instance)
