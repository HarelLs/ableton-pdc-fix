"""The Control Surface: its state, the latency solve and the listener parameters. The rest of its methods live in the
modules of the classes it inherits from."""
from __future__ import absolute_import, division, unicode_literals

import os
import random
import time

from .constants import (
    LISTENER_NAME, MAX_CHANNELS, MAX_DELAY_SAMPLES, MAX_LISTENER_ID, MAX_LONG_UNREPORTED, MAX_MANUAL_LAT,
    MAX_PHASE_DELAY, MAX_PING_UNREPORTED, POS_START, ROLE_BYPASS, ROLE_END, ROLE_START, VERSION, VERSION_CODE, _POS_NORM,
    _STANDARD_RATES, _version_str,
)
from .ipc import get_ipc_dir
from .layout import _classify_listeners, _layout_track, _ping_eligible, _plan_track, _track_needs_end
from .lom import (
    _device_lists, _is_pdc_listener, _is_pdc_master, _obj_key, _rack_chains, _safe_str, _sum_devices_latency,
)
from .model import LatencyModel, _Node
from .null_monitor import _effective_mix_matrix, _group_has_nontransparent_devices, _null_delays, _send_null_routes
from .params import (
    _get_param_norm, _listener_version, _long_allowed, _most_hidden, _param_map, _param_samples, _phase_fix_on,
    _set_param_norm, _set_samples,
)
from .sidechain import (
    _automated_device, _collect_ext_keys, _hears_its_input, _output_bus, _routing_source, _tap_place, _tc_info,
)
from .switches import SwitchTable
from .auto_insert import AutoInsert
from .mixer_watch import MixerWatch
from .pinging import Pinging
from .probe import SidechainProbe
from .routes import SavedRoutes
from .settings import Settings
from .server import RequestServer
from .spot_search import SpotSearch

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


class PDCFixerControlSurface(MixerWatch, RequestServer, SpotSearch, AutoInsert, Pinging, SidechainProbe, SavedRoutes,
                             ControlSurface):
    def __init__(self, c_instance):
        super(PDCFixerControlSurface, self).__init__(c_instance)
        self._ipc_dir = get_ipc_dir()
        self._req_path = os.path.join(self._ipc_dir, "req.json")
        self._resp_path = os.path.join(self._ipc_dir, "resp.json")
        self._gains_path = os.path.join(self._ipc_dir, "gains.json")
        self._last_seq = -1
        self._last_hb_ts = 0.0
        self._sample_rate = 0.0
        # Live mixer listeners (volume, pan, split-pan, mute, solo, crossfader) push gains.json immediately
        # without waiting for the 2 s solve loop.
        self._mixer_listeners = []
        self._mixer_sig = None
        self._mixer_dirty = False
        self._last_gains_ts = 0.0
        self._last_gains_ms = 0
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
        # (track_key) -> (manual_lat, settled_unreported): suppresses +/-1 smp parameter-readout jitter between solves
        self._settled_unrep = {}

        self._pdc_browser_item = None
        self._insert_steps = []
        self._is_inserting = False
        self._ping_devices = []
        self._is_pinging = False
        self._ping_stage = 0
        self._ping_ahead = None  # see _measure_ahead
        self._ping_probe_after = True  # False while only one track is measured for Phase Fix
        self._resume_playback = False
        # PING ALL looks for the spot in the song where automation lets a ping through (see spots.py).
        # _spot_home: (current_song_time, start_time) to put back while the playhead is away, else None
        self._spot_search = None
        self._spot_checks = {}  # beat found in the saved set -> (search, [FileSpots]) to compare on arrival
        self._spot_home = None
        self._spot_beat = None
        self._spot_active = False  # this PING ALL searched: the Control's reports wait until all of it is done
        self._spot_guard_until = 0.0
        self._spot_deferred = None
        # Hidden latency of tracks whose effects are switched by automation (see switches.py)
        self._switches = SwitchTable(self)
        self._settings = Settings()  # may the saved set be read (see settings.py)
        self._routes_reset()  # wiring only the saved set shows (see routes.py)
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
        self._spot_restore()
        self._switches.detach()
        self._routes_close()
        self._detach_mixer_listeners()
        for p in (self._req_path, self._resp_path, self._gains_path):
            try:
                if os.path.exists(p):
                    os.remove(p)
            except Exception:
                pass
        super(PDCFixerControlSurface, self).disconnect()

    def update_display(self):
        super(PDCFixerControlSurface, self).update_display()
        self._routes_poll()
        self._poll_ipc()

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

    def _cmd_stop(self):
        self._probe_stop_params()
        self._probe = None
        self._is_inserting = False
        self._is_pinging = False
        self._spot_end()
        self._insert_steps = []
        self._ping_devices = []
        self._resume_playback = False
        self._last_solve_ts = 0.0  # what the measurement changed is put back with the next look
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

    def _cmd_set_phase_fix(self, tid, on, mode=0, bypass=0):
        """P1-4: align every frequency of one VAR track (switching it on measures the track again, twice)."""
        if self._is_inserting or self._is_pinging:
            return {"ok": False, "busy": True, "status": "Still busy: wait for it or press STOP."}
        tr = self._find_track_by_id(tid)
        if tr is None:
            return {"ok": False, "error": "track_not_found"}
        end = _classify_listeners(list(getattr(tr, "devices", []) or []), self._intended)["end"]
        p = _param_map(end).get("phaseFix") if end is not None else None
        name = _safe_str(getattr(tr, "name", "Track"))
        if p is None:
            status = "Click AUTO ADD LISTENERS first: the listener on '%s' is from before Phase Fix." % name
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = status
            return res
        if on and any(e["isMaster"] and _obj_key(e["track"]) == _obj_key(tr) for e in self._all_entries()):
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = "Phase Fix lines tracks up with each other: the Main doesn't need it."
            return res
        _set_param_norm(p, 1.0 if on else 0.0)
        if on and not bypass:
            return self._cmd_ping_all(mode=mode, bypass=bypass, only_track=tr,
                                      prefix_status="Phase Fix on '%s'." % name)
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status = "Phase Fix %s on '%s'." % ("on" if on else "off", name)
        return res

    def _cmd_set_long_latency(self, tid, samples, mode=0, bypass=0):
        """P2-1: the user says that this much hidden latency on a track is real (0: take that back)."""
        if self._is_inserting or self._is_pinging:
            return {"ok": False, "busy": True, "status": "Still busy: wait for it or press STOP."}
        tr = self._find_track_by_id(tid)
        if tr is None:
            return {"ok": False, "error": "track_not_found"}
        devs = list(getattr(tr, "devices", []) or [])
        plan = _plan_track(devs, {}, self._intended)
        ends = [d for d in [plan["cls"]["end"]] + [c["cls"]["end"] for c in plan["chains"]] if d is not None]
        params = [p for p in (_param_map(e).get("longLat") for e in ends) if p is not None]
        name = _safe_str(getattr(tr, "name", "Track"))
        if not params:
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status = "Click AUTO ADD LISTENERS first: the listener on '%s' is too old." % name
            return res
        samples = max(0, min(MAX_LONG_UNREPORTED, samples))
        for p in params:
            _set_samples(p, samples, MAX_LONG_UNREPORTED)
        self._settled_unrep.clear()
        if samples and not bypass:  # measured again, so an echo that isn't the same twice is noticed
            return self._cmd_ping_all(mode=mode, bypass=bypass, only_track=tr,
                                      prefix_status="%d smp of hidden latency confirmed on '%s'." % (samples, name))
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status = "'%s' %s." % (
            name, "is fixed by %d smp once BYPASS is off" % samples if samples else "keeps the timing that Live knows about")
        return res

    def _cmd_set_read_set(self, on, mode=0, bypass=0):
        """READ .ALS: may the script read the saved set? Off also forgets what it knows from there."""
        saved = self._settings.set_read_set(on)
        self._routes_close()
        self._routes_reset()
        status = ("READ .ALS on: the saved set is read on this computer only, and never changed." if on else
                  "READ .ALS off: your saved set is not opened any more. PING ALL finds hidden sidechains without it.")
        if not saved:
            status += " This couldn't be stored, so it only holds until Live is closed."
        if self._is_inserting or self._is_pinging:
            return dict(self._last_resp, ok=True, busy=True, status=self._status)
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status = status
        return res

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
            for d in node.listeners():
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

    def _ensure_listener_ids(self, entries):
        """Every Chain End gets a stable, unique Listener ID: a Sync Point saves its probed key as that ID."""
        ends = []
        for e in entries:
            devs = list(getattr(e["track"], "devices", []) or [])
            plan = _plan_track(devs, {}, self._intended)
            if plan["cls"]["end"] is not None:
                ends.append(plan["cls"]["end"])
            for c in plan["chains"]:
                if c["cls"]["end"] is not None:
                    ends.append(c["cls"]["end"])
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
            for devs in _device_lists(list(getattr(e["track"], "devices", []) or [])):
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
        self._routes_apply(ext, ids)
        live = set(_obj_key(e["track"]) for e in entries)
        for dk, (trk, lid) in self._probed.items():
            if dk not in ext or dk in ids:
                if _obj_key(trk) in live:
                    ext[dk] = [(trk, "Post FX")]
                    ids[dk] = lid
        return ext, ids

    def _tapped_chains(self, entries, ext_keys):
        """(device key -> _tc_info of every device, track key -> the chains in its racks a sidechain listens at)"""
        known = {}
        tapped = {}
        for e in entries:
            for d in list(getattr(e["track"], "devices", []) or []):
                _tc_info(d, ext_keys, known)
        for src, tap in set((src, tap) for info in known.values() for src, tap, _p, _by in info["sc"] if "|" in tap):
            steps, certain = _tap_place(src, tap, self._saved_taps)
            if certain and "pre" not in tap.split("|")[-1].lower():  # Pre FX is heard before our listener
                tapped.setdefault(_obj_key(src), set()).add(steps)
        return known, tapped

    def _sidechain_key_tracks(self, entries, known):
        """Track keys that key a sidechain (directly, or by playing into a group / bus tapped Pre FX)."""
        song = self.song()
        master_track = getattr(song, "master_track", None) if song is not None else None
        by_key = dict((_obj_key(e["track"]), e) for e in entries)
        children = {}
        for e in entries:
            if e["isMaster"] or e["isReturn"]:
                continue
            tr = e["track"]
            try:
                grp = getattr(tr, "group_track", None)
                kind, bus = _output_bus(tr, master_track)
                if kind == "master":
                    grp = None
                elif kind == "track":
                    grp = bus
                if grp is not None and _obj_key(grp) in by_key:
                    children.setdefault(_obj_key(grp), []).append(_obj_key(tr))
                if _hears_its_input(tr):
                    src = _routing_source(getattr(tr, "input_routing_type", None),
                                          getattr(tr, "input_routing_channel", None))
                    if src is not None and _obj_key(src[0]) in by_key and _obj_key(src[0]) != _obj_key(tr):
                        children.setdefault(_obj_key(tr), []).append(_obj_key(src[0]))
            except Exception:
                pass
        need = set()
        todo = []
        for info in known.values():
            for src, tap, _p, _by in info["sc"]:
                sk = _obj_key(src)
                if "pre" in _safe_str(tap).split("|")[-1].lower():
                    todo.extend(children.get(sk, ()))
                else:
                    need.add(sk)
        while todo:
            k = todo.pop()
            if k not in need:
                need.add(k)
                todo.extend(children.get(k, ()))
        return need

    def _has_unresolved_hidden(self, entries, known):
        """True when any device has a hidden sidechain key not yet resolved by the saved set or a probe."""
        for e in entries:
            for devs in _device_lists(list(getattr(e["track"], "devices", []) or [])):
                for d in devs:
                    if getattr(d, "can_have_chains", False) or _is_pdc_listener(d) or _is_pdc_master(d):
                        continue
                    dk = _obj_key(d)
                    if known.get(dk, {}).get("hidden") and dk not in self._saved_keys and dk not in self._probe_done:
                        return True
        return False

    def _track_delays(self):
        """Track key -> Track Delay in samples, as last saved."""
        sr = self._sample_rate if self._sample_rate > 8000.0 else 48000.0
        return dict((k, v if in_samples else v * sr / 1000.0) for k, (v, in_samples) in self._saved_delays.items())

    def _read_unreported(self, end, settle_key):
        """(unreported, rejected) read from a pingable Chain End's Measured / Manual Latency parameters."""
        ep = _param_map(end)
        meas = _param_samples(ep.get("measuredLat"), MAX_MANUAL_LAT)
        manual = _param_samples(ep.get("manualLat"), MAX_MANUAL_LAT)
        if meas > 0 and manual >= 0 and meas > manual:
            # Phase Fix reports the delay it adds as part of the measured latency
            if meas - manual <= _most_hidden(end) + (MAX_PHASE_DELAY if _phase_fix_on(end) else 0):
                raw_unrep = meas - manual
                prev = self._settled_unrep.get(settle_key)
                if prev is not None and prev[0] == manual and abs(raw_unrep - prev[1]) <= 1:
                    return prev[1], 0
                self._settled_unrep[settle_key] = (manual, raw_unrep)
                return raw_unrep, 0
            return 0, meas - manual
        self._settled_unrep.pop(settle_key, None)
        return 0, 0

    def _build_model(self, mode, relayout):
        song = self.song()
        entries = self._all_entries()
        if not self._is_inserting:
            self._ensure_listener_ids(entries)
        ext_keys, probe_ids = self._sidechain_keys(entries)
        known, tapped = self._tapped_chains(entries, ext_keys)

        nodes = []
        non_master = sum(1 for e in entries if not e["isMaster"])
        next_ch = min(non_master, MAX_CHANNELS - 1) + 1
        track_idx = 0
        for entry in entries:
            if entry["isMaster"]:
                ch = MAX_CHANNELS
            else:
                track_idx += 1
                ch = min(track_idx, MAX_CHANNELS - 1)
            if relayout and (not self._is_inserting):
                _layout_track(song, entry["track"], ext_keys, self._intended, known, tapped.get(_obj_key(entry["track"]), ()))
            node = _Node(entry, ch)
            node.plan = _plan_track(node.devs, ext_keys, self._intended, known, tapped.get(node.key, ()))
            node.pingable = _ping_eligible(entry, node.devs, node.plan["cls"])
            end = node.plan["cls"]["end"]
            if end is not None and node.plan["cls"]["start"] is not None and node.pingable:
                node.unreported, node.ping_rejected = self._read_unreported(end, node.key)
            else:
                self._settled_unrep.pop(node.key, None)
            starts_ends = set(_obj_key(x) for x in (node.plan["cls"]["start"], end) if x is not None)
            for c in node.plan["chains"]:
                c_start, c_end = c["cls"]["start"], c["cls"]["end"]
                for x in (c_start, c_end):
                    if x is not None:
                        starts_ends.add(_obj_key(x))
                if c_start is not None or c_end is not None:
                    if next_ch < MAX_CHANNELS:
                        c["channel"] = next_ch
                        next_ch += 1
                    else:
                        c["channel"] = 0
                settle_key = (node.key, c["steps"])
                if c_end is not None and c_start is not None and c["pingable"] and c["channel"] > 0:
                    unrep, rej = self._read_unreported(c_end, settle_key)
                    node.chain_unrep[_obj_key(c_end)] = unrep
                    if rej > node.ping_rejected:
                        node.ping_rejected = rej
                else:
                    self._settled_unrep.pop(settle_key, None)
            for d in node.listeners():
                if _obj_key(d) not in starts_ends:
                    node.sync_raw[_obj_key(d)] = _param_samples(_param_map(d).get("measuredLat"), MAX_MANUAL_LAT)
            nodes.append(node)

        by_key = dict((n.key, n) for n in nodes)
        returns = [n for n in nodes if n.entry["isReturn"]]
        master = [n for n in nodes if n.entry["isMaster"]]
        master_track = getattr(song, "master_track", None) if song is not None else None
        for n in nodes:
            if n.entry["isMaster"] or n.entry["isReturn"]:
                continue
            try:
                grp = getattr(n.track, "group_track", None)
                kind, bus = _output_bus(n.track, master_track)
                if kind == "master":
                    grp = None  # a grouped track routed straight to the Master skips its group
                elif kind == "track":
                    grp = bus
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
                # Live tells only the knob. A return waits for another one with an enabled send to it at any knob.
                sends = list(getattr(getattr(n.track, "mixer_device", None), "sends", []) or [])
                for idx, s in enumerate(sends):
                    if idx < len(returns) and returns[idx].key != n.key and self._saved_sends.get((n.key, idx), True) and (
                            _get_param_norm(s) > 0.0 or (n.entry["isReturn"] and (n.key, idx) in self._saved_sends)):
                        returns[idx].senders.append(n.key)
            except Exception:
                pass
            try:
                if (not n.entry["isReturn"]) and _hears_its_input(n.track):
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
        delay_comp = getattr(song, "delay_compensation", True) if song is not None else True
        model = LatencyModel(nodes, mode, tempo, self._sample_rate_guess(nodes), num, den, delay_comp=delay_comp,
                             saved_taps=self._saved_taps)
        model.probe_ids = probe_ids
        model.track_delays = self._track_delays()
        model.solve()
        # Remember every listener's identity (also prunes deleted devices); _push_listener_params then
        # re-asserts any parameter Live has reset.
        self._intended = dict((k, v["pos"]) for k, v in model.listener_params.items())
        return model

    def _push_listener_params(self, model, bypass):
        for node in model.nodes:
            for d in node.listeners():
                lp = model.listener_params.get(_obj_key(d))
                if lp is None:
                    continue
                pm = _param_map(d)
                ch = lp.get("ch") or node.channel
                ch_norm = float(max(1, ch) - 1) / float(MAX_CHANNELS - 1)
                if bypass:
                    role = ROLE_BYPASS
                elif lp["pos"] == POS_START:
                    # A passthrough Start is not registered on the channel, so the End ignores any stale
                    # (echo / reverb) ping stored in the set and keeps Live's own latency figures.
                    role = ROLE_START if lp.get("pingable", node.pingable) else ROLE_BYPASS
                else:
                    role = ROLE_END
                _set_param_norm(pm.get("position"), _POS_NORM[lp["pos"]])
                _set_param_norm(pm.get("channel"), ch_norm)
                # (while measuring, nothing waits for a bar: see _unwrap_sync_points)
                _set_param_norm(pm.get("mode"), 1.0 if lp["mode"] and not self._is_pinging else 0.0)
                _set_param_norm(pm.get("grid"), lp.get("grid", 0.5))
                if lp["pos"] != POS_START:
                    _set_samples(pm.get("manualLat"), lp["manual"], MAX_MANUAL_LAT)
                    _set_samples(pm.get("preLat"), lp["pre"], MAX_MANUAL_LAT)
                    # (inside a rack Live would hold back the other chains, but not the ping)
                    hold = 0 if self._is_pinging and lp.get("inside") else lp["align"]
                    _set_samples(pm.get("alignDelay"), hold, MAX_DELAY_SAMPLES)
                if "probeKey" in lp:
                    _set_samples(pm.get("probeKey"), lp["probeKey"], MAX_LISTENER_ID)
                _set_param_norm(pm.get("role"), role)

    def _cmd_scan(self, mode=0, bypass=0, with_returns=True, with_master=True, skip_groups=False):
        self._last_solve_ts = time.time()
        model = self._build_model(mode, relayout=True)
        self._last_model = model
        self._push_listener_params(model, bypass)
        self._sync_mixer_listeners(model)
        self._switches.sync(model)

        rows = []
        on_count = 0
        ping_count = 0
        miss_count = 0
        scan_max_lat = 0
        null_delays = _null_delays(model)
        returns = [n for n in model.nodes if n.entry["isReturn"]]
        all_entries = [n.entry for n in model.nodes]
        known = self._tapped_chains(all_entries, self._sidechain_keys(all_entries)[0])[0]
        key_tracks = self._sidechain_key_tracks(all_entries, known)
        probe_keys = self._has_unresolved_hidden(all_entries, known)
        extra_warnings = []
        song = self.song()
        master_track = getattr(song, "master_track", None) if song is not None else None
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
                chain_pinged = any(c["pingable"] and c["channel"] > 0 and c["cls"]["start"] is not None
                                   and c["cls"]["end"] is not None for c in node.plan["chains"])
                status = "PING" if ((cls["start"] is not None and node.pingable) or chain_pinged) else "LOM"
                if status == "PING":
                    ping_count += 1
            else:
                status = "NONE"
                if _track_needs_end(e, node.plan["non"], key_tracks, probe_keys):
                    miss_count += 1
            own = model.own_by_track.get(node.key, _sum_devices_latency(node.devs) + node.unreported)
            g_ll, g_lr, g_rl, g_rr = _effective_mix_matrix(node, master_track)
            gain_lq = int(round(g_ll * 10000.0))
            gain_rq = int(round(g_rr * 10000.0))
            gain_lrq = int(round(g_lr * 10000.0))
            gain_rlq = int(round(g_rl * 10000.0))
            gain_q = int(round(0.5 * (gain_lq + gain_rq)))
            send_routes, nonlinear_send = _send_null_routes(node, returns, null_delays, master_track, self._saved_pre,
                                                            self._sends_off())
            group_nontransparent = _group_has_nontransparent_devices(node)
            rack_unrep = max(list(node.chain_unrep.values()) or [0])
            has_unrep = node.unreported > 0 or rack_unrep > 0
            child_unrep = any(
                model.by_key.get(ck) is not None and (
                    model.by_key[ck].unreported > 0 or any(model.by_key[ck].chain_unrep.values()))
                for ck in node.children
            )
            approx_null = bool(
                (has_unrep and (group_nontransparent or nonlinear_send))
                or rack_unrep > 0
                or (e["isGroup"] and group_nontransparent and child_unrep)
            )
            if has_unrep and nonlinear_send:
                extra_warnings.append("'%s' sends to a non-linear/time-based return (send path not nulled)." % raw_name)
            if has_unrep and group_nontransparent and not e["isGroup"]:
                extra_warnings.append("NULL on '%s' is approximate (group track holds audio FX)." % raw_name)
            elif rack_unrep > 0:
                extra_warnings.append("NULL on '%s' is approximate (hidden latency inside a rack)." % raw_name)
            codes = [_listener_version(d) for d in node.listeners()]
            row = {"trackId": node.key, "name": t_name, "type": status, "samples": own,
                   "ch": int(node.channel), "gainQ": gain_q, "gainLQ": gain_lq, "gainRQ": gain_rq,
                   "gainLRQ": gain_lrq, "gainRLQ": gain_rlq, "nullDelay": null_delays.get(node.key, 0),
                   "lv": min(codes) if codes else -1}
            if approx_null:
                row["approx"] = True
            if cls["end"] is not None and _phase_fix_on(cls["end"]):
                row["phaseFix"] = True
                auto = _automated_device(node.devs)
                if auto:
                    extra_warnings.append("'%s': '%s' is automated. Phase Fix only fits the setting it was measured at." % (
                        raw_name, auto))
            best_unrep = max(node.unreported, rack_unrep)
            all_ends = [d for d in [cls["end"]] + [c["cls"]["end"] for c in node.plan["chains"]] if d is not None]
            if node.ping_rejected:
                row["long"] = node.ping_rejected
            elif best_unrep > MAX_PING_UNREPORTED and any(_long_allowed(d) for d in all_ends):
                row["long"], row["longOn"] = best_unrep, True
            if send_routes:
                row["sends"] = send_routes
            rows.append(row)
            if not e["isMaster"] and not e["isGroup"]:
                scan_max_lat = max(scan_max_lat, model.out(node))

        ordered = [r for r in rows if r["type"] != "NONE"] + [r for r in rows if r["type"] == "NONE"]
        if sum(1 for n in model.nodes for d in n.devs if _is_pdc_master(d)) > 1:
            extra_warnings.insert(0, "More than one PDCFixer Control: keep only the one on the Master.")
        warnings = self._version_warnings(model) + list(model.warnings) + extra_warnings + list(self._probe_warnings)
        for node in model.nodes:
            if node.ping_rejected:
                warnings.append("'%s' arrives %d smp later than Live knows - not used: is it latency or an echo? See LONG." % (
                    _safe_str(getattr(node.track, "name", "")), node.ping_rejected))
        if on_count == 0 and (not self._is_inserting):
            self._status = "Click AUTO ADD LISTENERS to insert PDCFixer Listener across tracks."
        elif not self._is_inserting and (not self._is_pinging):
            if bypass:
                self._status = "BYPASS ON (0-latency passthrough)"
            else:
                base = "Synced (MAX LATENCY)." if mode else "Synced (MIN LATENCY - 0 extra delay)."
                if model.aligned:
                    base = "%s %d sidechain key(s) sample-aligned." % (base, model.aligned)
                if warnings:
                    base = "%s %s" % (base, warnings[0])
                elif model.drifting:
                    base = "%s %d tempo-synced ducker(s) drift in MIN LATENCY mode: use MAX LATENCY." % (base, model.drifting)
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
