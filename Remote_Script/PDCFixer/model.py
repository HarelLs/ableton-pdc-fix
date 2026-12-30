from __future__ import absolute_import, division, unicode_literals

from .constants import _GRID_FOR_BARS, _GRID_RACK_END, MAX_CHANNELS, MAX_DELAY_SAMPLES, POS_END, POS_START, POS_SYNC
from .lom import (
    _dev_name, _device_latency, _is_instrument_device, _is_pdc_listener, _obj_key, _rack_chains, _safe_str, _same,
)
from .sidechain import _tap_place
from .timing import bar_samples, closest_bar_delay

MAX_PASSES = 24
_FAR = 1 << 40     # a delay longer than everything else: shows what moves along with it
_FX = "fx"         # the place in a chain where "Pre FX" listens: behind the instrument


# -----------------------------------------------------------------------------
# Latency graph + exact sidechain pad solver
# -----------------------------------------------------------------------------
# What Live does (measured in 12.4, sample by sample):
# - a track starts as late as the slowest of the tracks that play into it (a group, an "Audio To" bus);
# - a return, and the Main, start as late as the slowest track of the whole set, whether it sends there or not;
# - a return also waits for every return with an enabled send to it, whatever the knob says;
# - a sidechain hears a track exactly as late as the track is at that place: a tap isn't compensated;
# - in a rack that is the latency up to that place in that chain. Only behind the rack the chains are level.
# So the key and the ducked audio meet when both are equally late at the ducker, and there are two ways to get there:
# a Sync Point in front of the ducker, and a delay between the key and its tap (a Chain End, or a listener at the end
# of the tapped chain). Either can move the other side along with it: _far_apart() finds out how much.

class _Node(object):
    def __init__(self, entry, channel):
        self.entry = entry
        self.track = entry["track"]
        self.key = _obj_key(self.track)
        self.channel = channel
        self.overflow = False  # no channel of its own left: it shares the last one and is not measured
        self.devs = list(getattr(self.track, "devices", []) or [])
        self.plan = {}  # _plan_track() result, set right after construction in _build_model
        self.children = []
        self.senders = []
        self.input_src = None
        self.unreported = 0
        self.chain_unrep = {}    # rack-chain End key -> hidden latency measured in that chain
        self.sync_raw = {}       # Sync Point key -> samples from the Chain Start to it, as pinged
        self.pingable = True     # see _ping_eligible
        self.ping_rejected = 0   # implausible ping result that was ignored (samples)
        self.points = []         # Sync Points and the listeners inside racks, in the order of the audio

    def listeners(self):
        return self.plan["cls"]["all"] + [d for c in self.plan["chains"] for d in c["all"]]


class _Point(object):
    """A listener that can delay, other than a Chain End."""

    def __init__(self, node, dev, chain, tc):
        self.node = node
        self.key = _obj_key(dev)
        self.steps = chain["steps"] if chain is not None else ()  # ((rack key, chain number), ...) around it
        self.tapped = chain is not None and tc is None            # it only delays what a sidechain hears
        self.tc = tc                                              # (device, info) it is in front of
        self.manual = 0                                           # latency Live reports in front of it
        self.hidden = 0                                           # ... and what it doesn't
        self.ping_ch = 0                                          # channel of the Start whose ping passes here
        self.align = 0
        self.bars = 0                                             # waits for the next line of that many bars


class _Tap(object):
    """Where a sidechain listens."""

    def __init__(self, node, kind, steps=(), certain=True):
        self.node = node
        self.kind = kind          # 'pre' | 'post' of a track, 'chain pre' | 'chain' in its racks, 'lost'
        self.steps = steps
        self.certain = certain
        self.hidden = 0
        self.lever_key = None     # the listener that delays just this chain


class LatencyModel(object):
    def __init__(self, nodes, mode, tempo=120.0, sample_rate=48000.0, sig_num=4, sig_den=4, delay_comp=True,
                 saved_taps=None):
        self.nodes = nodes
        self.by_key = dict((n.key, n) for n in nodes)
        self.mode = 1 if mode else 0
        self.tempo = tempo
        self.sr = sample_rate
        self.sig_num = sig_num
        self.sig_den = sig_den
        self.delay_comp = bool(delay_comp)
        self.p = dict((n.key, int(0)) for n in nodes)   # Chain End (key-side) pads
        self.q = {}                                     # _Point key -> its delay
        self.listener_params = {}
        self.warnings = []
        self.aligned = 0
        self.drifting = 0
        self.pad_by_track = {}
        self.own_by_track = {}
        self.saved_taps = saved_taps or {}  # see routes.py
        self.track_delays = {}  # track key -> samples (as last saved)
        self.probe_ids = {}   # device key -> Listener ID of its probed key's Chain End (saved on the Sync Point)
        self._upstream_cache = {}
        self._loose = set()   # (Sync Point, key track, tap) links that would grow forever
        self._memo = {}
        self._taps = {}
        self._feeders = {}
        self._items = {}      # track key -> what its latency consists of, see _compile

    # ---- graph helpers ---------------------------------------------------------
    def _bar(self, latency, max_delay, bars):
        return closest_bar_delay(latency, self.tempo, self.sr, self.sig_num, self.sig_den, max_delay, bars)

    def upstream(self, key):
        """All tracks whose audio flows into this track's input (recursive)."""
        if key not in self._upstream_cache:
            res = set()
            todo = [key]
            while todo:
                node = self.by_key.get(todo.pop())
                if node is None:
                    continue
                feeders = list(node.children) + list(node.senders)
                if node.input_src is not None:
                    feeders.append(_obj_key(node.input_src[0]))
                for fk in feeders:
                    if fk not in res and fk != key:
                        res.add(fk)
                        todo.append(fk)
            self._upstream_cache[key] = res
        return self._upstream_cache[key]

    def feeders(self, node):
        """The tracks whose latency Live waits for in front of this one."""
        if node.key not in self._feeders:
            if node.entry.get("isMaster"):
                keys = [n.key for n in self.nodes]
            elif node.entry.get("isReturn"):
                keys = [n.key for n in self.nodes if not n.entry.get("isMaster") and not n.entry.get("isReturn")
                        and node.key not in self.upstream(n.key)]
                keys += [k for k in node.senders if self.by_key[k].entry.get("isReturn")
                         and node.key not in self.upstream(k)]
            else:
                keys = [k for k in list(node.children) + list(node.senders) if k in self.by_key]
            self._feeders[node.key] = [k for k in keys if k != node.key]
        return self._feeders[node.key]

    # ---- what a track's latency consists of -------------------------------------
    def _compile(self, node, devs, open_racks, chain_ends):
        """[(kind, key, value)]: 'fix' samples that never change, 'end', 'chain_end', 'point' and 'rack'."""
        out = []
        at_fx = next((i + 1 for i, d in enumerate(devs) if _is_instrument_device(d)), 0)
        for i, d in enumerate(devs + [None]):
            if i == at_fx:
                out.append(("fix", _FX, 0))
            if d is None:
                break
            key = _obj_key(d)
            if _is_pdc_listener(d):
                kind = "end" if _same(d, node.plan["cls"]["end"]) else ("chain_end" if key in chain_ends else "point")
                out.append((kind, key, 0))
            elif key in open_racks:
                out.append(("rack", key, [self._compile(node, list(getattr(ch, "devices", []) or []), open_racks,
                                                        chain_ends)
                                          for ch in _rack_chains(d)]))
            else:
                lat = _device_latency(d)
                if lat and out and out[-1][0] == "fix" and out[-1][1] is None:
                    out[-1] = ("fix", None, out[-1][2] + lat)
                elif lat:
                    out.append(("fix", None, lat))
        return out

    def _prepare(self):
        self._taps = {}
        self._items = {}
        self._feeders = {}
        for node in self.nodes:
            tcs = dict((_obj_key(node.plan["assign"][_obj_key(d)]), (d, info)) for d, info in node.plan["tcs"]
                       if _obj_key(d) in node.plan["assign"])
            cls = node.plan["cls"]
            node.points = [_Point(node, d, None, tcs.get(_obj_key(d))) for d in cls["all"]
                           if not _same(d, cls["start"]) and not _same(d, cls["end"])]
            for c in node.plan["chains"]:
                c_cls = c["cls"]
                tcs = dict((_obj_key(c["assign"][_obj_key(d)]), (d, info)) for d, info in c["tcs"]
                           if _obj_key(d) in c["assign"])
                node.points += [_Point(node, d, c, tcs.get(_obj_key(d))) for d in c["all"]
                                if not _same(d, c_cls["start"]) and not _same(d, c_cls["end"])]
        for node in self.nodes:
            if node.input_src is not None:
                self._tap(*node.input_src)
            for pt in node.points:
                for src, tap, _prefix, _by in pt.tc[1]["sc"] if pt.tc is not None else ():
                    self._tap(src, tap)
        for node in self.nodes:
            racks = set(rack for pt in node.points for rack, _no in pt.steps)
            racks |= set(rack for c in node.plan["chains"]
                         if c["cls"]["start"] is not None or c["cls"]["end"] is not None
                         for rack, _no in c["steps"])
            racks |= set(rack for t in self._taps.values() if t is not None and t.node is node for rack, _no in t.steps)
            chain_ends = set(_obj_key(c["cls"]["end"]) for c in node.plan["chains"] if c["cls"]["end"] is not None)
            self._items[node.key] = self._compile(node, node.devs, racks, chain_ends)
        for node in self.nodes:
            self._find_hidden(node)
        for t in self._taps.values():
            if t is not None and t.steps:
                chain_plan = next((c for c in t.node.plan["chains"] if c["steps"] == t.steps), None)
                c_end = chain_plan["cls"]["end"] if chain_plan is not None else None
                spare = [pt for pt in t.node.points if pt.tapped and pt.steps == t.steps]
                before = [pt for pt in t.node.points if not pt.steps and self._is_before(t.node, pt.key, t.steps[0][0])]
                if t.kind == "chain" and c_end is not None:
                    # c_end's own unreported latency and Align Delay are already in _inside(..., t.steps, None)
                    t.hidden = max([pt.hidden for pt in before] or [0])
                    t.lever_key = _obj_key(c_end)
                else:
                    t.hidden = max([pt.hidden for pt in before + (spare if t.kind == "chain" else [])] or [0])
                    t.lever_key = spare[0].key if spare and t.kind == "chain" else None

    def _is_before(self, node, a, b):
        order = [_obj_key(d) for d in node.devs]
        return a in order and b in order and order.index(a) < order.index(b)

    def _item_before(self, node, steps, key, pt):
        """True when device `key` in chain `steps` lies upstream of Sync Point `pt`."""
        if steps != pt.steps[:len(steps)]:
            return False
        items = self._items[node.key]
        for rack, no in steps:
            items = next(v for _kind, k, v in items if k == rack)[no]
        order = [k for _kind, k, _v in items if k is not None]
        goal = pt.key if len(steps) == len(pt.steps) else pt.steps[len(steps)][0]
        return key in order and goal in order and order.index(key) < order.index(goal)

    def _ping_segment(self, node, pt):
        """(start_steps, start_key, seg_unrep, channel, pingable) of the innermost Start..End pair around `pt`."""
        best = None
        for c in node.plan["chains"]:
            c_start, c_end = c["cls"]["start"], c["cls"]["end"]
            if c_start is None or c_end is None:
                continue
            sk, ek = _obj_key(c_start), _obj_key(c_end)
            if self._item_before(node, c["steps"], sk, pt) and not self._item_before(node, c["steps"], ek, pt):
                if best is None or len(c["steps"]) > len(best[0]):
                    best = (c["steps"], sk, node.chain_unrep.get(ek, 0), c["channel"],
                            c["pingable"] and c["channel"] > 0)
        if best is not None:
            return best
        cls = node.plan["cls"]
        if cls["start"] is not None and cls["end"] is not None:
            sk, ek = _obj_key(cls["start"]), _obj_key(cls["end"])
            if self._item_before(node, (), sk, pt) and not self._item_before(node, (), ek, pt):
                return ((), sk, node.unreported, node.channel, node.pingable)
        return (None, None, 0, node.channel, False)

    def _find_hidden(self, node):
        """How much of the latency Live doesn't know of is in front of each Sync Point, as measured there."""
        self.p, self.q = {}, {}
        seg_of = {}
        for pt in node.points:
            pt.manual = self._inside(node, pt.steps, pt.key)
            start_steps, start_key, seg_unrep, ch, pingable = self._ping_segment(node, pt)
            pt.ping_ch = ch or node.channel
            seg_of[pt.key] = start_key
            around = [x for x in node.points if x is not pt and seg_of.get(x.key) == start_key
                      and start_key is not None and self._goes_before(node, x, pt)]
            pt.hidden = max([x.hidden for x in around] or [0])
            raw = node.sync_raw.get(pt.key, 0)
            if raw <= 0 or start_key is None or not pingable:
                continue
            first = self._inside(node, start_steps, start_key)
            h = min(raw - (pt.manual - first), seg_unrep)
            if seg_unrep - h <= 2:  # two readings of the same thing can differ by a sample or so
                h = seg_unrep
            if h - pt.hidden > 2 or h == seg_unrep > pt.hidden:
                pt.hidden = h

    def _goes_before(self, node, x, pt):
        """True when the audio at `pt` went through `x`, a listener in the same chain or in one around it."""
        return self._item_before(node, x.steps, x.key, pt)

    def _run(self, node, items, stop=None):
        run = 0
        for kind, key, value in items:
            if stop is not None and key == stop:
                return run
            if kind == "fix":
                run += value
            elif kind == "point":
                run += self.q.get(key, 0)
            elif kind == "chain_end":
                run += self.q.get(key, 0) + (node.chain_unrep.get(key, 0) if self.p else 0)
            elif kind == "end":
                run += self.p.get(node.key, 0) + (node.unreported if self.p else 0)
            else:
                run += max([self._run(node, chain) for chain in value] or [0])
        return run

    def _inside(self, node, steps, stop):
        """Latency from the start of a track to `stop` in the chain at `steps`."""
        items = self._items[node.key]
        run = 0
        for rack, no in steps:
            run += self._run(node, items, rack)
            items = next(v for _kind, k, v in items if k == rack)[no]
        return run + self._run(node, items, stop)

    def _in_lat(self, node, visiting=()):
        best = 0
        for fk in self.feeders(node):
            best = max(best, self._out(self.by_key[fk], visiting))
        if node.input_src is not None:
            best = max(best, self._tap_lat(self._tap(*node.input_src), visiting))
        return best

    def _out(self, node, visiting=()):
        if node.key in self._memo:
            return self._memo[node.key]
        if node.key in visiting:
            return 0
        run = self._in_lat(node, visiting + (node.key,)) + self._run(node, self._items[node.key])
        self._memo[node.key] = run
        return run

    def _tap(self, src, tap):
        """The _Tap of a sidechain's source; None when its track isn't in the set (any more)."""
        k = (_obj_key(src), _safe_str(tap))
        if k not in self._taps:
            node = self.by_key.get(k[0])
            pre = "pre" in k[1].split("|")[-1].lower()
            if node is None:
                self._taps[k] = None
            elif "|" not in k[1]:
                self._taps[k] = _Tap(node, "pre" if pre else "post")
            else:
                steps, certain = _tap_place(node.track, tap, self.saved_taps)
                self._taps[k] = (_Tap(node, "lost") if steps is None else
                                 _Tap(node, "chain pre" if pre else "chain", steps, certain))
        return self._taps[k]

    def _tap_lat(self, tap, visiting=()):
        if tap is None:
            return 0
        if tap.kind in ("post", "lost"):
            return self._out(tap.node, visiting)
        if tap.node.key in visiting:
            return 0
        return (self._in_lat(tap.node, visiting + (tap.node.key,)) + tap.hidden +
                self._inside(tap.node, tap.steps, None if tap.kind == "chain" else _FX))

    # ---- solver ---------------------------------------------------------------
    def _set(self, lever, samples):
        table, key = lever
        table[key] = samples
        self._memo = {}

    def _levers(self, tap):
        """The delays between a key and the place it is tapped at."""
        if tap.kind == "post":
            return [(self.p, tap.node.key)] if tap.node.plan["cls"]["end"] is not None else []
        if tap.kind == "chain":
            return [(self.q, tap.lever_key)] if tap.lever_key is not None else []
        if tap.kind == "pre" and not any(_is_instrument_device(d) for d in tap.node.devs):
            # Nothing on the track itself, but the input waits for the slowest track in front of it
            keys = [k for k in self.feeders(tap.node) if self.by_key[k].plan["cls"]["end"] is not None]
            keys.sort(key=lambda k: -self._out(self.by_key[k]))
            return [(self.p, k) for k in keys[:4]]
        return []

    def _front(self, pt):
        """Latency in front of a Sync Point."""
        return self._in_lat(pt.node, (pt.node.key,)) + self._inside(pt.node, pt.steps, pt.key) + pt.hidden

    def _feedback(self, pt, tap):
        if tap.node is not pt.node:
            return pt.node.key in self.upstream(tap.node.key)
        return tap.kind in ("post", "lost") or (tap.kind == "chain" and pt.steps[:len(tap.steps)] == tap.steps)

    def _keys(self, pt, problems=None):
        """[(source track, tap as shown, latency between the Sync Point and the ducker, _Tap, ducker)]"""
        out = []
        for src, shown, prefix, by in pt.tc[1]["sc"]:
            tap = self._tap(src, shown)
            if tap is None:
                continue
            if self._feedback(pt, tap):
                if problems is not None:
                    problems.append("'%s' is keyed from its own signal path (feedback): skipped." % _dev_name(by))
            elif (pt.key, tap.node.key, shown) in self._loose:
                if problems is not None:
                    problems.append("'%s' on '%s' and its key '%s' sidechain each other: no delay lines both up." % (
                        _dev_name(by), self._name(pt.node.track), self._name(src, "key")))
            else:
                out.append((src, shown, prefix, tap, by))
        return out

    @staticmethod
    def _name(track, default=""):
        return _safe_str(getattr(track, "name", default))

    def _settle(self, pt):
        """Sets a Sync Point for the present delays of everything else, then the delays of keys that come too early.
        Returns the keys whose delay was raised."""
        mine = (self.q, pt.key)
        self._set(mine, 0)
        front = self._front(pt)
        keys = self._keys(pt)
        need = 0
        for _src, _shown, prefix, tap, _by in keys:
            gap = self._tap_lat(tap) - (front + prefix)
            if gap <= 0:
                continue
            # A key that waits for this very track (from a return) moves along with it, but only once this track is
            # the slowest. Up to there the delay helps, beyond it nothing does.
            self._set(mine, _FAR)
            along = self._tap_lat(tap) - _FAR
            self._set(mine, 0)
            need = max(need, gap if along <= front + prefix else gap + front + prefix - along)
        pt.align = min(MAX_DELAY_SAMPLES, need)
        synced = pt.tc[1]["synced"]
        pt.bars = 0
        wrap = 0
        # Master stays in Min Latency (mode 0) so the mix and analyzer never lag a bar.
        if self.mode == 1 and synced is not None and not pt.node.entry.get("isMaster"):
            cycle = pt.tc[1].get("bars", 1)
            pt.bars = cycle if cycle in _GRID_FOR_BARS else 1
            wrap = self._bar(front + synced + pt.align, MAX_DELAY_SAMPLES - pt.align, pt.bars)
        self._set(mine, min(MAX_DELAY_SAMPLES, pt.align + wrap))

        raised = set()
        for _src, shown, prefix, tap, _by in keys:
            audio = self._front(pt) + self.q[pt.key] + prefix
            early = audio - self._tap_lat(tap)
            if early <= 0:
                continue
            best = None
            for lever in self._levers(tap):
                now = lever[0].get(lever[1], 0)
                self._set(lever, _FAR)
                key_moves = self._tap_lat(tap) - _FAR
                audio_moves = self._front(pt) + self.q[pt.key] + prefix - _FAR
                self._set(lever, now)
                if key_moves < -(_FAR >> 1):
                    continue  # it isn't in the way of the key after all
                left = max(0, audio_moves - key_moves)
                to = min(MAX_DELAY_SAMPLES, audio - (audio_moves if left else key_moves))
                if to > now and (best is None or (left, to - now) < best[0]):
                    best = ((left, to - now), lever, to)
            if best is not None:
                self._set(best[1], best[2])
                raised.add((pt.key, tap.node.key, shown))
        return raised

    def _depends(self, key, target, seen, waits):
        """True when `target` feeds `key` through audio routing or sidechain keys (waits: or Live makes it wait)."""
        if key in seen:
            return False
        seen.add(key)
        node = self.by_key.get(key)
        if node is None:
            return False
        feeders = list(node.children) + list(node.senders) + (self.feeders(node) if waits else [])
        if node.input_src is not None:
            feeders.append(_obj_key(node.input_src[0]))
        for pt in node.points:
            if pt.tc is not None:
                feeders.extend(_obj_key(src) for src, _tap, _prefix, _by in pt.tc[1]["sc"])
        return any(k == target or self._depends(k, target, seen, waits) for k in feeders if k != key)

    def _growing_links(self, points, before, raised):
        """Sidechains on a cycle whose delays were still growing when the solver gave up."""
        grew = []
        for pt in points:
            for _src, shown, _prefix, tap, _by in self._keys(pt):
                link = (pt.key, tap.node.key, shown)
                if self.q.get(pt.key, 0) > before.get(pt.key, 0) or link in raised:
                    grew.append((link, pt.node.key, tap.node.key))
        for waits in (False, True):
            found = set(link for link, k, sk in grew if k == sk or self._depends(sk, k, set(), waits))
            if found:
                return found
        return set(link for link, _k, _sk in grew)

    def solve(self):
        self._prepare()
        points = [pt for n in self.nodes for pt in n.points if pt.tc is not None]
        chain_ends = [_obj_key(c["cls"]["end"]) for n in self.nodes for c in n.plan["chains"]
                      if c["cls"]["end"] is not None]
        self._loose = set()
        while True:
            self.p = dict((n.key, 0) for n in self.nodes)
            self.q = dict((k, 0) for k in [pt.key for n in self.nodes for pt in n.points] + chain_ends)
            self._memo = {}
            for _ in range(MAX_PASSES):
                before = (dict(self.p), dict(self.q))
                raised = set()
                for pt in points:
                    raised |= self._settle(pt)
                if (self.p, self.q) == before:
                    break
            else:
                # Never settled: tracks sidechain each other. Leave those links unaligned and solve again.
                loops = self._growing_links(points, before[1], raised) - self._loose
                if loops:
                    self._loose |= loops
                    continue
            break
        self._report()

    # ---- result ----------------------------------------------------------------
    def _report(self):
        self.listener_params = {}
        self.warnings = []
        self.aligned = 0
        self.drifting = 0
        self.pad_by_track = {}
        self.own_by_track = {}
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
            self._report_track(node)

    def _report_track(self, node):
        cls = node.plan["cls"]
        start, end = cls["start"], cls["end"]
        delays = self.p, self.q
        self.p, self.q = {}, {}  # what Live reports by itself, without our delays
        items = self._items[node.key]
        first = self._run(node, items, _obj_key(start)) if start is not None else 0
        last = self._run(node, items, _obj_key(end)) if end is not None else 0
        chain_lom = []
        for c in node.plan["chains"]:
            c_start, c_end = c["cls"]["start"], c["cls"]["end"]
            c_first = self._inside(node, c["steps"], _obj_key(c_start)) if c_start is not None else 0
            c_last = self._inside(node, c["steps"], _obj_key(c_end)) if c_end is not None else 0
            chain_lom.append((c, c_start, c_end, c_first, c_last))
        self.p, self.q = {node.key: 0}, {}  # with measured hidden latencies, before any alignment pads
        base = self._run(node, items)
        self.own_by_track[node.key] = base
        self.p, self.q = delays
        self.pad_by_track[node.key] = self._run(node, items) - base
        if start is not None:
            self.listener_params[_obj_key(start)] = {
                "pos": POS_START, "ch": node.channel, "pingable": node.pingable, "manual": first, "pre": 0,
                "align": 0, "mode": 0}
        if end is not None:
            self.listener_params[_obj_key(end)] = {
                "pos": POS_END, "ch": node.channel, "pingable": node.pingable, "manual": last, "pre": first,
                "align": self.p.get(node.key, 0), "mode": 0}
        for c, c_start, c_end, c_first, c_last in chain_lom:
            can_ping = c["pingable"] and c["channel"] > 0
            if (c_start is not None or c_end is not None) and c["channel"] <= 0:
                self.warnings.append("More than %d tracks and rack chains: '%s' on '%s' isn't measured." % (
                    MAX_CHANNELS - 1, _safe_str(getattr(c["chain"], "name", "Chain")), self._name(node.track)))
            if c_start is not None:
                self.listener_params[_obj_key(c_start)] = {
                    "pos": POS_START, "ch": c["channel"], "pingable": can_ping, "manual": c_first, "pre": 0,
                    "align": 0, "mode": 0, "inside": True}
            if c_end is not None:
                self.listener_params[_obj_key(c_end)] = {
                    "pos": POS_END, "ch": c["channel"], "pingable": can_ping, "manual": c_last, "pre": c_first,
                    "align": self.q.get(_obj_key(c_end), 0), "mode": 0, "grid": _GRID_RACK_END, "inside": True}
        if node.overflow:
            self.warnings.append("'%s': more than %d tracks, so it is not measured and not part of NULL." % (
                self._name(node.track), MAX_CHANNELS - 1))
        for pt in node.points:
            lp = {"pos": POS_SYNC, "ch": pt.ping_ch or node.channel, "manual": pt.manual, "pre": 0,
                  "align": self.q.get(pt.key, 0), "mode": 0, "probeKey": 0, "inside": bool(pt.steps)}
            self.listener_params[pt.key] = lp
            if pt.tc is not None:
                self._report_ducker(pt, lp)
        for d in node.plan["missing"] + [d for c in node.plan["chains"] for d in c["missing"]]:
            self.warnings.append("'%s' on '%s' needs a listener: click AUTO ADD LISTENERS." % (
                _dev_name(d), self._name(node.track)))
        for nm in node.plan["hidden"]:
            self.warnings.append(
                "'%s' on '%s': sidechain source is hidden from Live's API - set the key track's "
                "Audio To to this plug-in for exact alignment." % (nm, self._name(node.track)))
        # P1-3: External Instrument / External Audio Effect 0-latency warning
        segments = [(node.devs, cls, node.pingable)] + [
            (c["devs"], c["cls"], c["pingable"] and c["channel"] > 0) for c in node.plan["chains"]]
        for seg_devs, seg_cls, seg_pingable in segments:
            for d in seg_devs:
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
                    if seg_cls["start"] is None or not seg_pingable:
                        self.warnings.append(
                            "'%s' on '%s' reports 0 smp: enable ADD PRE-FX + PING ALL to measure hardware latency."
                            % (_dev_name(d), _safe_str(getattr(node.track, "name", ""))))

    def _report_ducker(self, pt, lp):
        dev, info = pt.tc
        what = "'%s' on '%s'" % (_dev_name(dev), self._name(pt.node.track))
        front = self._front(pt)
        lp["align"] = pt.align
        # (in front of a rack: the key belongs to a plug-in inside it)
        lp["probeKey"] = self.probe_ids.get(_obj_key(dev), 0) or next(
            (self.probe_ids[_obj_key(by)] for _s, _t, _p, by in info["sc"] if _obj_key(by) in self.probe_ids), 0)
        if pt.bars:
            lp.update(mode=1, grid=_GRID_FOR_BARS[pt.bars], pre=max(0, front - pt.manual) + info["synced"])
            cycle = info.get("bars", 1)
            total = front + info["synced"] + self.q[pt.key]
            bar = bar_samples(self.tempo, self.sr, self.sig_num, self.sig_den)
            whole = bar_samples(self.tempo, self.sr, self.sig_num, self.sig_den, cycle)
            # (a multiple of the rounded bar can sit a sample off a multiple of the rounded cycle)
            if bar and total % bar == 0 and cycle > 1 and total % whole:
                self.warnings.append("%s repeats every %d bars: only snapped to one bar (%s)." % (
                    what, cycle, "the cycle is longer than the delay buffer at this tempo" if pt.bars > 1
                    else "2- and 4-bar cycles can be snapped"))
            elif bar and total % bar and total % whole:
                self.warnings.append("%s can't be snapped: one bar is longer than the delay buffer at this tempo "
                                     "and sample rate." % what)
        for src, _shown, prefix, tap, by in self._keys(pt, self.warnings):
            keyed = "'%s' on '%s'" % (_dev_name(by), self._name(pt.node.track))
            early = front + self.q[pt.key] + prefix - self._tap_lat(tap)
            if early == 0:
                self.aligned += 1
            elif early > 0:
                self.warnings.append("%s ducks %d smp early: %s." % (keyed, early, self._why_early(tap, src, by)))
            elif tap.node.entry.get("isReturn") or tap.node.entry.get("isMaster"):
                self.warnings.append("%s ducks %d smp late: Live plays '%s' after every track has arrived, this one too - "
                                     "key it from a track." % (keyed, -early, self._name(tap.node.track)))
            else:
                self.warnings.append("%s ducks %d smp late: its key '%s' comes after it." % (
                    keyed, -early, self._name(src, "key")))
        if not pt.bars and info["synced"] is not None and front + info["synced"] > 0:
            self.drifting += 1
            if pt.node.entry.get("isMaster") and self.mode == 1:
                self.warnings.append("'%s' on Master runs %d smp early: Master stays in Min Latency - move it to a "
                                     "group or return track to snap it." % (_dev_name(dev), front + info["synced"]))

    def _why_early(self, tap, src, by):
        if self._levers(tap):
            return ("Live makes it wait for '%s', so a delay there moves both - put '%s' in front of the devices with "
                    "latency, or lower that latency" % (self._name(src, "key"), _dev_name(by)))
        if tap.kind in ("pre", "chain pre"):
            return "its Pre FX tap cannot be delayed - switch the sidechain to Post FX"
        if tap.kind == "chain" and tap.certain:
            return "click AUTO ADD LISTENERS to put one into the chain it is keyed from"
        if tap.kind in ("chain", "lost"):
            return "save the set, so that it is clear which chain of '%s' it is keyed from" % self._name(src, "key")
        return "add listeners to '%s'" % self._name(src, "key")

    def out(self, node):
        return self._out(node)
