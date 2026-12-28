#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REMOTE_SRC_DIR="$REPO_ROOT/Remote_Script/PDCFixer"
FORMAT=""
if [ "${1:-}" = "--au" ]; then FORMAT=--au; shift; fi
REMOTE_DEST_DIR="${REMOTE_DEST_DIR:-$HOME/Music/Ableton/User Library/Remote Scripts}"
LEGACY_M4L_DIR="${1:-${M4L_DEST_DIR:-$HOME/Music/Ableton/User Library/Presets/Audio Effects/Max Audio Effect}}"

# 1. Build and install Universal VST3 (HL-Plugins: PDCFixer Listener + PDCFixer Control) + UI font
"$REPO_ROOT/VST3_Plugin/scripts/build_mac.sh" $FORMAT

# 2. Install Ableton Live Python MIDI Remote Script (User Library/Remote Scripts/PDCFixer)
if [ -d "$REMOTE_SRC_DIR" ]; then
    mkdir -p "$REMOTE_DEST_DIR"
    rm -rf "$REMOTE_DEST_DIR/PDCFixer"
    mkdir -p "$REMOTE_DEST_DIR/PDCFixer"
    cp -f "$REMOTE_SRC_DIR"/*.py "$REMOTE_DEST_DIR/PDCFixer/"
    echo "Installed Ableton Remote Script to: $REMOTE_DEST_DIR/PDCFixer"
fi

# 3. Clean up any legacy M4L device copies from older v0.1.x installs
if [ -d "$LEGACY_M4L_DIR" ]; then
    find "$LEGACY_M4L_DIR" -maxdepth 2 -name "PDC_Master_Companion.amxd" -print -delete 2>/dev/null || true
    rm -rf "$LEGACY_M4L_DIR/MaxForLive_Master"
fi
