# Ableton Live MIDI Remote Script for PDCFixer (Live 11 & Live 12, macOS & Windows)
# Runs 100% inside Ableton's main thread using portless per-user local file IPC (0700):
# - No exposed TCP/UDP ports, no firewall prompts, no admin/root, no Accessibility prompts.
# - Direct browser.load_item() + song.move_device() Auto-Add without Cmd+C/Cmd+V.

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


def _is_pdc_listener(dev):
    try:
        nm = _safe_str(getattr(dev, "name", "")).strip()
        return nm == "PDCFixer" or nm == "PDC Fixer"
    except Exception:
        return False


def _is_pdc_master(dev):
    try:
        nm = _safe_str(getattr(dev, "name", "")).strip()
        return nm == "PDCFixer Master"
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


def _sum_devices_latency(devices):
    total = 0
    for dev in devices:
        try:
            if _is_pdc_listener(dev) or _is_pdc_master(dev):
                continue
            if getattr(dev, "can_have_chains", False):
                max_c = 0
                for ch in list(getattr(dev, "chains", [])):
                    c_lat = _sum_devices_latency(list(getattr(ch, "devices", [])))
                    if c_lat > max_c:
                        max_c = c_lat
                for rch in list(getattr(dev, "return_chains", [])):
                    r_lat = _sum_devices_latency(list(getattr(rch, "devices", [])))
                    if r_lat > max_c:
                        max_c = r_lat
                total += max_c
            else:
                lat = int(getattr(dev, "latency_in_samples", 0) or 0)
                if lat > 0:
                    total += lat
        except Exception:
            pass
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


def _set_param_norm(p, norm01, force=False):
    if p is None:
        return
    try:
        mn = float(getattr(p, "min", 0.0))
        mx = float(getattr(p, "max", 1.0))
        clamped = max(0.0, min(1.0, float(norm01)))
        target = mn + clamped * (mx - mn)
        cur = float(getattr(p, "value", target))
        if force or abs(cur - target) > 1e-5:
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


def _reposition_pdc_on_track(song, track):
    try:
        devs = list(track.devices)
        if len(devs) <= 1:
            return
        pdc_indices = [i for i, d in enumerate(devs) if _is_pdc_listener(d)]
        if not pdc_indices:
            return

        end_idx = pdc_indices[-1]
        end_dev = devs[end_idx]
        if end_idx != len(devs) - 1:
            try:
                song.move_device(end_dev, track, len(devs))
            except Exception:
                try:
                    song.move_device(end_dev, track, len(devs) - 1)
                except Exception:
                    pass
            devs = list(track.devices)
            if len(devs) > 1 and devs[-1] != end_dev:
                try:
                    song.move_device(end_dev, track, len(devs))
                except Exception:
                    pass

        if len(pdc_indices) >= 2:
            devs = list(track.devices)
            start_dev = None
            start_idx = -1
            for j, d in enumerate(devs):
                if d != end_dev and _is_pdc_listener(d):
                    start_dev = d
                    start_idx = j
                    break
            if start_dev is not None:
                inst_idx = _find_instrument_index(devs)
                desired_idx = (inst_idx + 1) if inst_idx >= 0 else 0
                if start_idx != desired_idx:
                    move_target = (desired_idx + 1) if start_idx < desired_idx else desired_idx
                    move_target = max(0, min(len(devs), move_target))
                    try:
                        song.move_device(start_dev, track, move_target)
                    except Exception:
                        pass
    except Exception:
        pass


class PDCFixerControlSurface(ControlSurface):
    def __init__(self, c_instance):
        super(PDCFixerControlSurface, self).__init__(c_instance)
        self._ipc_dir = get_ipc_dir()
        self._req_path = os.path.join(self._ipc_dir, "req.json")
        self._resp_path = os.path.join(self._ipc_dir, "resp.json")
        self._last_seq = -1
        self._last_hb_ts = 0.0

        self._pdc_browser_item = None
        self._insert_steps = []
        self._is_inserting = False
        self._ping_devices = []
        self._is_pinging = False
        self._ping_stage = 0
        self._resume_playback = False
        self._last_resp = {"ok": True, "seq": 0, "status": "Connected to Ableton Live. Ready.",
                           "maxLat": 0, "onCount": 0, "pingCount": 0, "missCount": 0, "busy": False, "rows": []}
        self._status = "Connected to Ableton Live. Ready."

        self._write_response(seq=0, payload=self._last_resp)
        try:
            self.log_message("PDCFixer Remote Script active (portless IPC: %s)" % self._ipc_dir)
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
            try:
                with open(self._req_path, "r", encoding="utf-8") as f:
                    req = json.load(f)
                try:
                    os.remove(self._req_path)
                except Exception:
                    pass
                seq = int(req.get("seq", 0))
                if seq != self._last_seq:
                    self._last_seq = seq
                    try:
                        resp = self._handle_request(req)
                    except Exception as exc:
                        resp = {"ok": False, "error": _safe_str(exc)}
                    self._write_response(seq=seq, payload=resp)
                    return
            except Exception:
                pass

        # Refresh heartbeat timestamp every 2s so Master VST3 always knows Remote Script is alive
        if time.time() - self._last_hb_ts >= 2.0:
            self._write_response(seq=max(0, self._last_seq), payload=self._last_resp)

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
        try:
            pid = getattr(tr, "_live_ptr", None)
            if pid is not None:
                return int(pid)
        except Exception:
            pass
        return id(tr)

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
            return {"ok": True, "version": "0.2.0", "status": self._status,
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
        return {"ok": False, "error": "unknown cmd: " + cmd}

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
        entries = self._get_target_tracks(True, True, False)
        for entry in entries:
            tr = entry["track"]
            devs = list(getattr(tr, "devices", []))
            pdc_devs = [d for d in devs if _is_pdc_listener(d)]
            if not pdc_devs:
                continue
            end_dev = pdc_devs[-1]
            _set_param_norm(_param_map(end_dev).get("role"), 1.0 if bypass else 0.0)
            if len(pdc_devs) >= 2:
                start_dev = pdc_devs[0]
                _set_param_norm(_param_map(start_dev).get("role"), 1.0 if bypass else 0.5)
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
                    for ch in list(getattr(d, "chains", [])):
                        delete_from_container(ch)
                    for rch in list(getattr(d, "return_chains", [])):
                        delete_from_container(rch)

        for entry in self._get_target_tracks(True, True, False):
            delete_from_container(entry["track"])

        self._status = "Removed %d PDCFixer VST3(s)." % removed[0]
        res = self._cmd_scan(mode=mode, bypass=bypass)
        res["status"] = self._status
        return res

    def _cmd_scan(self, mode=0, bypass=0, with_returns=True, with_master=True, skip_groups=False):
        song = self.song()
        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        rows = []
        on_count = 0
        ping_count = 0
        miss_count = 0

        own_lat_by_id = {}
        parent_by_id = {}

        for i, entry in enumerate(entries):
            tr = entry["track"]
            tid = self._track_id(tr)
            ch_num = MAX_CHANNELS if entry["isMaster"] else min(i + 1, MAX_CHANNELS - 1)
            ch_norm = float(ch_num - 1) / float(MAX_CHANNELS - 1)

            raw_name = _safe_str(getattr(tr, "name", "Track"))
            t_name = ("[MSTR] " + raw_name) if entry["isMaster"] else (
                     ("[RET] " + raw_name) if entry["isReturn"] else (
                     ("[GRP] " + raw_name) if entry["isGroup"] else raw_name))

            devs = list(getattr(tr, "devices", []))
            pdc_devs = [d for d in devs if _is_pdc_listener(d)]

            parent_gid = 0
            if (not entry["isMaster"]) and (not entry["isReturn"]):
                try:
                    grp = getattr(tr, "group_track", None)
                    if grp is not None:
                        parent_gid = self._track_id(grp)
                except Exception:
                    pass

            lom_lat = _sum_devices_latency(devs)
            eff_lat = lom_lat
            status = "NONE"
            end_dev = None

            if pdc_devs:
                needs_repo = (devs[-1] != pdc_devs[-1])
                if (not needs_repo) and len(pdc_devs) >= 2:
                    inst_idx = _find_instrument_index(devs)
                    want_idx = (inst_idx + 1) if inst_idx >= 0 else 0
                    if want_idx < len(devs) and devs[want_idx] != pdc_devs[0]:
                        needs_repo = True
                if needs_repo and (not self._is_inserting):
                    _reposition_pdc_on_track(song, tr)
                    devs = list(getattr(tr, "devices", []))
                    pdc_devs = [d for d in devs if _is_pdc_listener(d)]

                on_count += 1
                has_start = len(pdc_devs) >= 2
                if has_start:
                    ping_count += 1
                status = "PING" if has_start else "LOM"

                end_dev = pdc_devs[-1]
                ep = _param_map(end_dev)
                _set_param_norm(ep.get("role"), 1.0 if bypass else 0.0)
                _set_param_norm(ep.get("channel"), ch_norm)
                # Master bus must stay in Playhead Sync (mode=0) so Snap to Bar never delays Master by 1 bar
                eff_mode = 0.0 if entry["isMaster"] else (1.0 if mode else 0.0)
                _set_param_norm(ep.get("mode"), eff_mode)
                _set_param_norm(ep.get("grid"), 0.5)
                _set_param_norm(ep.get("manualLat"), min(1.0, float(lom_lat) / float(MAX_MANUAL_LAT)))

                if has_start:
                    start_dev = pdc_devs[0]
                    sp = _param_map(start_dev)
                    _set_param_norm(sp.get("role"), 1.0 if bypass else 0.5)
                    _set_param_norm(sp.get("channel"), ch_norm)

                    pre_devs = []
                    for d in devs:
                        if d == start_dev:
                            break
                        pre_devs.append(d)
                    pre_lom = _sum_devices_latency(pre_devs)
                    _set_param_norm(ep.get("preLat"), min(1.0, float(pre_lom) / float(MAX_MANUAL_LAT)))

                    meas_norm = _get_param_norm(ep.get("measuredLat"))
                    if meas_norm >= 0.0:
                        meas_smp = int(round(meas_norm * MAX_MANUAL_LAT))
                        if meas_smp > eff_lat:
                            eff_lat = meas_smp
                else:
                    _set_param_norm(ep.get("preLat"), 0.0)
            else:
                miss_count += 1

            own_lat_by_id[tid] = eff_lat
            parent_by_id[tid] = parent_gid
            rows.append({
                "trackId": tid,
                "name": t_name,
                "type": status,
                "samples": eff_lat,
                "isMaster": entry["isMaster"],
                "isReturn": entry["isReturn"],
                "isGroup": entry["isGroup"],
                "parentGroupId": parent_gid,
                "_endDev": end_dev,
            })

        scan_max_lat = 0
        for row in rows:
            total_path = row["samples"]
            if (not row["isMaster"]) and (not row["isReturn"]):
                cur_p = row["parentGroupId"]
                guard = 0
                while cur_p and guard < 16:
                    total_path += own_lat_by_id.get(cur_p, 0)
                    cur_p = parent_by_id.get(cur_p, 0)
                    guard += 1
            row["pathSamples"] = total_path
            if (not row["isMaster"]) and (not row["isGroup"]) and total_path > scan_max_lat:
                scan_max_lat = total_path

        for row in rows:
            delay_push = max(0, scan_max_lat - row["pathSamples"]) if (mode == 1 and not row["isMaster"] and not row["isGroup"]) else 0
            ed = row.pop("_endDev", None)
            if ed is not None:
                _set_param_norm(_param_map(ed).get("alignDelay"), min(1.0, float(delay_push) / float(MAX_DELAY_SAMPLES)))

        ordered = [r for r in rows if r["type"] != "NONE"] + [r for r in rows if r["type"] == "NONE"]
        if on_count == 0 and (not self._is_inserting):
            self._status = "Click AUTO ADD LISTENERS to insert PDCFixer across tracks."
        elif not self._is_inserting and (not self._is_pinging):
            if bypass:
                self._status = "BYPASS ON (0-latency passthrough)"
            else:
                self._status = "Synced (Snap to Bar)." if mode else "Synced to playhead (0 extra delay)."

        return {
            "ok": True,
            "status": self._status,
            "maxLat": 0 if bypass else int(scan_max_lat),
            "onCount": on_count,
            "pingCount": ping_count,
            "missCount": miss_count,
            "busy": bool(self._is_inserting or self._is_pinging),
            "rows": [{"trackId": r["trackId"], "name": r["name"], "type": r["type"], "samples": r["samples"]} for r in ordered],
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
                    if loadable and nm == "PDCFixer":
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
            self._status = "PDCFixer VST3 not found in Live Browser (rescan plugins in Preferences)."
            return {"ok": False, "error": self._status, "status": self._status}

        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        steps = []
        end_total = 0
        start_total = 0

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
            pdc_count = sum(1 for d in devs if _is_pdc_listener(d))
            if pdc_count == 0:
                steps.append({"track": tr, "role": "end"})
                end_total += 1
                if with_start:
                    steps.append({"track": tr, "role": "start"})
                    start_total += 1
            elif with_start and pdc_count == 1:
                steps.append({"track": tr, "role": "start"})
                start_total += 1

        if not steps:
            self._status = "All audio tracks already have PDCFixer VST3!"
            return self._cmd_scan(mode=mode, bypass=bypass)

        self._insert_steps = steps
        self._insert_end_total = end_total
        self._insert_start_total = start_total
        self._insert_mode = mode
        self._insert_bypass = bypass
        self._is_inserting = True
        self._hold_playback()
        self._status = "Inserting %d PDCFixer VST3(s) via Live Browser..." % len(steps)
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
            song.view.selected_track = tr
            try:
                tr.view.device_insert_mode = 0
            except Exception:
                pass
            browser.load_item(pdc_item)
            _reposition_pdc_on_track(song, tr)
        except Exception as exc:
            self._status = "Insert error: %s" % _safe_str(exc)

        self._status = "Inserting listeners (%d left)..." % len(self._insert_steps)
        self.schedule_message(1, self._run_next_insert_step)

    def _finish_auto_insert(self):
        self._is_inserting = False
        song = self.song()
        try:
            if song is not None and song.master_track is not None:
                song.view.selected_track = song.master_track
        except Exception:
            pass
        self._status = "Inserted %d End + %d Start VST3(s)." % (
            getattr(self, "_insert_end_total", 0), getattr(self, "_insert_start_total", 0))
        res = self._cmd_scan(mode=getattr(self, "_insert_mode", 0), bypass=getattr(self, "_insert_bypass", 0))
        res["status"] = self._status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()

    def _cmd_ping_all(self, with_returns=True, with_master=True, skip_groups=False, mode=0, bypass=0):
        if self._is_inserting:
            return {"ok": False, "error": "busy inserting"}
        if bypass:
            self._status = "Turn BYPASS OFF before running Ping."
            return {"ok": False, "error": self._status, "status": self._status}

        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        ping_devs = []
        for entry in entries:
            tr = entry["track"]
            if (not entry["isMaster"]) and bool(getattr(tr, "mute", False)):
                continue
            pdc_devs = [d for d in list(getattr(tr, "devices", [])) if _is_pdc_listener(d)]
            if len(pdc_devs) >= 2:
                ping_devs.append(pdc_devs[-1])

        if not ping_devs:
            self._status = "No Start+End pairs yet. Enable ADD PRE-FX LISTENERS + AUTO ADD."
            return {"ok": False, "error": self._status, "status": self._status}

        self._ping_devices = ping_devs
        self._ping_mode = mode
        self._ping_bypass = bypass
        self._ping_stage = 0
        self._is_pinging = True
        self._hold_playback()
        self._status = "Pinging %d channel(s)..." % len(ping_devs)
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

        dev = self._ping_devices[0]
        p_ping = _param_map(dev).get("ping")
        if self._ping_stage == 0:
            _set_param_norm(p_ping, 1.0, force=True)
            self._ping_stage = 1
            self.schedule_message(2, self._run_next_ping_step)
        else:
            _set_param_norm(p_ping, 0.0, force=True)
            self._ping_devices.pop(0)
            self._ping_stage = 0
            self.schedule_message(2, self._run_next_ping_step)


def create_instance(c_instance):
    return PDCFixerControlSurface(c_instance)
