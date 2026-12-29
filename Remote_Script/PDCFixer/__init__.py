# Ableton Live MIDI Remote Script for PDCFixer (Live 11 & Live 12, macOS & Windows)
# Runs 100% inside Ableton's main thread using portless per-user local file IPC (0700):
# - No exposed TCP/UDP ports, no firewall prompts, no admin/root, no Accessibility prompts.
# - Direct browser.load_item() + song.move_device() Auto-Add without Cmd+C/Cmd+V.
#
# Sidechain alignment model (v0.2.3)
# ----------------------------------
# Live delay-compensates track OUTPUTS, but it never aligns a sidechain KEY with the main input of
# the device that uses it, and it feeds song-position to plug-ins without subtracting the latency of
# the devices before them. With every latency in samples measured from the timeline:
#   - main input of a sidechain device D on track B:  L_main = L_in(B) + latency of B's devices before D
#   - key tapped from track A:                        L_key  = L_in(A) [+ A's chain latency for Post FX/Mixer]
#   - D ducks (L_main - L_key) samples EARLY (late if negative).
#   - A tempo-synced ducker (LFOTool, ShaperBox, Kickstart, ...) runs L_main samples AHEAD of its audio.
# This script builds that latency graph (groups, returns, sends, monitored inputs, racks) from the LOM,
# then solves exact integer pads:
#   - a "Sync Point" PDCFixer Listener right before D delays the main input when the key is later, and
#   - the key track's "Chain End" listener delays the Post FX / Post Mixer key when the main is later.
# Every pad is applied by the listener and reported to Live as plug-in latency, so the overall mix stays
# compensated. In MAX LATENCY the Sync Point before a tempo-synced ducker also rounds its accumulated
# latency up to a whole bar, so the ducker's song-position offset is an exact number of bars.
#
# Package layout (every module is imported by Ableton Live as part of the `PDCFixer` Control Surface package):
#   constants.py     limits mirrored from the C++ plug-in (keep in sync, see AGENTS.md), names, version
#   ipc.py           portless per-user file IPC directory + atomic JSON writes
#   lom.py           Live Object Model helpers (device names, latency, racks, instruments)
#   params.py        PDCFixer Listener parameter access
#   timing.py        closest-bar delay maths (mirrors computeClosestBarDelay in pdc_hub.h)
#   sidechain.py     sidechain key detection and the parallel probe codes
#   layout.py        per-track listener planning and device ordering
#   model.py         latency graph + exact integer pad solver
#   null_monitor.py  mixer gain + per-track delay data for the live NULL monitor
#   spots.py         where in the song automation leaves a track's effects open
#   setfile.py       automation lines from the saved .als (read-only)
#   settings.py      the user's choice whether the saved .als may be read
#   routes.py        wiring Live does not show to scripts, from the saved .als (read-only)
#   switches.py      hidden latency of effects that automation switches on and off
#   surface.py       the Control Surface: state, solve loop, listener parameters; its other methods are in
#     server.py        requests from PDCFixer Control
#     mixer_watch.py   fader / pan / mute / send changes -> gains.json
#     auto_insert.py   AUTO ADD LISTENERS
#     pinging.py       PING ALL
#     spot_search.py   moving the playhead for a ping, and back
#     probe.py         sidechain probe

from __future__ import absolute_import, division, unicode_literals

from .surface import PDCFixerControlSurface


def create_instance(c_instance):
    return PDCFixerControlSurface(c_instance)
