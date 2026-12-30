from __future__ import absolute_import, division, unicode_literals

import math

from .constants import MAX_NULL_DELAY
from .layout import _is_time_based
from .lom import _dev_name, _is_pdc_listener, _is_pdc_master, _obj_key, _rack_chains, _safe_str
from .params import _get_param_norm
from .sidechain import _output_bus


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


def _crossfader_gain(track, master_track):
    """Linear gain from Live's A/B crossfader (constant-power curve: 0 dB at center, -inf at opposite end)."""
    if master_track is None:
        return 1.0
    try:
        md = getattr(track, "mixer_device", None)
        assign = getattr(md, "crossfade_assign", 1) if md is not None else 1
        if assign not in (0, 2):  # 1 = unassigned
            return 1.0
        mmd = getattr(master_track, "mixer_device", None)
        xf_param = getattr(mmd, "crossfader", None) if mmd is not None else None
        if xf_param is None:
            return 1.0
        xf = max(-1.0, min(1.0, float(getattr(xf_param, "value", 0.0))))
        if assign == 0:  # A
            return 1.0 if xf <= 0.0 else max(0.0, math.cos(xf * (math.pi * 0.5)))
        return 1.0 if xf >= 0.0 else max(0.0, math.cos((-xf) * (math.pi * 0.5)))
    except Exception:
        return 1.0


def _track_stereo_matrix(track, master_track=None):
    """2x2 stereo gain matrix (gLL, gLR, gRL, gRR) for one track stage:
    outL = gLL * inL + gLR * inR, outR = gRL * inL + gRR * inR.
    Handles mute/solo, volume fader, stereo balance pan, split-stereo pan, and A/B crossfader."""
    vol = _track_linear_gain(track)
    if vol <= 0.0:
        return (0.0, 0.0, 0.0, 0.0)
    vol *= _crossfader_gain(track, master_track)
    if vol <= 0.0:
        return (0.0, 0.0, 0.0, 0.0)

    try:
        md = getattr(track, "mixer_device", None)
        if md is None:
            return (vol, 0.0, 0.0, vol)
        pan_mode = int(getattr(md, "panning_mode", 0) or 0)
        if pan_mode == 1:
            # Split Stereo Pan: each input channel pans independently from -1 (50L) to +1 (50R)
            lp = getattr(md, "left_split_stereo", None)
            rp = getattr(md, "right_split_stereo", None)
            l_val = max(-1.0, min(1.0, float(getattr(lp, "value", -1.0)))) if lp is not None else -1.0
            r_val = max(-1.0, min(1.0, float(getattr(rp, "value", 1.0)))) if rp is not None else 1.0
            th_l = (l_val + 1.0) * (math.pi * 0.25)
            th_r = (r_val + 1.0) * (math.pi * 0.25)
            return (
                vol * max(0.0, math.cos(th_l)),
                vol * max(0.0, math.cos(th_r)),
                vol * max(0.0, math.sin(th_l)),
                vol * max(0.0, math.sin(th_r)),
            )
        # Default Stereo Balance mode: active side stays at 0 dB, opposite side attenuates linearly to 0
        pan_p = getattr(md, "panning", None)
        pan = max(-1.0, min(1.0, float(getattr(pan_p, "value", 0.0)))) if pan_p is not None else 0.0
        g_l = 1.0 if pan <= 0.0 else max(0.0, 1.0 - pan)
        g_r = 1.0 if pan >= 0.0 else max(0.0, 1.0 + pan)
        return (vol * g_l, 0.0, 0.0, vol * g_r)
    except Exception:
        return (vol, 0.0, 0.0, vol)


def _mat_mul(b, a):
    """2x2 matrix product B @ A where a stage B follows a stage A."""
    return (
        b[0] * a[0] + b[1] * a[2],
        b[0] * a[1] + b[1] * a[3],
        b[2] * a[0] + b[3] * a[2],
        b[2] * a[1] + b[3] * a[3],
    )


def _effective_mix_matrix(node, master_track=None):
    """Effective 2x2 stereo gain matrix (gLL, gLR, gRL, gRR) of a track's signal at the Master:
    composes its own and every following group's / 'Audio To' bus track's mute / solo / fader / pan / crossfader;
    all zeros when the output never reaches the Master (Master, Ext. Out, Sends Only, a sidechain input)."""
    if node.entry["isMaster"]:
        return (0.0, 0.0, 0.0, 0.0)
    m = (1.0, 0.0, 0.0, 1.0)
    cur = node.track
    seen = set()
    try:
        while cur is not None and any(x > 0.0 for x in m):
            k = _obj_key(cur)
            if not k or k in seen:
                break
            seen.add(k)
            kind, nxt = _output_bus(cur, master_track)
            if kind == "none":
                return (0.0, 0.0, 0.0, 0.0)
            m = _mat_mul(_track_stereo_matrix(cur, master_track), m)
            cur = nxt
    except Exception:
        return (0.0, 0.0, 0.0, 0.0)  # a track that was just deleted
    return tuple(max(0.0, min(2.0, x)) for x in m)


def _effective_mix_gain(node, master_track=None):
    """Scalar summary of effective mix gain (kept for backward compatibility)."""
    m = _effective_mix_matrix(node, master_track)
    return max(0.0, min(2.0, 0.5 * (m[0] + m[3] + m[1] + m[2])))


def _track_delay(model, node):
    """Track Delay of a track and of the groups / busses it plays through: it arrives later (or earlier) by that."""
    total, seen = 0, set()
    while node is not None and node.key not in seen and not node.entry["isMaster"]:
        seen.add(node.key)
        total += model.track_delays.get(node.key, 0)
        node = next((n for n in model.nodes if model.track_delays and node.key in n.children), None)
    return int(round(total))


def _null_delays(model):
    """Per track: samples Live's PDC delays its Chain End's INPUT before the Master, relative to the latest
    track (the constant cancels). At the End input a track carries out(node) minus the End's own pad: the
    unreported latency the End reports is real latency inside the chain, so it stays. Whatever the End adds
    itself (pad, bar wrap) is delayed on its output and reported to Live, so it cancels for its own residual."""
    ends_in = {}
    for node in model.nodes:
        if not node.entry["isMaster"]:
            ends_in[node.key] = model.out(node) - model.p.get(node.key, 0) - _track_delay(model, node)
    latest = max(ends_in.values()) if ends_in else 0
    return dict((k, max(0, min(MAX_NULL_DELAY, latest - v))) for k, v in ends_in.items())


def _send_linear_gain(send_param):
    """Best-effort linear gain for one Live mixer send knob (0.0 at -inf, 1.0 at 0 dB)."""
    if send_param is None:
        return 0.0
    try:
        val = float(getattr(send_param, "value", 0.0))
        if val <= 0.0001:
            return 0.0
        if hasattr(send_param, "str_for_value"):
            s = _safe_str(send_param.str_for_value(val)).lower().replace("db", "").strip()
            if "inf" in s:
                return 0.0
            try:
                db = float(s)
                return max(0.0, min(2.0, 10.0 ** (db / 20.0)))
            except Exception:
                pass
        return max(0.0, min(1.0, val ** 3.0))
    except Exception:
        return 0.0


def _device_enabled(dev):
    try:
        for p in list(getattr(dev, "parameters", []) or []):
            if _safe_str(getattr(p, "name", "")).strip().lower() == "device on":
                return _get_param_norm(p) >= 0.5
    except Exception:
        pass
    return True


def _is_transparent_gain_device(dev):
    """True when a device adds no non-linear/time-based/spectral processing (listeners, bypassed FX, Utility)."""
    if _is_pdc_listener(dev) or _is_pdc_master(dev) or not _device_enabled(dev):
        return True
    cls = _safe_str(getattr(dev, "class_name", ""))
    if cls == "StereoGain":
        return True
    if getattr(dev, "can_have_chains", False):
        chains = _rack_chains(dev)
        return all(_is_transparent_gain_device(d) for ch in chains for d in list(getattr(ch, "devices", []) or []))
    return False


def _is_linear_return_device(dev):
    """True when a return device is linear/gain/EQ (not time-based delay/reverb and not dynamic/saturator)."""
    if _is_transparent_gain_device(dev):
        return True
    if _is_time_based(dev):
        return False
    cls = _safe_str(getattr(dev, "class_name", ""))
    if cls in ("Eq8", "FilterEQ3", "ChannelEq"):
        return True
    nm = (_dev_name(dev) + " " + _safe_str(getattr(dev, "class_display_name", ""))).lower()
    if any(k in nm for k in ("eq", "gain", "trim", "utility")) and not any(
            bad in nm for bad in ("dynamic", "comp", "limit", "sat", "dist", "drive", "crush")):
        return True
    if getattr(dev, "can_have_chains", False):
        chains = _rack_chains(dev)
        return all(_is_linear_return_device(d) for ch in chains for d in list(getattr(ch, "devices", []) or []))
    return False


def _is_linear_return(track):
    try:
        devs = list(getattr(track, "devices", []) or [])
        return all(_is_linear_return_device(d) for d in devs)
    except Exception:
        return False


def _group_has_nontransparent_devices(node, master_track=None):
    """True if a group or bus track after this one holds enabled non-transparent audio FX (P0-3)."""
    try:
        cur = node.track if node.entry.get("isGroup") else _output_bus(node.track, master_track)[1]
        seen = set()
        while cur is not None:
            k = _obj_key(cur)
            if not k or k in seen:
                break
            seen.add(k)
            for d in list(getattr(cur, "devices", []) or []):
                if not _is_transparent_gain_device(d):
                    return True
            cur = _output_bus(cur, master_track)[1]
    except Exception:
        pass
    return False


def _send_null_routes(node, returns, null_delays, master_track=None, pre=(), off=()):
    """P0-2: computes linear return send contributions ([delay, gLQ, gRQ, gLRQ, gRLQ], max 4)
    and whether any active send targets a non-linear / time-based return track. off: see _reaches_ext_out."""
    if node.entry.get("isMaster") or not returns:
        return [], False
    try:
        sends = list(getattr(getattr(node.track, "mixer_device", None), "sends", []) or [])
    except Exception:
        sends = []
    if not sends:
        return [], False
    track_own = _track_stereo_matrix(node.track, master_track)
    if not any(x > 0.0 for x in track_own) and not any(pre):
        return [], False
    routes = []
    has_nonlinear = False
    for idx, send_p in enumerate(sends):
        if idx >= len(returns):
            break
        ret_node = returns[idx]
        if ret_node.key == node.key or (node.key, idx) in off:
            continue
        sg = _send_linear_gain(send_p)
        if sg <= 0.0:
            continue
        ret_mat = _effective_mix_matrix(ret_node, master_track)
        # A pre-fader send leaves before the fader, pan and mute
        comb = ret_mat if idx < len(pre) and pre[idx] else _mat_mul(ret_mat, track_own)
        if not any(x > 0.0 for x in comb):
            continue
        if not _is_linear_return(ret_node.track):
            has_nonlinear = True
            continue
        if len(routes) >= 4:
            has_nonlinear = True
            continue
        scaled = tuple(max(0.0, min(2.0, sg * x)) for x in comb)
        if any(x > 0.0 for x in scaled):
            routes.append([
                int(null_delays.get(node.key, 0)),  # sends are aligned: same total delay as the dry path
                int(round(scaled[0] * 10000.0)),
                int(round(scaled[3] * 10000.0)),
                int(round(scaled[1] * 10000.0)),
                int(round(scaled[2] * 10000.0)),
            ])
    return routes, has_nonlinear
