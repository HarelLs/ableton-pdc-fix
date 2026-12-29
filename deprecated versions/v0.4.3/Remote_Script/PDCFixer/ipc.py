from __future__ import absolute_import, division, unicode_literals

import json
import os



def get_ipc_dir():
    override = os.environ.get("PDCFIXER_IPC_DIR", "").strip()
    if override:
        base = override
    elif os.name == "nt":
        local_app = os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
        base = os.path.join(local_app, "PDCFixer", "ipc")
    elif os.uname().sysname == "Darwin":
        base = os.path.join(os.path.expanduser("~"), "Library", "Caches", "PDCFixer", "ipc")
    else:
        base = os.path.join(os.path.expanduser("~"), ".cache", "pdcfixer", "ipc")

    os.makedirs(base, exist_ok=True)
    if os.name != "nt":
        try:
            os.chmod(base, 0o700)
        except Exception:
            pass
    return base


def _atomic_write_json(path, obj):
    tmp_path = path + ".tmp." + str(os.getpid())
    data = json.dumps(obj, separators=(",", ":"))
    with open(tmp_path, "w", encoding="utf-8") as f:
        f.write(data)
    os.replace(tmp_path, path)
