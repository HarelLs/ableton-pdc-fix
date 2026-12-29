from __future__ import absolute_import, division, unicode_literals

from .constants import _GRID_FOR_BARS, MAX_DELAY_SAMPLES, POS_END, POS_START, POS_SYNC
from .lom import (
    _dev_name, _device_latency, _is_pdc_listener, _obj_key, _rack_chains, _safe_str, _same,
    _sum_devices_latency,
)
from .timing import bar_samples, closest_bar_delay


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
        self.sync_raw = {}       # Sync Point key -> samples from the Chain Start to it, as pinged
        self.pingable = True     # see _ping_eligible
        self.ping_rejected = 0   # implausible ping result that was ignored (samples)
        self.sync_tc = {}   # listener key -> index into plan["tcs"]


class LatencyModel(object):
    def __init__(self, nodes, mode, tempo=120.0, sample_rate=48000.0, sig_num=4, sig_den=4, delay_comp=True):
        self.nodes = nodes
        self.by_key = dict((n.key, n) for n in nodes)
        self.mode = 1 if mode else 0
        self.tempo = tempo
        self.sr = sample_rate
        self.sig_num = sig_num
        self.sig_den = sig_den
        self.delay_comp = bool(delay_comp)
        self.p = dict((n.key, int(0)) for n in nodes)   # Chain End (key-side) pads
        self.q = {}                                  # (track_key, tc_index) -> Sync Point delay
        self.listener_params = {}
        self.warnings = []
        self.aligned = 0
        self.drifting = 0
        self.pad_by_track = {}
        self._upstream_cache = {}
        self._loop_edges = set()  # (track, key track) links whose pads would grow forever
        self.tap_places = {}  # (key track, tap) -> place inside its racks (see routes.py)
        self.track_delays = {}  # track key -> samples (as last saved)
        self.probe_ids = {}   # device key -> Listener ID of its probed key's Chain End (saved on the Sync Point)

    # ---- graph helpers ---------------------------------------------------------
    def _bar(self, latency, max_delay, bars):
        return closest_bar_delay(latency, self.tempo, self.sr, self.sig_num, self.sig_den, max_delay, bars)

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
        place = self.tap_places.get((node.key, _safe_str(tap).lower()))
        if place is not None:
            at = self._place_lat(node, place, memo, visiting)
            if at is not None:
                return at, "chain"
        parts = [x.strip().lower() for x in _safe_str(tap).split("|")]
        kind_txt = parts[-1] if parts else ""
        if len(parts) <= 1:
            if "pre" in kind_txt:
                return self._in_lat(node, memo, visiting), "pre"
            return self._out(node, memo, visiting), "post"
        # "<rack> | <chain> | <tap>", "<chain> | <tap>" or "<rack> | <tap>": none of these can be delayed
        name = parts[0]
        chain_name = parts[1] if len(parts) >= 3 else ""
        run = self._in_lat(node, memo, visiting)
        for d in node.devs:
            if _is_pdc_listener(d):
                run += self._listener_delay(node, d)
                continue
            if getattr(d, "can_have_chains", False):
                rack = _dev_name(d).lower() == name
                wanted = chain_name if chain_name else name
                if rack or not chain_name:
                    for ch in _rack_chains(d):
                        if _safe_str(getattr(ch, "name", "")).strip().lower() == wanted:
                            inner = 0 if "pre" in kind_txt else _sum_devices_latency(
                                list(getattr(ch, "devices", []) or []))
                            return run + inner, "chain"
                if rack:
                    return run + (0 if "pre" in kind_txt else _device_latency(d)), "chain"
            run += _device_latency(d)
        return self._out(node, memo, visiting), "chain"

    def _place_lat(self, node, place, memo, visiting):
        """Latency at a place inside the racks of a track: ((rack key, chain number), ...), tap. None: not there."""
        steps, tap = place
        run = self._in_lat(node, memo, visiting)
        devs = node.devs
        for rack, chain_no in steps:
            for d in devs:
                if _obj_key(d) == rack:
                    break
                run += self._listener_delay(node, d) if _is_pdc_listener(d) else _device_latency(d)
            else:
                return None
            chains = _rack_chains(d)
            if chain_no >= len(chains):
                return None
            devs = list(getattr(chains[chain_no], "devices", []) or [])
        return run + (0 if tap == "Pre FX" else _sum_devices_latency(devs))

    # ---- solver ---------------------------------------------------------------
    def _depends(self, key, target, seen):
        """True when `target` feeds `key` through audio routing or sidechain keys."""
        if key in seen:
            return False
        seen.add(key)
        node = self.by_key.get(key)
        if node is None:
            return False
        feeders = list(node.children) + list(node.senders)
        if node.input_src is not None:
            feeders.append(_obj_key(node.input_src[0]))
        for _dev, info in node.plan.get("tcs", []):
            feeders.extend(_obj_key(src) for src, _tap, _prefix in info["sc"])
        return any(k == target or self._depends(k, target, seen) for k in feeders if k != key)

    def _growing_loop_edges(self, before, bumps):
        """Sidechain links on a cycle whose pads were still growing when the solver gave up."""
        found = set()
        for node in self.nodes:
            for t, (_dev, info) in enumerate(node.plan.get("tcs", [])):
                grew = self.q.get((node.key, t), 0) > before.get((node.key, t), 0)
                for src, _tap, _prefix in info["sc"]:
                    sk = _obj_key(src)
                    if sk != node.key and (grew or sk in bumps) and self._depends(sk, node.key, set()):
                        found.add((node.key, sk))
        return found

    def solve(self, max_passes=16):
        self._loop_edges = set()
        for _attempt in range(len(self.nodes) + 1):
            self.p = dict((n.key, 0) for n in self.nodes)
            self.q = {}
            bumps = {}
            before = {}
            for _ in range(max_passes):
                before = self.q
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
            else:
                # Never settled: tracks sidechain each other. Leave those links unaligned and solve again.
                loops = self._growing_loop_edges(before, bumps) - self._loop_edges
                if loops:
                    self._loop_edges |= loops
                    continue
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
            if not self.delay_comp:
                self.warnings.append(
                    "Ableton Live Delay Compensation is OFF: turn it ON in Options for PDCFIX to work.")
            # P0-2: Live disables PDC on a Return routed back into an audio track while sends are active.
            for rn in self.nodes:
                if not rn.entry.get("isReturn") or not rn.senders:
                    continue
                rname = _safe_str(getattr(rn.track, "name", "Return"))
                try:
                    ort = getattr(rn.track, "output_routing_type", None)
                    dst = getattr(ort, "attached_object", None) if ort is not None else None
                    if dst is not None and _obj_key(dst) in self.by_key and _obj_key(dst) != rn.key:
                        dnode = self.by_key[_obj_key(dst)]
                        if not dnode.entry.get("isMaster"):
                            self.warnings.append(
                                "Return '%s' feeds '%s' while sends are active: Live disables PDC on this loop."
                                % (rname, _safe_str(getattr(dst, "name", "Track"))))
                except Exception:
                    pass
                for an in self.nodes:
                    if an.input_src is not None and _obj_key(an.input_src[0]) == rn.key:
                        self.warnings.append(
                            "Return '%s' feeds '%s' while sends are active: Live disables PDC on this loop."
                            % (rname, _safe_str(getattr(an.track, "name", "Track"))))
        for node in self.nodes:
            cls = node.plan["cls"]
            run = self._in_lat(node, memo, visiting)
            seg_lom = 0
            hidden = 0  # hidden latency in front of this place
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
                    run += p + node.unreported - hidden
                    continue
                if node.sync_raw.get(lk, 0) > 0 and pre_start_lom is not None:
                    h = min(node.sync_raw[lk] - (seg_lom - pre_start_lom), node.unreported)
                    if node.unreported - h <= 2:  # two readings of the same thing can differ by a sample or so
                        h = node.unreported
                    if h - hidden > 2 or h == node.unreported > hidden:
                        run += h - hidden
                        hidden = h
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
                    if (node.key, _obj_key(src)) in self._loop_edges:
                        if record:
                            self.warnings.append(
                                "'%s' on '%s' and its key '%s' sidechain each other: no delay lines both up." % (
                                    _dev_name(tc_dev), _safe_str(getattr(node.track, "name", "")),
                                    _safe_str(getattr(src, "name", "key"))))
                        continue
                    lkey, kind = self._key_lat(src, tap, memo, visiting)
                    if lkey is None:
                        continue
                    keys.append((src, tap, prefix, lkey, kind))
                    need = max(need, lkey - (run + prefix))
                q = max(0, need)
                wrap = 0
                # Master stays in Min Latency (mode 0) so the mix and analyzer never lag a bar.
                is_master = bool(node.entry.get("isMaster", False))
                bar_wrap = (self.mode == 1 and info["synced"] is not None and not is_master)
                if bar_wrap:
                    cycle = info.get("bars", 1)
                    bars = cycle if cycle in _GRID_FOR_BARS else 1
                    wrap = self._bar(run + info["synced"] + q, MAX_DELAY_SAMPLES - q, bars)
                    total = run + info["synced"] + q + wrap
                    bar = bar_samples(self.tempo, self.sr, self.sig_num, self.sig_den)
                    whole = bar_samples(self.tempo, self.sr, self.sig_num, self.sig_den, cycle)
                    # (a multiple of the rounded bar can sit a sample off a multiple of the rounded cycle)
                    if record and bar and total % bar == 0 and cycle > 1 and total % whole:
                        self.warnings.append(
                            "'%s' on '%s' repeats every %d bars: only snapped to one bar (%s)." % (
                                _dev_name(tc_dev), _safe_str(getattr(node.track, "name", "")), cycle,
                                "the cycle is longer than the delay buffer at this tempo" if bars > 1
                                else "2- and 4-bar cycles can be snapped"))
                    elif record and bar and total % bar and total % whole:
                        self.warnings.append(
                            "'%s' on '%s' can't be snapped: one bar is longer than the delay buffer at this tempo "
                            "and sample rate." % (_dev_name(tc_dev), _safe_str(getattr(node.track, "name", ""))))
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
                                "'%s' on Master runs %d smp early: Master stays in Min Latency - move it to a "
                                "group or return track to snap it." % (_dev_name(tc_dev), run + info["synced"]))
                    self.listener_params[lk] = {
                        "pos": POS_SYNC, "manual": seg_lom,
                        "pre": max(0, run - seg_lom) + (info["synced"] or 0) if bar_wrap else 0,
                        "align": q, "mode": 1 if bar_wrap else 0,
                        "grid": _GRID_FOR_BARS[bars] if bar_wrap else 0.5,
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
                # P1-3: External Instrument / External Audio Effect 0-latency warning
                for d in node.devs:
                    if _is_pdc_listener(d):
                        continue
                    d_cls = _safe_str(getattr(d, "class_name", "")).lower()
                    d_nm = _dev_name(d).lower()
                    if ("externalinstrument" in d_cls or "external instrument" in d_nm) and _device_latency(d) == 0:
                        self.warnings.append(
                            "'%s' on '%s' reports 0 smp: External Instrument hardware latency is unknown to Live."
                            % (_dev_name(d), _safe_str(getattr(node.track, "name", ""))))
                    elif ("externalaudioeffect" in d_cls or "external audio effect" in d_nm or
                          d_cls == "proxyaudioeffectdevice") and _device_latency(d) == 0:
                        if cls["start"] is None or not node.pingable:
                            self.warnings.append(
                                "'%s' on '%s' reports 0 smp: enable ADD PRE-FX + PING ALL to measure hardware latency."
                                % (_dev_name(d), _safe_str(getattr(node.track, "name", ""))))
        if record:
            self._out_memo = memo
        return new_q, bumps

    def out(self, node):
        memo = getattr(self, "_out_memo", None)
        if memo is None:
            memo = {}
            self._out_memo = memo
        return self._out(node, memo, set())
