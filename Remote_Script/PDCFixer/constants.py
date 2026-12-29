from __future__ import absolute_import, division, unicode_literals

MAX_CHANNELS = 128
MAX_MANUAL_LAT = 240000
MAX_DELAY_SAMPLES = 262143
MAX_PING_UNREPORTED = 2048  # mirrors kMaxPingUnreported in pdc_ids.h
MAX_LONG_UNREPORTED = 32768  # mirrors kMaxLongUnreported: hidden latency the user can confirm for a track (LONG)
LONG_TOLERANCE = 64         # mirrors kLongTolerance in pdc_ids.h
MAX_MATCH_COUNT = 1000      # mirrors kMaxMatchCount in pdc_ids.h
MAX_PHASE_DELAY = 1024      # mirrors PhaseFir::kMaxPre in phase_align.h (delay Phase Fix adds on a VAR track)
AUTO_SOLVE_INTERVAL_S = 2.0
MAX_NULL_DELAY = 114688     # mirrors PdcHub::kMaxNullDelay (live NULL timeline: 131072 - 16384 samples)
# Bars a Sync Point wraps to in MAX LATENCY -> normalized "Grid" value (mirrors wrapBarsFromGrid in pdc_hub.h)
_GRID_FOR_BARS = {1: 0.5, 2: 0.75, 4: 1.0}
_GRID_RACK_END = 0.25       # Grid step 1 on a rack-chain End: no NULL writes (mirrors kGridRackEnd in pdc_hub.h)
MAX_PROBE_ROUNDS = 16       # mirrors kMaxProbeRounds in pdc_ids.h (incl. the silent warm-up and control rounds)
MAX_PROBE_MASK = 65535
MAX_LISTENER_ID = 65535

VERSION = "0.4.4"           # mirrors PDCFIXER_VERSION_STR in pdc_version.h (bump both + CHANGELOG.md)
MAX_VERSION_CODE = 999999   # mirrors kMaxVersionCode in pdc_version.h


def _version_code(v):
    """'1.2.3' -> 10203, the code the listener's 'Listener Version' parameter carries (versionCodeFrom in C++)."""
    nums = [int("".join(c for c in x if c.isdigit()) or "0") for x in (str(v).split(".") + ["0", "0"])[:3]]
    return nums[0] * 10000 + nums[1] * 100 + nums[2]


def _version_str(code):
    return "%d.%d.%d" % (code // 10000, (code // 100) % 100, code % 100)


VERSION_CODE = _version_code(VERSION)
PROBE_ROUND_S = 0.7         # mirrors SidechainProbe::kRoundSec in sidechain_probe.h
TICK_S = 0.1                # Live's schedule_message tick

LISTENER_NAME = "PDCFixer Listener"
CONTROL_NAME = "PDCFixer Control"

# Normalized VST3 parameter values understood by PDCFixer Listener
ROLE_END = 0.0
ROLE_START = 0.5
ROLE_BYPASS = 1.0   # "Master Hub" role = true 0-latency A/B bypass
POS_END = 0
POS_START = 1
POS_SYNC = 2
_POS_NORM = {POS_END: 0.0, POS_START: 0.5, POS_SYNC: 1.0}

_STANDARD_RATES = (22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 352800.0, 384000.0)
