"""The user's choice whether the script may read the saved set (READ .ALS in PDCFixer Control).

It belongs to the user, not to a set: switched off, it stays off in every set and after a restart. The only place
that opens an .als asks here first (open_set), and so does everything that would only look at the file's date.
"""
from __future__ import absolute_import, division, unicode_literals

import json
import os

from .ipc import _atomic_write_json
from .setfile import SetReader


class ReadingIsOff(Exception):
    pass


def get_settings_dir():
    override = os.environ.get("PDCFIXER_IPC_DIR", "").strip()  # tests
    if override:
        return override
    home = os.path.expanduser("~")
    if os.name == "nt":
        return os.path.join(os.environ.get("APPDATA") or os.path.join(home, "AppData", "Roaming"), "PDCFixer")
    if os.uname().sysname == "Darwin":
        return os.path.join(home, "Library", "Application Support", "PDCFixer")
    return os.path.join(home, ".config", "pdcfixer")


class Settings(object):
    def __init__(self):
        self._path = os.path.join(get_settings_dir(), "settings.json")
        self.read_set = self._load()

    def _load(self):
        """Off until the user switches it on. A choice that can't be read counts as off."""
        if not os.path.lexists(self._path):
            return False
        try:
            with open(self._path, "r", encoding="utf-8") as f:
                return json.load(f)["readSet"] is True
        except Exception:
            return False

    def set_read_set(self, on):
        """False if the choice couldn't be saved: it then holds until Live is closed."""
        self.read_set = bool(on)
        try:
            os.makedirs(os.path.dirname(self._path), exist_ok=True)
            _atomic_write_json(self._path, {"readSet": self.read_set})
            return True
        except Exception:
            return False

    def open_set(self, path):
        if not self.read_set:
            raise ReadingIsOff("READ .ALS is off")
        return SetReader(path)
