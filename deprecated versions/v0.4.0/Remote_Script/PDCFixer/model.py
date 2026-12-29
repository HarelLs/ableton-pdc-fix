from __future__ import absolute_import, division, unicode_literals

from .constants import MAX_DELAY_SAMPLES, POS_END, POS_START, POS_SYNC
from .lom import (
    _dev_name, _device_latency, _is_pdc_listener, _obj_key, _rack_chains, _safe_str, _same,
    _sum_devices_latency,
)
from .timing import closest_bar_delay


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
