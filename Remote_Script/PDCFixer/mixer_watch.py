"""Follows faders, pans, mutes and sends, and pushes their gains to PDCFixer Control right away (gains.json)."""
from __future__ import absolute_import, division, unicode_literals

import time

from .ipc import _atomic_write_json
from .lom import _obj_key
from .null_monitor import _effective_mix_matrix


class MixerWatch(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _detach_mixer_listeners(self):
        for obj, rem_name, cb in self._mixer_listeners:
            try:
                rem = getattr(obj, rem_name, None)
                if rem is not None:
                    rem(cb)
            except Exception:
                pass
        self._mixer_listeners = []
        self._mixer_sig = None

    def _attach_listener(self, obj, prop_name, cb):
        if obj is None:
            return
        add_name = "add_%s_listener" % prop_name
        rem_name = "remove_%s_listener" % prop_name
        add_fn = getattr(obj, add_name, None)
        if add_fn is None:
            return
        try:
            add_fn(cb)
            self._mixer_listeners.append((obj, rem_name, cb))
        except Exception:
            pass

    def _sync_mixer_listeners(self, model):
        song = self.song()
        master = getattr(song, "master_track", None) if song is not None else None
        sig = tuple(n.key for n in model.nodes) + (_obj_key(master),)
        if sig == self._mixer_sig:
            return
        self._detach_mixer_listeners()
        self._mixer_sig = sig
        cb = self._on_mixer_changed
        seen = set()
        for node in model.nodes:
            cur = node.track
            while cur is not None:
                k = _obj_key(cur)
                if not k or k in seen:
                    break
                seen.add(k)
                self._attach_listener(cur, "mute", cb)
                self._attach_listener(cur, "solo", cb)
                self._attach_listener(cur, "muted_via_solo", cb)
                md = getattr(cur, "mixer_device", None)
                if md is not None:
                    self._attach_listener(getattr(md, "volume", None), "value", cb)
                    self._attach_listener(getattr(md, "panning", None), "value", cb)
                    self._attach_listener(getattr(md, "left_split_stereo", None), "value", cb)
                    self._attach_listener(getattr(md, "right_split_stereo", None), "value", cb)
                    self._attach_listener(md, "panning_mode", cb)
                    self._attach_listener(md, "crossfade_assign", cb)
                    for sp in list(getattr(md, "sends", []) or []):
                        self._attach_listener(sp, "value", cb)
                cur = getattr(cur, "group_track", None)
        if master is not None:
            mmd = getattr(master, "mixer_device", None)
            if mmd is not None:
                self._attach_listener(getattr(mmd, "crossfader", None), "value", cb)

    def _on_mixer_changed(self):
        self._mixer_dirty = True
        now = time.time()
        if now - self._last_gains_ts >= 0.025:
            self._flush_mixer_gains()

    def _flush_mixer_gains(self):
        model = self._last_model
        if model is None:
            self._mixer_dirty = False
            return
        song = self.song()
        master = getattr(song, "master_track", None) if song is not None else None
        entries = []
        by_ch = {}
        for node in model.nodes:
            if node.channel < 1 or node.entry["isMaster"]:
                continue
            g_ll, g_lr, g_rl, g_rr = _effective_mix_matrix(node, master)  # zeros for a deleted track
            q = (int(round(g_ll * 10000.0)), int(round(g_rr * 10000.0)),
                 int(round(g_lr * 10000.0)), int(round(g_rl * 10000.0)))
            if node.overflow:  # a shared channel has no gain of its own
                q = (0, 0, 0, 0)
            entries.append([int(node.channel), q[0], q[1], q[2], q[3]])
            by_ch[int(node.channel)] = q
        # Keep _last_resp rows up to date too
        rows = self._last_resp.get("rows")
        if isinstance(rows, list):
            for r in rows:
                q = by_ch.get(r.get("ch"))
                if q is not None:
                    r["gainLQ"], r["gainRQ"], r["gainLRQ"], r["gainRLQ"] = q
                    r["gainQ"] = int(round(0.5 * (q[0] + q[1])))
        now = time.time()
        ts_ms = max(self._last_gains_ms + 1, int(now * 1000))
        self._last_gains_ms = ts_ms
        self._last_gains_ts = now
        self._mixer_dirty = False
        try:
            _atomic_write_json(self._gains_path, {"ts": ts_ms, "g": entries})
        except Exception:
            pass
