#!/usr/bin/env bash
# Builds web/dist/pdcfix.js for plugins.harellesnick.com: the plug-in's real UI code as WebAssembly,
# plus the page text from site.json. Needs Emscripten (em++) and Python 3.
#   bash web/build.sh                      build only
#   bash web/build.sh ../plugins-site      build and copy into a local copy of the site
set -euo pipefail
cd "$(dirname "$0")/.."

SRC=VST3_Plugin/src
OUT=web/dist
mkdir -p "$OUT"

em++ -std=c++17 -O2 -I web/shim -I "$SRC" \
  "$SRC"/master/pdc_master_ui*.cpp web/pdc_web.cpp web/pdc_web_demo.cpp \
  -sMODULARIZE=1 -sEXPORT_NAME=createPdcUi -sSINGLE_FILE=1 -sENVIRONMENT=web \
  -sALLOW_MEMORY_GROWTH=1 -sFILESYSTEM=0 -sEXPORTED_RUNTIME_METHODS=HEAPF32 \
  -o "$OUT/module.js"

# One file, loaded with a plain <script> tag, so it also works when the page is opened from disk.
python3 -I - "$SRC/core/pdc_version.h" "$OUT" <<'PY'
import json, pathlib, re, sys
version_header, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
version = re.search(r'#define PDCFIXER_VERSION_STR "([^"]+)"', version_header.read_text()).group(1)
content = json.loads(pathlib.Path("web/site.json").read_text())
content["version"] = version
parts = [
    f"// PDCFIX {version}: built by web/build.sh in ableton-pdc-fix. Do not edit here.",
    "(() => {",
    "window.PLUGIN_CONTENT = { ...window.PLUGIN_CONTENT, pdcfix: "
    + json.dumps(content, ensure_ascii=False, indent=1) + " };",
    (out / "module.js").read_text(),
    pathlib.Path("web/loader.js").read_text(),
    "})();",
]
(out / "pdcfix.js").write_text("\n".join(parts) + "\n")
print(f"built {out / 'pdcfix.js'} (PDCFIX {version})")
PY

if [ "${1:-}" ]; then
  mkdir -p "$1/previews"
  cp "$OUT/pdcfix.js" "$1/previews/pdcfix.js"
  echo "copied to $1/previews/pdcfix.js"
fi
