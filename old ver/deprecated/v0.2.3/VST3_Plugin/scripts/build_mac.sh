#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build-mac"

# First configure pass fetches vst3sdk; if Command Line Tools only (no Xcode.app),
# automatically patch Steinberg's xcodebuild version check and re-configure cleanly.
if ! cmake -S "$ROOT_DIR" -B "$BUILD_DIR"   -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"   -DCMAKE_BUILD_TYPE=Release; then
    DETECT_FILE="$BUILD_DIR/_deps/vst3sdk-src/cmake/modules/SMTG_DetectPlatform.cmake"
    if [ -f "$DETECT_FILE" ]; then
        echo "Patching SMTG_DetectPlatform.cmake for Command Line Tools..."
        sed -i '' 's/FATAL_ERROR "\[SMTG\] XCode 9/STATUS "[SMTG] XCode 9/' "$DETECT_FILE"
        cmake -S "$ROOT_DIR" -B "$BUILD_DIR"           -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"           -DCMAKE_BUILD_TYPE=Release
    else
        exit 1
    fi
fi

cmake --build "$BUILD_DIR" --target PDCFixer -j"$(sysctl -n hw.ncpu)"

# -print -quit instead of `| head`: with pipefail, find's SIGPIPE could abort the script.
VST3_BUNDLE="$(find "$BUILD_DIR/VST3" -maxdepth 2 -name 'PDCFixer.vst3' -type d -print -quit 2>/dev/null || true)"
if [ -z "$VST3_BUNDLE" ] || [ ! -d "$VST3_BUNDLE" ]; then
    echo "ERROR: PDCFixer.vst3 bundle not found under $BUILD_DIR/VST3 (build failed?)" >&2
    exit 1
fi
DEST_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
mkdir -p "$DEST_DIR"
rm -rf "$DEST_DIR/PDCFixer.vst3"
cp -R "$VST3_BUNDLE" "$DEST_DIR/PDCFixer.vst3"
xattr -cr "$DEST_DIR/PDCFixer.vst3" || true
codesign --force --deep --sign - "$DEST_DIR/PDCFixer.vst3" || true

echo "Installed Universal VST3 to: $DEST_DIR/PDCFixer.vst3"

# Auto-install bundled UI font (per-user, no sudo required)
FONT_SRC="$ROOT_DIR/fonts/JetBrainsMono-Medium.ttf"
if [ -f "$FONT_SRC" ]; then
    mkdir -p "$HOME/Library/Fonts"
    cp -f "$FONT_SRC" "$HOME/Library/Fonts/JetBrainsMono-Medium.ttf"
    echo "Installed UI font to: $HOME/Library/Fonts/JetBrainsMono-Medium.ttf"
fi
