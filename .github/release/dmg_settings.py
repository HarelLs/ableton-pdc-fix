# dmgbuild settings for the PDCFIX disk image. Run from the repo root after filling dmg-stage/.
stage = "dmg-stage"

format = "UDZO"
files = [
    f"{stage}/PDCFixer.vst3",
    f"{stage}/PDCFixer.component",
    f"{stage}/PDCFixer",
    f"{stage}/Ableton User Library",
    f"{stage}/Read me first.txt",
    f"{stage}/Optional font.ttf",
    f"{stage}/Licenses",
]
# The system folders: a shortcut cannot point into "the current user's" home folder.
symlinks = {"VST3 folder": "/Library/Audio/Plug-Ins/VST3",
            "Components folder": "/Library/Audio/Plug-Ins/Components"}

# dmgbuild also picks up dmg-background@2x.png for Retina screens.
background = ".github/release/dmg-background.png"
icon = "VST3_Plugin/resource/PDCFixer.icns"
window_rect = ((200, 80), (640, 640))
default_view = "icon-view"
show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False
icon_size = 72
text_size = 12

icon_locations = {
    "PDCFixer.vst3": (170, 105),
    "VST3 folder": (470, 105),
    "PDCFixer.component": (170, 225),
    "Components folder": (470, 225),
    "Ableton User Library": (130, 385),
    "PDCFixer": (510, 385),
    "Read me first.txt": (170, 545),
    "Optional font.ttf": (320, 545),
    "Licenses": (470, 545),
}
