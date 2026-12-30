"""AUTO ADD LISTENERS: inserts missing listeners and replaces older ones, one step per tick."""
from __future__ import absolute_import, division, unicode_literals

from .constants import LISTENER_NAME, POS_END, POS_START, POS_SYNC, ROLE_END, ROLE_START, _POS_NORM
from .layout import _layout_track, _plan_track, _track_needs_end, _track_wants_start
from .lom import _find_instrument_index, _is_midi_track_without_instrument, _is_pdc_listener, _obj_key, _safe_str, _same
from .params import _CARRIED_PARAMS, _get_param_norm, _listener_position, _needs_upgrade, _param_map, _set_param_norm


class AutoInsert(object):
    """Part of PDCFixerControlSurface (surface.py), which holds the state."""

    def _carry_listener_state(self, old, new):
        """An upgraded listener keeps the replaced one's Listener ID and Probe Key."""
        om = _param_map(old)
        nm = _param_map(new)
        for name in _CARRIED_PARAMS:
            src = om.get(name)
            dst = nm.get(name)
            if src is None or dst is None:
                continue
            norm = _get_param_norm(src)
            if norm >= 0.0:
                _set_param_norm(dst, norm)
        lid = self._listener_ids.pop(_obj_key(old), None)
        if lid:
            self._listener_ids[_obj_key(new)] = lid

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
                    if loadable and nm == LISTENER_NAME:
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

    def _cmd_auto_insert(self, with_start=False, with_returns=True, with_master=True, skip_groups=False,
                         mode=0, bypass=0, auto_ping=True):
        if self._is_inserting:
            return self._cmd_stop()
        if self._is_pinging:
            return {"ok": False, "busy": True, "status": "Ping still running: wait for it or press STOP."}

        pdc_item = self._find_pdc_browser_item()
        if pdc_item is None:
            self._status = "PDCFixer Listener VST3 not found in Live Browser (rescan plugins in Preferences)."
            return {"ok": False, "error": self._status, "status": self._status}

        all_entries = self._all_entries()
        ext_keys, probe_ids = self._sidechain_keys(all_entries)
        known, tapped = self._tapped_chains(all_entries, ext_keys)
        key_tracks = self._sidechain_key_tracks(all_entries, known)
        probe_keys = self._has_unresolved_hidden(all_entries, known)
        entries = self._get_target_tracks(with_returns, with_master, skip_groups)
        steps = []
        end_total = 0
        start_total = 0
        sync_total = 0
        upgrade_total = 0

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
            plan = _plan_track(devs, ext_keys, self._intended, known, tapped.get(_obj_key(tr), ()))
            cls = plan["cls"]
            if cls["end"] is None and _track_needs_end(entry, plan["non"], key_tracks, probe_keys):
                steps.append({"track": tr, "role": "end"})
                end_total += 1
            if with_start and cls["start"] is None and _track_wants_start(entry, plan["non"]):
                steps.append({"track": tr, "role": "start"})
                start_total += 1
            for _d in plan["missing"]:
                steps.append({"track": tr, "role": "sync"})
                sync_total += 1
            for c in plan["chains"]:
                c_cls = c["cls"]
                end_there = c_cls["end"] is not None
                if with_start and c["want_ping"]:
                    if not end_there and c["spares"]:
                        # A tapped chain's trailing Sync Point becomes its Chain End
                        spare = c["spares"].pop()
                        c_cls["end"] = spare
                        c_cls["syncs"] = [x for x in c_cls["syncs"] if not _same(x, spare)]
                        self._intended[_obj_key(spare)] = POS_END
                        _set_param_norm(_param_map(spare).get("position"), _POS_NORM[POS_END], force=True)
                        end_there = True
                    if not end_there:
                        steps.append({"track": tr, "role": "end", "chain": c["chain"], "before": None})
                        end_total += 1
                        end_there = True
                    if c_cls["start"] is None:
                        inst_idx = _find_instrument_index(c["non"])
                        first_fx = c["non"][inst_idx + 1] if 0 <= inst_idx + 1 < len(c["non"]) else None
                        steps.append({"track": tr, "role": "start", "chain": c["chain"], "before": first_fx})
                        start_total += 1
                # In front of a ducker inside a rack, and behind everything in a tapped chain that has no Chain End
                for d in c["missing"] + ([None] if c["tapped"] and not c["spares"] and not end_there else []):
                    steps.append({"track": tr, "role": "sync", "chain": c["chain"], "before": d})
                    sync_total += 1
                for d in c["all"]:
                    if _needs_upgrade(d):
                        pos = self._intended.get(_obj_key(d), _listener_position(d))
                        role = {POS_START: "start", POS_SYNC: "sync"}.get(pos, "end")
                        steps.append({"track": tr, "role": role, "chain": c["chain"], "before": d, "replace": d})
                        upgrade_total += 1
            # Live restores a saved plug-in with the parameters it had when the set was saved, so older listeners
            # miss the ones added since (see _needs_upgrade): replace them (same role; the layout re-places them;
            # Listener ID and Probe Key carry over).
            for d in cls["all"]:
                if _needs_upgrade(d):
                    pos = self._intended.get(_obj_key(d), _listener_position(d))
                    steps.append({"track": tr, "role": {POS_START: "start", POS_SYNC: "sync"}.get(pos, "end"),
                                  "replace": d})
                    upgrade_total += 1

        if not steps:
            self._status = "All audio tracks already have PDCFixer Listener VST3!"
            res = self._cmd_scan(mode=mode, bypass=bypass)
            res["status"] = self._status
            return res
        if upgrade_total:
            # A replaced Sync Point sits at the chain's end until the layout moves it, where its saved Probe Key
            # matches nothing: keep the keys found so far for this session so the layout still aligns them.
            for dk, lid in probe_ids.items():
                if dk in ext_keys and ext_keys[dk]:
                    self._probed.setdefault(dk, (ext_keys[dk][0][0], lid))

        self._insert_steps = steps
        self._insert_end_total = end_total
        self._insert_start_total = start_total
        self._insert_sync_total = sync_total
        self._insert_upgrade_total = upgrade_total
        self._insert_mode = mode
        self._insert_bypass = bypass
        self._insert_auto_ping = bool(auto_ping)
        self._is_inserting = True
        self._hold_playback()
        self._status = "Inserting %d PDCFixer Listener VST3(s) via Live Browser..." % len(steps)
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
            before = set(_obj_key(d) for d in list(getattr(tr, "devices", [])) if _is_pdc_listener(d))
            song.view.selected_track = tr
            try:
                tr.view.device_insert_mode = 0
            except Exception:
                pass
            browser.load_item(pdc_item)
            added = [d for d in list(getattr(tr, "devices", []))
                     if _is_pdc_listener(d) and _obj_key(d) not in before]
            if not added:
                self._log("insert: no new listener on '%s' after load_item (role %s)" % (
                    _safe_str(getattr(tr, "name", "")), step["role"]))
            if added:
                pos = {"start": POS_START, "sync": POS_SYNC}.get(step["role"], POS_END)
                self._intended[_obj_key(added[-1])] = pos
                pm = _param_map(added[-1])
                _set_param_norm(pm.get("position"), _POS_NORM[pos], force=True)
                _set_param_norm(pm.get("role"), ROLE_START if pos == POS_START else ROLE_END)
                home = tr
                moved = True
                if step.get("chain") is not None:
                    home = step["chain"]
                    moved = self._move_into_chain(song, tr, added[-1], home, step["before"])
                old = step.get("replace") if moved else None
                if old is not None:
                    self._carry_listener_state(old, added[-1])
                    for i, x in enumerate(list(getattr(home, "devices", []))):
                        if _same(x, old):
                            home.delete_device(i)
                            break
                    self._intended.pop(_obj_key(old), None)
            entries = self._all_entries()
            ext_keys = self._sidechain_keys(entries)[0]
            known, tapped = self._tapped_chains(entries, ext_keys)
            _layout_track(song, tr, ext_keys, self._intended, known, tapped.get(_obj_key(tr), ()))
            self._status = "Inserting listeners (%d left)..." % len(self._insert_steps)
        except Exception as exc:
            self._status = "Insert error: %s" % _safe_str(exc)

        self.schedule_message(1, self._run_next_insert_step)

    def _move_into_chain(self, song, track, listener, chain, before):
        """Live's browser only adds to the track itself, so a listener for a chain in a rack is moved there."""
        there = list(chain.devices)
        at = next((i for i, d in enumerate(there) if before is not None and _same(d, before)), len(there))
        try:
            song.move_device(listener, chain, at)
        except Exception as exc:
            self._log("no listener in chain '%s' of '%s': %s" % (
                _safe_str(getattr(chain, "name", "")), _safe_str(getattr(track, "name", "")), _safe_str(exc)))
        if any(_same(d, listener) for d in list(chain.devices)):
            return True
        for i, d in enumerate(list(track.devices)):  # it couldn't go there: don't leave it lying around
            if _same(d, listener):
                self._intended.pop(_obj_key(listener), None)
                track.delete_device(i)
                break
        return False

    def _finish_auto_insert(self):
        self._is_inserting = False
        song = self.song()
        try:
            if song is not None and song.master_track is not None:
                song.view.selected_track = song.master_track
        except Exception:
            pass
        status = "Inserted %d End + %d Start + %d Sync Point VST3(s)." % (
            getattr(self, "_insert_end_total", 0), getattr(self, "_insert_start_total", 0),
            getattr(self, "_insert_sync_total", 0))
        if getattr(self, "_insert_upgrade_total", 0):
            status += " Upgraded %d older listener(s)." % self._insert_upgrade_total
        mode = getattr(self, "_insert_mode", 0)
        bypass = getattr(self, "_insert_bypass", 0)
        res = self._cmd_scan(mode=mode, bypass=bypass)
        if getattr(self, "_insert_auto_ping", True) and not bypass:
            ping_res = self._cmd_ping_all(
                mode=mode, bypass=bypass, drain_min_ticks=6, prefix_status=status, quiet_if_empty=True)
            if ping_res.get("busy"):
                self._write_response(seq=max(0, self._last_seq), payload=ping_res)
                return
        self._status = status
        res["status"] = status
        self._write_response(seq=max(0, self._last_seq), payload=res)
        self._resume_playback_if_held()
