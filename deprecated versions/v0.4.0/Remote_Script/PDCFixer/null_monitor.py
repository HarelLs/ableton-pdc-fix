from __future__ import absolute_import, division, unicode_literals

import math

from .constants import MAX_NULL_DELAY
from .lom import _obj_key, _safe_str
from .sidechain import _routes_out_of_live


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
    composes its own and every enclosing group's mute / solo / fader / pan / crossfader;
    all zeros when the output never reaches the Master (Master, Ext. Out, Sends Only)."""
    if node.entry["isMaster"]:
        return (0.0, 0.0, 0.0, 0.0)
    m = (1.0, 0.0, 0.0, 1.0)
    cur = node.track
    seen = set()
    while cur is not None and any(x > 0.0 for x in m):
        k = _obj_key(cur)
        if not k or k in seen:
            break
        seen.add(k)
        out_name = _safe_str(getattr(getattr(cur, "output_routing_type", None), "display_name", "")).strip().lower()
        if _routes_out_of_live(cur) or out_name == "sends only":
            return (0.0, 0.0, 0.0, 0.0)
        stage = _track_stereo_matrix(cur, master_track)
        m = _mat_mul(stage, m)
        cur = getattr(cur, "group_track", None)
    return tuple(max(0.0, min(2.0, x)) for x in m)


def _effective_mix_gain(node, master_track=None):
    """Scalar summary of effective mix gain (kept for backward compatibility)."""
    m = _effective_mix_matrix(node, master_track)
    return max(0.0, min(2.0, 0.5 * (m[0] + m[3] + m[1] + m[2])))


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
