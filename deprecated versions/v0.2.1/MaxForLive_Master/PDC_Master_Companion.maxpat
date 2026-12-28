{
  "patcher": {
    "fileversion": 1,
    "appversion": {
      "major": 8,
      "minor": 6,
      "revision": 0,
      "architecture": "x64",
      "modernui": 1
    },
    "classnamespace": "box",
    "rect": [
      100.0,
      100.0,
      588.0,
      450.0
    ],
    "openinpresentation": 1,
    "bglocked": 0,
    "default_fontsize": 11.0,
    "default_fontname": "Arial",
    "gridsize": [
      15.0,
      15.0
    ],
    "devicewidth": 528.0,
    "boxes": [
      {
        "box": {
          "id": "obj-in",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            20,
            20,
            60,
            22
          ],
          "text": "plugin~",
          "outlettype": [
            "signal",
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-out",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            20,
            60,
            65,
            22
          ],
          "text": "plugout~",
          "outlettype": [
            "signal",
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-mono-sum",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            20,
            100,
            32,
            22
          ],
          "text": "+~",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-mono-half",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            20,
            130,
            46,
            22
          ],
          "text": "*~ 0.5",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-scope-delay",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            20,
            160,
            95,
            22
          ],
          "text": "delay~ 24000 0",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-hover",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 4,
          "patching_rect": [
            20,
            200,
            42,
            22
          ],
          "text": "hover @mode 1",
          "outlettype": [
            "",
            "",
            "",
            ""
          ],
          "saved_object_attributes": {
            "mode": 1
          }
        }
      },
      {
        "box": {
          "id": "obj-hover-in",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 3,
          "patching_rect": [
            20,
            230,
            160,
            22
          ],
          "text": "route btn_remove_all btn_stop",
          "outlettype": [
            "",
            "",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-hover-out",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 3,
          "patching_rect": [
            190,
            230,
            160,
            22
          ],
          "text": "route btn_remove_all btn_stop",
          "outlettype": [
            "",
            "",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-red-on",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            20,
            260,
            160,
            35
          ],
          "text": "bgcolor 0.34 0.08 0.10 1., activebgcolor 0.34 0.08 0.10 1., bordercolor 0.85 0.20 0.24 1., activetextcolor 1. 0.88 0.88 1.",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-red-off",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            190,
            260,
            160,
            35
          ],
          "text": "bgcolor 0.102 0.11 0.125 1., activebgcolor 0.102 0.11 0.125 1., bordercolor 0.165 0.341 0.616 1., activetextcolor 0.72 0.75 0.80 1.",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-stop-on",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            20,
            300,
            160,
            35
          ],
          "text": "bgcolor 0.34 0.08 0.10 1., activebgcolor 0.34 0.08 0.10 1., bordercolor 0.85 0.20 0.24 1., activetextcolor 1. 0.88 0.88 1.",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-stop-off",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            190,
            300,
            160,
            35
          ],
          "text": "bgcolor 0.102 0.11 0.125 1., activebgcolor 0.102 0.11 0.125 1., bordercolor 0.165 0.341 0.616 1., activetextcolor 0.72 0.75 0.80 1.",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-title",
          "maxclass": "comment",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            10,
            10,
            286,
            15
          ],
          "text": "PDCFIX",
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            10,
            4,
            286,
            15
          ],
          "fontname": "JetBrains Mono Medium",
          "fontface": 0,
          "fontsize": 11.0,
          "textjustification": 1,
          "textcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ]
        }
      },
      {
        "box": {
          "id": "obj-lbl-modes",
          "maxclass": "comment",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            10,
            21,
            286,
            10
          ],
          "text": "DELAY MODES",
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            10,
            20,
            286,
            10
          ],
          "fontname": "JetBrains Mono Medium",
          "fontface": 0,
          "fontsize": 6.8,
          "textjustification": 1,
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ]
        }
      },
      {
        "box": {
          "id": "obj-mode-0",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            120,
            20,
            140,
            28
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            10,
            31,
            140,
            28
          ],
          "mode": 1,
          "rounded": 0.0,
          "text": "LOCK TO PLAYHEAD",
          "texton": "LOCK TO PLAYHEAD",
          "parameter_enable": 1,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "activetextcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 8.5,
          "fontface": 0,
          "annotation_name": "Lock to Playhead",
          "annotation": "Adds 0 extra delay and reports missing latency so audio hits dead on the playhead.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Lock to Playhead",
              "parameter_shortname": "Playhead",
              "parameter_type": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                1
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-msg-mode0",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            120,
            52,
            74,
            22
          ],
          "text": "set_mode 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-mode-1",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            268,
            20,
            140,
            28
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            156,
            31,
            140,
            28
          ],
          "mode": 1,
          "rounded": 0.0,
          "text": "SNAP TO BAR",
          "texton": "SNAP TO BAR",
          "parameter_enable": 1,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "activetextcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 8.5,
          "fontface": 0,
          "annotation_name": "Snap to Bar",
          "annotation": "Wraps track latency to the closest whole bar for tempo-synced LFOs and sidechains.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Snap to Bar",
              "parameter_shortname": "Bar",
              "parameter_type": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-msg-mode1",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            268,
            52,
            74,
            22
          ],
          "text": "set_mode 1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-btn-scan",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            120,
            86,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            156,
            89,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activebgcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "activetextcolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "SCAN",
          "parameter_enable": 1,
          "annotation_name": "Scan Project",
          "annotation": "Scans all tracks, Groups, Returns, and Master to sync latencies and refresh the table.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Scan",
              "parameter_shortname": "Scan",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          },
          "outputmode": 0,
          "texton": "SCAN"
        }
      },
      {
        "box": {
          "id": "obj-btn-stop",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            208,
            202,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            156,
            114,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.45,
            0.11,
            0.14,
            1.0
          ],
          "activebgoncolor": [
            0.45,
            0.11,
            0.14,
            1.0
          ],
          "textcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "activetextcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "STOP",
          "parameter_enable": 1,
          "varname": "btn_stop",
          "annotation_name": "Stop",
          "annotation": "Stops an active Scan, Ping All, or Auto Add Listeners run immediately.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Stop Scan",
              "parameter_shortname": "Stop",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          },
          "outputmode": 0,
          "texton": "STOP"
        }
      },
      {
        "box": {
          "id": "obj-msg-stop",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            208,
            226,
            56,
            22
          ],
          "text": "stop_all",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-btn-auto",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            120,
            202,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            10,
            64,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.082,
            0.086,
            0.098,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.306,
            0.325,
            0.361,
            1.0
          ],
          "activetextcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "active": 0,
          "text": "AUTO ADD LISTENERS",
          "parameter_enable": 1,
          "annotation_name": "Auto Add Listeners",
          "annotation": "Copies PDCFixer from Track 1 onto missing channels. Place 1 instance on Track 1 and Scan to enable.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Auto Add Listeners",
              "parameter_shortname": "Add",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          },
          "textoffcolor": [
            0.306,
            0.325,
            0.361,
            1.0
          ],
          "outputmode": 0,
          "texton": "AUTO ADD LISTENERS"
        }
      },
      {
        "box": {
          "id": "obj-msg-auto",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            120,
            236,
            74,
            22
          ],
          "text": "auto_insert",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-btn-ping",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            174,
            86,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            10,
            89,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "PING ALL LISTENERS",
          "parameter_enable": 1,
          "annotation_name": "Ping All",
          "annotation": "Sends a silent 1-sample impulse through Start+End pairs to measure exact plugin latency.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Ping All",
              "parameter_shortname": "Ping",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          },
          "outputmode": 0,
          "texton": "PING ALL LISTENERS"
        }
      },
      {
        "box": {
          "id": "obj-msg-ping",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            174,
            120,
            60,
            22
          ],
          "text": "ping_all",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-tog-start",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            120,
            146,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            156,
            64,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "activetextcolor": [
            0.65,
            0.69,
            0.75,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "ADD PRE-FX LISTENERS",
          "texton": "ADD PRE-FX LISTENERS",
          "parameter_enable": 1,
          "annotation_name": "Add Pre-FX Listeners",
          "annotation": "When ON, Auto Add Listeners also places a Start ping listener after instruments.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Include Start",
              "parameter_shortname": "+Start",
              "parameter_type": 2
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-msg-start",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            120,
            174,
            100,
            22
          ],
          "text": "set_with_start $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-btn-rem",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            298,
            202,
            140,
            20
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            10,
            114,
            140,
            20
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.45,
            0.11,
            0.14,
            1.0
          ],
          "activebgoncolor": [
            0.45,
            0.11,
            0.14,
            1.0
          ],
          "textcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "activetextcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "REMOVE ALL LISTENERS",
          "parameter_enable": 1,
          "varname": "btn_remove_all",
          "annotation_name": "Remove All Listeners",
          "annotation": "Deletes every PDCFixer listener from all tracks, Groups, Returns, and Master.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Remove All Listeners",
              "parameter_shortname": "Remove",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          },
          "outputmode": 0,
          "texton": "REMOVE ALL LISTENERS"
        }
      },
      {
        "box": {
          "id": "obj-msg-rem",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            298,
            226,
            74,
            22
          ],
          "text": "remove_all",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-status",
          "maxclass": "comment",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            20,
            310,
            274,
            11
          ],
          "text": "To start PDCFIX, place a listener on the first channel.",
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            16,
            140,
            274,
            11
          ],
          "fontname": "JetBrains Mono Medium",
          "fontface": 0,
          "fontsize": 7.0,
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ]
        }
      },
      {
        "box": {
          "id": "obj-stats",
          "maxclass": "comment",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            20,
            348,
            274,
            11
          ],
          "text": "On: 0 (0P)  Miss: 0  Max: 0 smp",
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            16,
            152,
            274,
            11
          ],
          "fontname": "JetBrains Mono Medium",
          "fontface": 0,
          "fontsize": 7.5,
          "textcolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ]
        }
      },
      {
        "box": {
          "id": "obj-status-bg",
          "maxclass": "panel",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            10,
            139,
            286,
            25
          ],
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            10,
            139,
            286,
            25
          ],
          "bgcolor": [
            0.047,
            0.051,
            0.059,
            1.0
          ],
          "border": 1,
          "bordercolor": [
            0.22,
            0.25,
            0.31,
            1.0
          ],
          "rounded": 0,
          "ignoreclick": 1
        }
      },
      {
        "box": {
          "id": "obj-tog-wave",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            324,
            52,
            86,
            17
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            306,
            6,
            86,
            17
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "activebgoncolor": [
            0.106,
            0.231,
            0.435,
            1.0
          ],
          "textcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "activetextcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "SHOW DIFF >",
          "texton": "< HIDE DIFF",
          "parameter_enable": 1,
          "annotation_name": "Spectrum Diff View",
          "annotation": "Expands the side panel to show the live spectrum and highlight the Ableton vs. PDCFIX diff.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Diff View",
              "parameter_shortname": "Diff",
              "parameter_type": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                0
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-sel-wave",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 3,
          "patching_rect": [
            324,
            260,
            48,
            22
          ],
          "text": "sel 0 1",
          "outlettype": [
            "bang",
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-w0",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            324,
            290,
            78,
            22
          ],
          "text": "setwidth 528",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-w1",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            410,
            290,
            78,
            22
          ],
          "text": "setwidth 736",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-tog-ab",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            324,
            86,
            58,
            17
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            460,
            6,
            58,
            17
          ],
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.851,
            0.451,
            0.122,
            1.0
          ],
          "activebgoncolor": [
            0.851,
            0.451,
            0.122,
            1.0
          ],
          "textcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "activetextcolor": [
            0.72,
            0.75,
            0.8,
            1.0
          ],
          "textoncolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "activetextoncolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "bordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "focusbordercolor": [
            0.165,
            0.341,
            0.616,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 7.0,
          "fontface": 0,
          "mode": 1,
          "text": "BYPASS",
          "texton": "BYPASS",
          "parameter_enable": 1,
          "annotation_name": "Bypass",
          "annotation": "True 0-latency A/B bypass. Sets all listeners to 0 smp passthrough to compare against stock Live.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Bypass",
              "parameter_shortname": "Bypass",
              "parameter_type": 2
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-msg-ab",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            324,
            114,
            105,
            22
          ],
          "text": "set_ab_bypass $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-cellblock",
          "maxclass": "jit.cellblock",
          "numinlets": 1,
          "numoutlets": 4,
          "patching_rect": [
            260,
            310,
            212,
            137
          ],
          "outlettype": [
            "list",
            "",
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            306,
            27,
            212,
            137
          ],
          "cols": 3,
          "rows": 2,
          "colwidth": 66,
          "rowheight": 17,
          "vscroll": 1,
          "hscroll": 0,
          "selmode": 3,
          "outmode": 0,
          "fontname": "JetBrains Mono Medium",
          "fontsize": 8.0,
          "bgcolor": [
            0.047,
            0.051,
            0.059,
            1.0
          ],
          "textcolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "hcellcolor": [
            0.059,
            0.125,
            0.239,
            1.0
          ],
          "bordercolor": [
            0.22,
            0.25,
            0.31,
            1.0
          ],
          "gridlinecolor": [
            0.13,
            0.14,
            0.16,
            1.0
          ],
          "annotation_name": "Latency Table",
          "annotation": "Click Track or Type to jump to a channel. Click Latency to toggle between ms and samples."
        }
      },
      {
        "box": {
          "id": "obj-prep-sel",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 1,
          "patching_rect": [
            260,
            474,
            120,
            22
          ],
          "text": "prepend select_cell",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-wave-lbl",
          "maxclass": "comment",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            536,
            4,
            192,
            13
          ],
          "text": "SPECTRUM  [ORIG / FIXED / DIFF]",
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            536,
            4,
            192,
            13
          ],
          "fontname": "JetBrains Mono Medium",
          "fontface": 0,
          "fontsize": 7.5,
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ]
        }
      },
      {
        "box": {
          "id": "obj-init",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 3,
          "patching_rect": [
            430,
            20,
            90,
            22
          ],
          "text": "live.thisdevice",
          "outlettype": [
            "bang",
            "int",
            "int"
          ]
        }
      },
      {
        "box": {
          "id": "obj-delay",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 1,
          "patching_rect": [
            430,
            50,
            60,
            22
          ],
          "text": "deferlow",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-init",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            430,
            80,
            35,
            22
          ],
          "text": "init",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-wave-sync",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            430,
            64,
            72,
            22
          ],
          "text": "outputvalue",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-dsp",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 4,
          "patching_rect": [
            430,
            115,
            65,
            22
          ],
          "text": "dspstate~",
          "outlettype": [
            "int",
            "float",
            "int",
            "int"
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-sr",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            430,
            145,
            45,
            22
          ],
          "text": "sr $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-js",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 8,
          "patching_rect": [
            220,
            235,
            165,
            22
          ],
          "text": "js pdc_hybrid_master.js",
          "outlettype": [
            "",
            "",
            "",
            "",
            "",
            "",
            "",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-node",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            220,
            270,
            220,
            22
          ],
          "text": "node.script pdc_runner.js @autostart 1",
          "outlettype": [
            "",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-scan",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            120,
            114,
            42,
            22
          ],
          "text": "bang",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-sel-auto",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            120,
            288,
            36,
            22
          ],
          "text": "sel 1",
          "outlettype": [
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-del-auto",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            162,
            288,
            56,
            22
          ],
          "text": "delay 90",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-rst-auto",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            224,
            288,
            40,
            22
          ],
          "text": "set 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-sel-ping",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            174,
            174,
            36,
            22
          ],
          "text": "sel 1",
          "outlettype": [
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-del-ping",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            216,
            174,
            56,
            22
          ],
          "text": "delay 90",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-rst-ping",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            278,
            174,
            40,
            22
          ],
          "text": "set 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-sel-scan",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            120,
            142,
            36,
            22
          ],
          "text": "sel 1",
          "outlettype": [
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-del-scan",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            162,
            142,
            56,
            22
          ],
          "text": "delay 90",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-rst-scan",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            224,
            142,
            40,
            22
          ],
          "text": "set 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-sel-rem",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            298,
            282,
            36,
            22
          ],
          "text": "sel 1",
          "outlettype": [
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-del-rem",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            340,
            282,
            56,
            22
          ],
          "text": "delay 90",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-rst-rem",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            402,
            282,
            40,
            22
          ],
          "text": "set 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-sel-stop",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 2,
          "patching_rect": [
            208,
            282,
            36,
            22
          ],
          "text": "sel 1",
          "outlettype": [
            "bang",
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-del-stop",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            250,
            282,
            56,
            22
          ],
          "text": "delay 90",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-rst-stop",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            312,
            282,
            40,
            22
          ],
          "text": "set 0",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-diff-ui",
          "maxclass": "jsui",
          "filename": "pdc_diff_ui.js",
          "jsarguments": [
            "---diffbuf"
          ],
          "border": 0,
          "ignoreclick": 1,
          "parameter_enable": 0,
          "numinlets": 1,
          "numoutlets": 1,
          "outlettype": [
            ""
          ],
          "patching_rect": [
            536,
            20,
            190,
            126
          ],
          "presentation": 1,
          "presentation_rect": [
            536,
            20,
            190,
            126
          ]
        }
      },
      {
        "box": {
          "id": "obj-chk-orig",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            536,
            175,
            61,
            15
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            536,
            149,
            61,
            15
          ],
          "mode": 1,
          "outputmode": 0,
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.16,
            0.17,
            0.21,
            1.0
          ],
          "activebgoncolor": [
            0.16,
            0.17,
            0.21,
            1.0
          ],
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "activetextcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "textoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "activetextoncolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "bordercolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "focusbordercolor": [
            0.925,
            0.937,
            0.957,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 6.8,
          "fontface": 0,
          "text": "[ ] ORIG",
          "texton": "✓ ORIG",
          "parameter_enable": 1,
          "annotation_name": "Show Orig Spectrum",
          "annotation": "Toggle the Original (uncompensated Ableton timing) spectrum trace.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Show Orig Spectrum",
              "parameter_shortname": "Orig",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                1
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-chk-fixed",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            600,
            175,
            61,
            15
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            600,
            149,
            61,
            15
          ],
          "mode": 1,
          "outputmode": 0,
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.075,
            0.165,
            0.325,
            1.0
          ],
          "activebgoncolor": [
            0.075,
            0.165,
            0.325,
            1.0
          ],
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "activetextcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "textoncolor": [
            0.231,
            0.51,
            0.965,
            1.0
          ],
          "activetextoncolor": [
            0.231,
            0.51,
            0.965,
            1.0
          ],
          "bordercolor": [
            0.231,
            0.51,
            0.965,
            1.0
          ],
          "focusbordercolor": [
            0.231,
            0.51,
            0.965,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 6.8,
          "fontface": 0,
          "text": "[ ] FIXED",
          "texton": "✓ FIXED",
          "parameter_enable": 1,
          "annotation_name": "Show Fixed Spectrum",
          "annotation": "Toggle the Fixed (live PDCFixer Master) spectrum trace.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Show Fixed Spectrum",
              "parameter_shortname": "Fixed",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                1
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-chk-diff",
          "maxclass": "live.text",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            664,
            175,
            62,
            15
          ],
          "outlettype": [
            "",
            ""
          ],
          "presentation": 1,
          "presentation_rect": [
            664,
            149,
            62,
            15
          ],
          "mode": 1,
          "outputmode": 0,
          "rounded": 0.0,
          "bgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "activebgcolor": [
            0.102,
            0.11,
            0.125,
            1.0
          ],
          "bgoncolor": [
            0.24,
            0.12,
            0.04,
            1.0
          ],
          "activebgoncolor": [
            0.24,
            0.12,
            0.04,
            1.0
          ],
          "textcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "activetextcolor": [
            0.541,
            0.565,
            0.608,
            1.0
          ],
          "textoncolor": [
            0.922,
            0.478,
            0.141,
            1.0
          ],
          "activetextoncolor": [
            0.922,
            0.478,
            0.141,
            1.0
          ],
          "bordercolor": [
            0.922,
            0.478,
            0.141,
            1.0
          ],
          "focusbordercolor": [
            0.922,
            0.478,
            0.141,
            1.0
          ],
          "fontname": "JetBrains Mono Medium",
          "fontsize": 6.8,
          "fontface": 0,
          "text": "[ ] DIFF",
          "texton": "✓ DIFF",
          "parameter_enable": 1,
          "annotation_name": "Show Diff Spectrum",
          "annotation": "Toggle the Diff spectrum trace highlighting the difference between Orig and Fixed.",
          "saved_attribute_attributes": {
            "valueof": {
              "parameter_longname": "Show Diff Spectrum",
              "parameter_shortname": "DiffTrace",
              "parameter_type": 2,
              "parameter_invisible": 2,
              "parameter_initial_enable": 1,
              "parameter_initial": [
                1
              ]
            }
          }
        }
      },
      {
        "box": {
          "id": "obj-msg-chk-orig",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            536,
            198,
            78,
            22
          ],
          "text": "show_orig $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-chk-fixed",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            618,
            198,
            82,
            22
          ],
          "text": "show_fixed $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-chk-diff",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            704,
            198,
            78,
            22
          ],
          "text": "show_diff $1",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-diff-buf",
          "maxclass": "newobj",
          "numinlets": 1,
          "numoutlets": 2,
          "patching_rect": [
            125,
            160,
            120,
            22
          ],
          "text": "buffer~ ---diffbuf 200 2",
          "outlettype": [
            "float",
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-bufsize",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            125,
            130,
            118,
            22
          ],
          "text": "sizeinsamps 4096 2",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-msg-bufinit",
          "maxclass": "message",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            504,
            64,
            54,
            22
          ],
          "text": "init_buf",
          "outlettype": [
            ""
          ]
        }
      },
      {
        "box": {
          "id": "obj-diff-cnt",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            125,
            190,
            108,
            22
          ],
          "text": "count~ 0 4096 1 1",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-poke-orig",
          "maxclass": "newobj",
          "numinlets": 3,
          "numoutlets": 1,
          "patching_rect": [
            20,
            220,
            108,
            22
          ],
          "text": "poke~ ---diffbuf 1",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-poke-fixed",
          "maxclass": "newobj",
          "numinlets": 3,
          "numoutlets": 1,
          "patching_rect": [
            134,
            220,
            108,
            22
          ],
          "text": "poke~ ---diffbuf 2",
          "outlettype": [
            "signal"
          ]
        }
      },
      {
        "box": {
          "id": "obj-qmetro",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            392,
            220,
            62,
            22
          ],
          "text": "qmetro 33",
          "outlettype": [
            "bang"
          ]
        }
      },
      {
        "box": {
          "id": "obj-snap",
          "maxclass": "newobj",
          "numinlets": 2,
          "numoutlets": 1,
          "patching_rect": [
            392,
            250,
            68,
            22
          ],
          "text": "snapshot~",
          "outlettype": [
            "float"
          ]
        }
      },
      {
        "box": {
          "id": "obj-bg",
          "maxclass": "panel",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            0,
            0,
            528,
            169
          ],
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            0,
            0,
            528,
            169
          ],
          "bgcolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "border": 1,
          "bordercolor": [
            0.165,
            0.176,
            0.204,
            1.0
          ],
          "rounded": 0,
          "background": 1,
          "ignoreclick": 1
        }
      },
      {
        "box": {
          "id": "obj-bg-wave",
          "maxclass": "panel",
          "numinlets": 1,
          "numoutlets": 0,
          "patching_rect": [
            527,
            0,
            209,
            169
          ],
          "outlettype": [],
          "presentation": 1,
          "presentation_rect": [
            527,
            0,
            209,
            169
          ],
          "bgcolor": [
            0.067,
            0.071,
            0.078,
            1.0
          ],
          "border": 1,
          "bordercolor": [
            0.165,
            0.176,
            0.204,
            1.0
          ],
          "rounded": 0,
          "background": 1,
          "ignoreclick": 1
        }
      }
    ],
    "lines": [
      {
        "patchline": {
          "source": [
            "obj-in",
            0
          ],
          "destination": [
            "obj-out",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-in",
            1
          ],
          "destination": [
            "obj-out",
            1
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-mode-0",
            0
          ],
          "destination": [
            "obj-msg-mode0",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-mode0",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-mode-1",
            0
          ],
          "destination": [
            "obj-msg-mode1",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-mode1",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            6
          ],
          "destination": [
            "obj-mode-0",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            7
          ],
          "destination": [
            "obj-mode-1",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-scan",
            0
          ],
          "destination": [
            "obj-msg-scan",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-ping",
            0
          ],
          "destination": [
            "obj-msg-ping",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-ping",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-tog-wave",
            0
          ],
          "destination": [
            "obj-sel-wave",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-wave",
            0
          ],
          "destination": [
            "obj-msg-w0",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-wave",
            1
          ],
          "destination": [
            "obj-msg-w1",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-w0",
            0
          ],
          "destination": [
            "obj-init",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-w1",
            0
          ],
          "destination": [
            "obj-init",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-in",
            0
          ],
          "destination": [
            "obj-mono-sum",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-in",
            1
          ],
          "destination": [
            "obj-mono-sum",
            1
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-mono-sum",
            0
          ],
          "destination": [
            "obj-mono-half",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-mono-half",
            0
          ],
          "destination": [
            "obj-scope-delay",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover",
            0
          ],
          "destination": [
            "obj-hover-in",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover",
            2
          ],
          "destination": [
            "obj-hover-out",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover-in",
            0
          ],
          "destination": [
            "obj-msg-red-on",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover-out",
            0
          ],
          "destination": [
            "obj-msg-red-off",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-red-on",
            0
          ],
          "destination": [
            "obj-btn-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-red-off",
            0
          ],
          "destination": [
            "obj-btn-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover-in",
            1
          ],
          "destination": [
            "obj-msg-stop-on",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-hover-out",
            1
          ],
          "destination": [
            "obj-msg-stop-off",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-stop-on",
            0
          ],
          "destination": [
            "obj-btn-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-stop-off",
            0
          ],
          "destination": [
            "obj-btn-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            4
          ],
          "destination": [
            "obj-btn-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            5
          ],
          "destination": [
            "obj-scope-delay",
            1
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-tog-ab",
            0
          ],
          "destination": [
            "obj-msg-ab",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-ab",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-tog-start",
            0
          ],
          "destination": [
            "obj-msg-start",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-start",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-auto",
            0
          ],
          "destination": [
            "obj-msg-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-auto",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-stop",
            0
          ],
          "destination": [
            "obj-msg-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-stop",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-rem",
            0
          ],
          "destination": [
            "obj-msg-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-rem",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-init",
            0
          ],
          "destination": [
            "obj-delay",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-delay",
            0
          ],
          "destination": [
            "obj-msg-init",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-init",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-dsp",
            1
          ],
          "destination": [
            "obj-msg-sr",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-sr",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            0
          ],
          "destination": [
            "obj-status",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            1
          ],
          "destination": [
            "obj-stats",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            2
          ],
          "destination": [
            "obj-cellblock",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-js",
            3
          ],
          "destination": [
            "obj-node",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-node",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-cellblock",
            0
          ],
          "destination": [
            "obj-prep-sel",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-prep-sel",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-delay",
            0
          ],
          "destination": [
            "obj-msg-wave-sync",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-wave-sync",
            0
          ],
          "destination": [
            "obj-tog-wave",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-scan",
            0
          ],
          "destination": [
            "obj-js",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-btn-auto",
            0
          ],
          "destination": [
            "obj-sel-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-auto",
            0
          ],
          "destination": [
            "obj-del-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-del-auto",
            0
          ],
          "destination": [
            "obj-rst-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-rst-auto",
            0
          ],
          "destination": [
            "obj-btn-auto",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-btn-ping",
            0
          ],
          "destination": [
            "obj-sel-ping",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-ping",
            0
          ],
          "destination": [
            "obj-del-ping",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-del-ping",
            0
          ],
          "destination": [
            "obj-rst-ping",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-rst-ping",
            0
          ],
          "destination": [
            "obj-btn-ping",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-btn-scan",
            0
          ],
          "destination": [
            "obj-sel-scan",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-scan",
            0
          ],
          "destination": [
            "obj-del-scan",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-del-scan",
            0
          ],
          "destination": [
            "obj-rst-scan",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-rst-scan",
            0
          ],
          "destination": [
            "obj-btn-scan",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-btn-rem",
            0
          ],
          "destination": [
            "obj-sel-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-rem",
            0
          ],
          "destination": [
            "obj-del-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-del-rem",
            0
          ],
          "destination": [
            "obj-rst-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-rst-rem",
            0
          ],
          "destination": [
            "obj-btn-rem",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-btn-stop",
            0
          ],
          "destination": [
            "obj-sel-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-sel-stop",
            0
          ],
          "destination": [
            "obj-del-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-del-stop",
            0
          ],
          "destination": [
            "obj-rst-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-rst-stop",
            0
          ],
          "destination": [
            "obj-btn-stop",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-delay",
            0
          ],
          "destination": [
            "obj-msg-bufsize",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-bufsize",
            0
          ],
          "destination": [
            "obj-diff-buf",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-delay",
            0
          ],
          "destination": [
            "obj-msg-bufinit",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-bufinit",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-sr",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-scope-delay",
            0
          ],
          "destination": [
            "obj-poke-orig",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-diff-cnt",
            0
          ],
          "destination": [
            "obj-poke-orig",
            1
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-mono-half",
            0
          ],
          "destination": [
            "obj-poke-fixed",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-diff-cnt",
            0
          ],
          "destination": [
            "obj-poke-fixed",
            1
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-tog-wave",
            0
          ],
          "destination": [
            "obj-qmetro",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-qmetro",
            0
          ],
          "destination": [
            "obj-snap",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-diff-cnt",
            0
          ],
          "destination": [
            "obj-snap",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-snap",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-chk-orig",
            0
          ],
          "destination": [
            "obj-msg-chk-orig",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-chk-orig",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-chk-fixed",
            0
          ],
          "destination": [
            "obj-msg-chk-fixed",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-chk-fixed",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-chk-diff",
            0
          ],
          "destination": [
            "obj-msg-chk-diff",
            0
          ]
        }
      },
      {
        "patchline": {
          "source": [
            "obj-msg-chk-diff",
            0
          ],
          "destination": [
            "obj-diff-ui",
            0
          ]
        }
      }
    ],
    "dependency_cache": [
      {
        "name": "pdc_hybrid_master.js",
        "bootpath": ".",
        "type": "TEXT",
        "implicit": 1
      },
      {
        "name": "pdc_runner.js",
        "bootpath": ".",
        "type": "TEXT",
        "implicit": 1
      },
      {
        "name": "pdc_diff_ui.js",
        "bootpath": ".",
        "type": "TEXT",
        "implicit": 1
      }
    ],
    "autosave": 0
  }
}