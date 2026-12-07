"""Translate factory assets into a fixture for the host tests (no Android JSON runtime)."""

import json
import sys
from pathlib import Path


def cpp(value):
    if isinstance(value, bool):
        return str(value).lower()
    return f"{float(value)}f"


def fixture(name, directory):
    style = json.loads((directory / f"{name}.json").read_text(encoding="utf-8"))["style"]
    yield "{"
    yield f'    auto &preset = presets.emplace_back();\n    preset.name = "{name}";'
    for key, value in style["smartReverb"].items():
        member = "smartReverbEnabled" if key == "enabled" else key
        yield f"    preset.snapshot.{member} = {cpp(value)};"
    eq = style["vocalDynamicEq"]
    for band in eq["bands"] if eq["enabled"] else []:
        fields = ("frequencyHz", "q", "thresholdDb", "ratio", "attackMs", "releaseMs",
                  "depthDb", "isActive")
        values = ", ".join(cpp(band[key]) for key in fields)
        yield f"    preset.vocal.dynamicEqBands[preset.vocal.dynamicEqBandCount++] = {{{values}}};"
    yield "}"


asset_dir, output = map(Path, sys.argv[1:])
names = ("intimate_vocal", "vintage_warmth", "wide_ambient")
output.write_text("\n".join(line for name in names for line in fixture(name, asset_dir)) + "\n",
                  encoding="utf-8")
