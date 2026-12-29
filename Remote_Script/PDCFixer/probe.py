"""Finds the hidden sidechain keys of plug-ins with coded test bursts, at the end of PING ALL."""
from __future__ import absolute_import, division, unicode_literals

import math
import time

from .constants import MAX_LISTENER_ID, MAX_PROBE_MASK, MAX_PROBE_ROUNDS, PROBE_ROUND_S, TICK_S
from .lom import _dev_name, _obj_key, _safe_str
from .params import _param_map, _param_samples, _set_samples
from .sidechain import (
    _collect_ext_keys, _probe_codes, _probe_decode, _probe_hidden_devices, _probe_pick_device, _reaches_ext_out,
    _tc_info,
)


class SidechainProbe(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _probe_begin(self):
        """Plans the probe. False when there's nothing to test (no plug-in with a hidden key) or the
        listeners are too old to probe."""
        self._probe = None
        model = self._build_model(getattr(self, "_ping_mode", 0), relayout=False)
        # Only live 'Audio To' routes are certain: keys found by an earlier probe are tested again
        ext_keys = _collect_ext_keys([e["track"] for e in self._all_entries()])
        returns = [n.track for n in model.nodes if n.entry["isReturn"]]
        master_end = None
        keys = []    # (node, Chain End, Listener ID): every track that could key something
        ducked = []  # (node, devices with a hidden key)
        for node in model.nodes:
            cls = node.plan["cls"]
            if node.entry["isMaster"]:
                master_end = cls["end"]
                continue
            if cls["end"] is None:
                continue
            if not _reaches_ext_out(node.track, returns, off=self._sends_off()):  # anything heading to Ext. Out never bursts
                keys.append((node, cls["end"],
                             _param_samples(_param_map(cls["end"]).get("listenerId"), MAX_LISTENER_ID)))
            if cls["start"] is not None:
                hidden = _probe_hidden_devices(node.devs, cls, ext_keys)
                if hidden:
                    ducked.append((node, hidden))
        if not ducked or not keys:
            return False
        if master_end is None or _param_map(master_end).get("probeRounds") is None:
            self._probe_warnings = ["Sidechain probe skipped: Master needs an up-to-date End listener "
                                    "(AUTO ADD) so the test bursts never reach the speakers."]
            return False
        if any(_param_map(d).get("probeRounds") is None for n in model.nodes for d in n.listeners()):
            self._probe_warnings = ["Sidechain probe needs v0.3.0 listeners: click AUTO ADD LISTENERS once to "
                                    "upgrade the older ones."]
            return False
        song = self.song()
        if not getattr(song, "solo_in_place", True) and any(
                getattr(t, "solo", False) for t in list(song.tracks) + list(song.return_tracks)):
            self._probe_warnings = ["Sidechain probe skipped: a track is soloed in Cue mode, so the test bursts "
                                    "could reach the headphones. Unsolo and PING ALL again."]
            return False
        rounds, weight, codes = _probe_codes(len(keys))
        if rounds + 2 > MAX_PROBE_ROUNDS:
            self._probe_warnings = ["Sidechain probe skipped: too many tracks (%d)." % len(keys)]
            return False
        self._probe_warnings = []
        self._probe = {"model": model, "keys": keys, "ducked": ducked, "all_ducked": list(ducked),
                       "phase": 1, "found": {}, "pending": {}, "unclear": set(), "warn": []}
        wait = self._unwrap_sync_points()
        if wait:
            self.schedule_message(wait, lambda: self._probe_run(list(range(len(keys))), rounds, weight, codes))
        else:
            self._probe_run(list(range(len(keys))), rounds, weight, codes)
        return True

    def _probe_listeners(self):
        out = []
        if self._probe is None:
            return out
        for node in self._probe["model"].nodes:
            cls = node.plan["cls"]
            for d in (cls["start"], cls["end"]):
                if d is not None:
                    out.append(d)
        return out

    def _probe_run(self, key_idx, rounds, weight, codes):
        pr = self._probe
        if pr is None or not self._is_pinging:
            return
        pr.update({"idx": key_idx, "rounds": rounds, "weight": weight, "codes": codes})
        # Round 0 is a silent warm-up (chains settle on the test noise, reverbs fill up), so code bit b plays in
        # round b + 1; the last round is the silent control round.
        code_of = dict((_obj_key(pr["keys"][i][1]), codes[j] << 1) for j, i in enumerate(key_idx))
        listeners = self._probe_listeners()
        for d in listeners:
            _set_samples(_param_map(d).get("probeCode"), code_of.get(_obj_key(d), 0), MAX_PROBE_MASK)
        for d in listeners:  # codes first, then the start trigger
            _set_samples(_param_map(d).get("probeRounds"), rounds + 2, MAX_PROBE_ROUNDS)
        secs = (rounds + 2) * PROBE_ROUND_S
        pr["ready_at"] = self._probe_clock() + secs + 0.4  # Live's ticks aren't exactly TICK_S
        self._status = "Probing sidechains: %d track(s) at once in %d round(s) (~%.0f s)..." % (
            len(key_idx), rounds + 2, secs)
        self.schedule_message(int(math.ceil(secs / TICK_S)) + 4, self._probe_collect)

    def _probe_clock(self):
        return time.time()

    def _probe_stop_params(self):
        if self._probe is not None:
            for d in self._probe_listeners():
                _set_samples(_param_map(d).get("probeRounds"), 0, MAX_PROBE_ROUNDS)

    def _probe_collect(self):
        pr = self._probe
        if pr is None:
            return
        if not self._is_pinging:  # STOP
            self._probe_stop_params()
            self._probe = None
            return
        if self._probe_clock() < pr.get("ready_at", 0):
            self.schedule_message(2, self._probe_collect)
            return
        results = dict((n.key, _param_samples(_param_map(n.plan["cls"]["end"]).get("probeResult"), MAX_PROBE_MASK))
                       for n, _h in pr["ducked"])
        self._probe_stop_params()
        self._log("sidechain probe phase %d: %d round(s), codes %s, results %s" % (
            pr["phase"], pr["rounds"],
            dict((_safe_str(getattr(pr["keys"][i][0].track, "name", "")), pr["codes"][j])
                 for j, i in enumerate(pr["idx"])),
            dict((_safe_str(getattr(n.track, "name", "")), results[n.key] >> 1 if results[n.key] >= 0 else -1)
                 for n, _h in pr["ducked"])))
        retest = set()
        for node, _hidden in pr["ducked"]:
            obs = results[node.key]
            if obs < 0:
                pr["unclear"].add(node.key)
                continue
            obs >>= 1  # drop the warm-up round
            own = [j for j, i in enumerate(pr["idx"]) if pr["keys"][i][0].key == node.key]
            found, problem = _probe_decode(obs, pr["rounds"], pr["weight"], pr["codes"], own)
            keys = [pr["idx"][j] for j in found]
            tname = _safe_str(getattr(node.track, "name", ""))
            if problem:
                pr["unclear"].add(node.key)
            else:
                pr["unclear"].discard(node.key)
            if problem == "unstable":
                pr["warn"].append("Sidechain probe: '%s' changes level by itself (LFO / modulation?) - not tested."
                                  % tname)
            elif problem == "ambiguous" and pr["phase"] == 1 and keys:
                pr["pending"][node.key] = keys
                retest.update(keys)
            elif problem == "ambiguous":
                pr["warn"].append("Sidechain probe: '%s' gave an unclear result - run PING ALL again." % tname)
            elif keys:
                pr["found"][node.key] = keys
        if retest and len(retest) + 2 <= MAX_PROBE_ROUNDS:
            # Re-test only the candidates, one per round (still all chains at once)
            idx = sorted(retest)
            pr["phase"] = 2
            pr["ducked"] = [(n, h) for n, h in pr["ducked"] if n.key in pr["pending"]]
            self.schedule_message(3, lambda: self._probe_run(idx, len(idx), 1, [1 << j for j in range(len(idx))]))
            return
        self._probe_finish()

    def _probe_finish(self):
        pr = self._probe
        self._probe = None
        if pr is None:
            return
        notes = []
        for node, hidden in pr["all_ducked"]:
            # Only a clean, positive answer replaces what an earlier probe found: an unclear or silent re-test
            # keeps it (a raised threshold must not throw away a real key). REMOVE ALL forgets everything.
            if node.key in pr["unclear"] or not pr["found"].get(node.key):
                continue
            for d in hidden:
                self._probe_done.add(_obj_key(d))
                self._probed.pop(_obj_key(d), None)
        ext_keys = self._sidechain_keys(self._all_entries())[0]
        for node, hidden in pr["all_ducked"]:
            keys = pr["found"].get(node.key)
            if not keys:
                continue
            tname = _safe_str(getattr(node.track, "name", ""))
            # A dip from a key this track already uses (Live's Compressor, Audio To) is that device's doing
            known = set()
            for d in node.devs:
                for src, _tap, _prefix, _by in _tc_info(d, ext_keys)["sc"]:  # racks included
                    known.add(_obj_key(src))
            keys = [k for k in keys if pr["keys"][k][0].key not in known]
            if not keys:
                continue
            if len(keys) > 1:
                pr["warn"].append("Sidechain probe: %d tracks key '%s' - can't tell which plug-in each one drives."
                                  % (len(keys), tname))
                continue
            key_node, _key_end, lid = pr["keys"][keys[0]]
            dev, guessed = _probe_pick_device(hidden)
            self._probed[_obj_key(dev)] = (key_node.track, lid)
            notes.append("'%s' on '%s' is keyed from '%s'" % (
                _dev_name(dev), tname, _safe_str(getattr(key_node.track, "name", ""))))
            if guessed:
                pr["warn"].append("Sidechain probe: several plug-ins on '%s' could be keyed - assumed '%s'."
                                  % (tname, _dev_name(dev)))
        self._probe_warnings = pr["warn"]
        self._finish_ping(notes)
