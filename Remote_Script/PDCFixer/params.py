from __future__ import absolute_import, division, unicode_literals

from .constants import (
    LONG_TOLERANCE, MAX_LONG_UNREPORTED, MAX_MATCH_COUNT, MAX_PING_UNREPORTED, MAX_VERSION_CODE, VERSION_CODE,
)
from .lom import _safe_str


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
            elif pn == "phase fix":
                out["phaseFix"] = p
            elif pn == "switch delay":
                out["switchDelay"] = p
            elif pn == "held ahead":
                out["heldAhead"] = p
            elif pn == "long latency":
                out["longLat"] = p
            elif pn == "match count":
                out["matchCount"] = p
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


def _needs_upgrade(dev):
    """True for a listener Live restored with an older parameter list although this build is running: before v0.3.2
    without 'Listener Version', before v0.4.2 without 'Phase Fix', before v0.4.3 without 'Held Ahead',
    before v0.4.4 without 'Long Latency'. Replacing it is the only way to get them."""
    code = _listener_version(dev)
    if code == 0:
        return True
    pm = _param_map(dev)
    return code == VERSION_CODE and ("phaseFix" not in pm or "heldAhead" not in pm or "longLat" not in pm)


def _phase_fix_on(dev):
    return _get_param_norm(_param_map(dev).get("phaseFix")) >= 0.5


def _long_allowed(end):
    """Hidden latency above the normal limit that the user confirmed for this Chain End's track (0 = none)."""
    return max(0, _param_samples(_param_map(end).get("longLat"), MAX_LONG_UNREPORTED))


def _most_hidden(end):
    """The most hidden latency a ping of this track may claim. More could be an echo, and isn't used."""
    allowed = _long_allowed(end)
    return max(MAX_PING_UNREPORTED, allowed + LONG_TOLERANCE if allowed else 0)


# Listener state no scan can rebuild: an upgraded listener takes it over from the one it replaces
# (everything else is rewritten by the next scan).
_CARRIED_PARAMS = ("listenerId", "probeKey", "phaseFix", "longLat")


def _listener_position(dev):
    p = _param_map(dev).get("position")
    if p is None:
        return None
    norm = _get_param_norm(p)
    if norm < 0.0:
        return None
    return int(round(norm * 2.0))


def _match_count(listener):
    """Goes up when it has a result of a ping; -1: a listener too old to have it."""
    return _param_samples(_param_map(listener).get("matchCount"), MAX_MATCH_COUNT)
