#!/usr/bin/env python3
"""Writes the notices of the third-party code inside Qt, from the lists Qt keeps next to it.
Usage: qt-notices.py <Qt source folder> <file to write>"""
import json
import pathlib
import sys

source, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
# Only the parts that end up in what Flatline ships.
SKIP = ("tests", "examples", "util", "cmake", "/android", "/windows", "/cocoa", "/wasm", "/ios", "/ohos", "/sqlite", "/libjpeg", "/testlib")
text = []
for file in sorted(source.glob("src/**/qt_attribution.json")):
    folder = str(file.parent.relative_to(source))
    if any(part in "/" + folder for part in SKIP):
        continue
    entries = json.loads(file.read_text(encoding="utf-8"), strict=False)
    for entry in entries if isinstance(entries, list) else [entries]:
        text.append("=" * 100)
        text.append(f"{entry.get('Name', folder)} {entry.get('Version', '')}".strip())
        text.append(f"License: {entry.get('License', entry.get('LicenseId', ''))}")
        notice = entry.get("Copyright", "")
        text.append("\n".join(notice) if isinstance(notice, list) else notice)
        names = entry.get("LicenseFiles", []) + [entry.get("LicenseFile", ""), entry.get("CopyrightFile", "")]
        for name in dict.fromkeys(filter(None, names)):
            path = file.parent / name
            if path.is_file():
                text += ["", path.read_text(encoding="utf-8", errors="replace").strip()]
        text.append("")
if len(text) < 50:
    sys.exit("Found too few notices in " + str(source))
out.write_text("Parts of Qt written by others, with their licenses.\n\n" + "\n".join(text), encoding="utf-8")
