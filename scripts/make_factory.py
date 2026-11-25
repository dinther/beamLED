"""Builds src/factory_settings.h from a beamLED settings file (the page's Backup, or /api/backup).

A board with nothing saved starts with these presets, palettes, Auto, Sparkle and output levels.
The file's network, layout, Link and Art-Net target are left out: those belong to an installation.

    python scripts/make_factory.py <backup.json>
"""
import json
import os
import sys

KEEP = ["beamled", "paramOrder", "current", "output", "auto", "sparkle", "palettes", "presets"]
PRESET_DROP = ["changed", "fresh", "savedName"]  # state of the board it came from, not settings

src = json.load(open(sys.argv[1], encoding="utf-8"))
out = {k: src[k] for k in KEEP if k in src}
out["output"] = {k: v for k, v in out.get("output", {}).items() if k != "target"}
out["presets"] = [{k: v for k, v in p.items() if k not in PRESET_DROP} for p in out["presets"]]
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
