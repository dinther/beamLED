"""Builds src/factory_settings.h from a beamLED presets file (the page's Download presets, or
/api/presetsfile; an older settings file with presets works too).

A board with no presets file starts with these presets, palettes, Auto, Sparkle and levels, and
Reset factory presets brings them back. For a site: its set, built into its firmware.

    python scripts/make_factory.py <presets.json>
"""
import json
import os
import sys

KEEP = ["paramOrder", "current", "output", "effectBrightness", "sparkleBrightness", "auto", "sparkle", "palettes", "presets"]
PRESET_DROP = ["changed", "fresh", "savedName", "factory"]  # state of the board it came from, not presets

src = json.load(open(sys.argv[1], encoding="utf-8"))
out = {k: src[k] for k in KEEP if k in src}
out["output"] = {k: v for k, v in out.get("output", {}).items() if k != "target"}
out = {"beamled": 1, **out}  # the factory file's mark (as read by the firmware)
out["presets"] = [{k: v for k, v in p.items() if k not in PRESET_DROP} for p in out["presets"]]
out["palettes"] = [{k: v for k, v in p.items() if k != "factory"} for p in out["palettes"]]
text = json.dumps(out, separators=(",", ":"), ensure_ascii=True)
assert ")json\"" not in text

dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "factory_settings.h")
with open(dst, "w", encoding="utf-8", newline="\n") as f:
    f.write("// Made by scripts/make_factory.py from a settings file: the presets a board starts with\n")
    f.write("#pragma once\n\n")
    f.write("static const char FACTORY_SETTINGS[] = R\"json(")
    # one preset or palette per line, so changes read well in a diff
    f.write(text.replace("},{\"name\"", "},\n{\"name\""))
    f.write(")json\";\n")
print(f"{len(out['presets'])} presets, {len(out['palettes'])} palettes, {len(text)} bytes -> {os.path.normpath(dst)}")
