"""Requests from PDCFixer Control: reading them (req.json), handing them out and answering (resp.json)."""
from __future__ import absolute_import, division, unicode_literals

import json
import os
import time

from .constants import AUTO_SOLVE_INTERVAL_S, VERSION
from .ipc import _atomic_write_json
from .lom import _dev_name, _device_latency, _is_pdc_listener, _is_pdc_master, _listeners_inside, _obj_key, _safe_str
from .params import _get_param_norm
from .sidechain import _cycle_bars, _device_class, _is_synced_ducker


class RequestServer(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _write_response(self, seq, payload):
        out = dict(payload)
        out.setdefault("version", VERSION)
        out["readSet"] = self._settings.read_set
        out["seq"] = int(seq)
        out["ts"] = int(time.time() * 1000)
        self._last_resp = out
        self._last_hb_ts = time.time()
        try:
            _atomic_write_json(self._resp_path, out)
        except Exception:
            pass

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
                if seq != self._last_seq and not self._stale_request(req):
                    self._last_seq = seq
                    try:
                        sr = float(req.get("sr", 0) or 0)
                        if sr > 8000.0:
                            self._sample_rate = sr
                    except Exception:
                        pass
                    try:
                        if self._spot_defers(req):
                            resp = dict(self._last_resp, ok=True, busy=self._is_pinging, status=self._status)
                        else:
                            self._remember_auto_state(req)
                            resp = self._handle_request(req)
                    except Exception as exc:
                        resp = {"ok": False, "error": _safe_str(exc)}
                    self._write_response(seq=seq, payload=resp)
                    return

        now = time.time()
        if self._mixer_dirty:
            self._flush_mixer_gains()
        if self._spot_deferred is not None and not self._spot_guarded():
            mode, bypass = self._spot_deferred
            self._spot_deferred = None
            # The switches themselves win: the report that automation set them back may have been lost
            p_mode, p_bypass = self._control_switches()
            self._auto_state = (mode if p_mode is None else int(_get_param_norm(p_mode) >= 0.5),
                                bypass if p_bypass is None else int(_get_param_norm(p_bypass) >= 0.5))
            self._last_solve_ts = 0.0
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

    @staticmethod
    def _stale_request(req):
        """PDCFixer Control stamps what it sends without a window and doesn't wait for: written while this script
        wasn't running (an earlier Live session), it must not change today's set."""
        try:
            return "ts" in req and abs(time.time() - float(req["ts"]) / 1000.0) > 120.0
        except Exception:
            return True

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
                auto_ping=bool(req.get("auto_ping", True)),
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
        if cmd == "set_phase_fix":
            return self._cmd_set_phase_fix(int(req.get("track_id", 0)), bool(req.get("on", False)),
                                           mode=int(req.get("mode", 0)), bypass=int(req.get("bypass", 0)))
        if cmd == "set_long_latency":
            return self._cmd_set_long_latency(int(req.get("track_id", 0)), int(req.get("samples", 0)),
                                              mode=int(req.get("mode", 0)), bypass=int(req.get("bypass", 0)))
        if cmd == "set_read_set":
            return self._cmd_set_read_set(req.get("on") is True, mode=int(req.get("mode", 0)),
                                          bypass=int(req.get("bypass", 0)))
        if cmd == "describe":
            return self._cmd_describe()
        if cmd == "meters":
            return self._cmd_meters()
        return {"ok": False, "error": "unknown cmd: " + cmd}

    def _describe_device(self, d):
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
        elif (_is_pdc_master(d) or _device_class(d).startswith(("autopan", "autofilter"))
              or _is_synced_ducker(d)):
            item["class"] = _device_class(d)
            item["synced"] = [bool(_is_synced_ducker(d)), _cycle_bars(d)]
            item["values"] = dict((_safe_str(getattr(prm, "name", "")), _safe_str(prm.str_for_value(prm.value)))
                                  for prm in list(getattr(d, "parameters", []) or [])
                                  if hasattr(prm, "str_for_value"))
        inside = [dict(self._describe_device(x), chain=_safe_str(getattr(ch, "name", "")))
                  for ch, x in _listeners_inside([d])]
        if inside:
            item["inside"] = inside
        return item

    def _cmd_meters(self):
        """Read-only diagnostics: every track's output meter (0..1, Live holds a peak for a second)."""
        levels = []
        for e in self._all_entries():
            try:
                levels.append([_safe_str(e["track"].name), round(float(e["track"].output_meter_level), 4)])
            except Exception:
                pass  # MIDI tracks have no audio meter
        return {"ok": True, "levels": levels, "busy": bool(self._is_inserting or self._is_pinging)}

    def _cmd_describe(self):
        """Read-only diagnostics: every track's device chain with raw listener parameter values."""
        tracks = [{"name": _safe_str(getattr(e["track"], "name", "")),
                   "devices": [self._describe_device(d) for d in list(getattr(e["track"], "devices", []) or [])]}
                  for e in self._all_entries()]
        song = self.song()
        return {"ok": True, "tracks": tracks, "status": self._status,
                "beat": round(float(getattr(song, "current_song_time", 0.0) or 0.0), 2),
                "playing": bool(getattr(song, "is_playing", False))}
