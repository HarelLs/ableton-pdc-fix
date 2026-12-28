#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
M4L_SRC_DIR="$REPO_ROOT/MaxForLive_Master"
REMOTE_SRC_DIR="$REPO_ROOT/Remote_Script/PDCFixer"
M4L_DEST_DIR="${1:-${M4L_DEST_DIR:-$HOME/Music/Ableton/User Library/Presets/Audio Effects/Max Audio Effect}}"
REMOTE_DEST_DIR="${REMOTE_DEST_DIR:-$HOME/Music/Ableton/User Library/Remote Scripts}"

# 1. Build and install Universal VST3 (PDCFixer + PDCFixer Master) + UI font
"$REPO_ROOT/VST3_Plugin/scripts/build_mac.sh"

# 2. Install Ableton Live Python MIDI Remote Script (User Library/Remote Scripts/PDCFixer)
if [ -d "$REMOTE_SRC_DIR" ]; then
    mkdir -p "$REMOTE_DEST_DIR"
    rm -rf "$REMOTE_DEST_DIR/PDCFixer"
    mkdir -p "$REMOTE_DEST_DIR/PDCFixer"
    cp -f "$REMOTE_SRC_DIR/__init__.py" "$REMOTE_DEST_DIR/PDCFixer/__init__.py"
    echo "Installed Ableton Remote Script to: $REMOTE_DEST_DIR/PDCFixer"
fi

# 3. Rebuild PDC_Master_Companion.amxd from .maxpat if python3 is available
if command -v python3 >/dev/null 2>&1 && [ -f "$M4L_SRC_DIR/PDC_Master_Companion.maxpat" ]; then
    python3 - "$M4L_SRC_DIR/PDC_Master_Companion.maxpat" "$M4L_SRC_DIR/PDC_Master_Companion.amxd" <<'PY'
import json, struct, sys

maxpat_path, amxd_path = sys.argv[1], sys.argv[2]
with open(maxpat_path, "r", encoding="utf-8") as f:
    text = f.read()
json.loads(text)  # validate JSON before writing
json_bytes = text.encode("utf-8")
header = b"ampf\x04\x00\x00\x00aaaameta\x04\x00\x00\x00\x00\x00\x00\x00ptch" + struct.pack("<I", len(json_bytes))
with open(amxd_path, "wb") as f:
    f.write(header + json_bytes)
PY
    echo "Packaged AMXD: $M4L_SRC_DIR/PDC_Master_Companion.amxd"
fi

# 3. Delete old AMXD copies and install the fresh MaxForLive_Master bundle
mkdir -p "$M4L_DEST_DIR"
find "$M4L_DEST_DIR" -maxdepth 2 -name "PDC_Master_Companion.amxd" -print -delete
rm -rf "$M4L_DEST_DIR/MaxForLive_Master"

DEST_BUNDLE="$M4L_DEST_DIR/MaxForLive_Master"
mkdir -p "$DEST_BUNDLE"
cp -f "$M4L_SRC_DIR/PDC_Master_Companion.amxd" "$DEST_BUNDLE/"
cp -f "$M4L_SRC_DIR/pdc_hybrid_master.js" "$DEST_BUNDLE/"
cp -f "$M4L_SRC_DIR/pdc_runner.js" "$DEST_BUNDLE/"
cp -f "$M4L_SRC_DIR/pdc_diff_ui.js" "$DEST_BUNDLE/"
if [ -d "$M4L_SRC_DIR/fonts" ]; then
    cp -R "$M4L_SRC_DIR/fonts" "$DEST_BUNDLE/fonts"
fi

echo "Installed Max for Live device to: $DEST_BUNDLE/PDC_Master_Companion.amxd"
