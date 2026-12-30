from __future__ import absolute_import, division, unicode_literals

from .constants import CONTROL_NAME, LISTENER_NAME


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


def _instrument_has_sound(dev):
    """True when an instrument device has a sound loaded (skips empty racks and Simplers with no sample)."""
    if not _is_instrument_device(dev):
        return False
    if getattr(dev, "can_have_chains", False):
        for ch in list(getattr(dev, "chains", []) or []):
            non = [x for x in list(getattr(ch, "devices", []) or []) if not _is_pdc_listener(x)]
            idx = _find_instrument_index(non)
            if idx >= 0 and _instrument_has_sound(non[idx]):
                return True
        return False
    try:
        if hasattr(dev, "sample") and not bool(getattr(dev, "multi_sample_mode", False)):
            return getattr(dev, "sample", None) is not None
    except Exception:
        pass
    return True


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


def _listeners_inside(devs):
    """[(chain, listener)] of our listeners inside the racks of a chain."""
    out = []
    for d in devs:
        for ch in _rack_chains(d) if not _is_pdc_listener(d) else ():
            inner = list(getattr(ch, "devices", []) or [])
            out += [(ch, x) for x in inner if _is_pdc_listener(x)] + _listeners_inside(inner)
    return out


def _device_lists(devs):
    """`devs` itself and the device list of every rack chain inside it."""
    yield devs
    for d in devs:
        if not _is_pdc_listener(d):
            for ch in _rack_chains(d):
                for sub in _device_lists(list(getattr(ch, "devices", []) or [])):
                    yield sub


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


def _live_latency(devices):
    """What Live delays the end of this chain by: like _sum_devices_latency, with our own listeners."""
    total = 0
    for dev in devices:
        if _is_pdc_listener(dev):
            try:
                total += max(0, int(getattr(dev, "latency_in_samples", 0) or 0))
            except Exception:
                pass
        else:
            total += _device_latency(dev)
    return total


def _sum_devices_latency(devices):
    total = 0
    for dev in devices:
        total += _device_latency(dev)
    return total
