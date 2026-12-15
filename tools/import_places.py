# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
"""Copies the user's HJ_ places from SkyrimNet's Places page into the plugin, for shipping.

The user marks run-off spots in game (SkyrimNet: Settings > History > Places) with names starting "HJ_"
("HJ_the hunters' camp"). SkyrimNet keeps each in overlay/places/<id>.yaml. This reads those files (it never
writes there) and writes skyrimnet/nosimo.canine_drives/places/hjalti_<slug>.yaml with the prefix stripped,
the record the plugin ships. The DLL treats both the same: HJ_ names (testing) and hjalti_* ids (shipped).

Once a spot ships, delete the HJ_ copy on the Places page so the two don't stand on top of each other.

  python import_places.py            write the records (replaces ones already there)
  python import_places.py --dry-run  only list what it would do
"""
import json
import re
import sys
from pathlib import Path

OVERLAY = Path(r"H:\CSVO\mods\SKSE Output\SKSE\Plugins\SkyrimNet\overlay\places")
PLUGIN_PLACES = Path(__file__).resolve().parent.parent / "skyrimnet" / "nosimo.canine_drives" / "places"
FIELDS = ("space", "location", "x", "y", "z", "radius")  # copied as written, in this order


def read_flat_yaml(path):
    """The places records are flat "key: value" lines."""
    out = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.lstrip().startswith("#") or ":" not in line:
            continue
        key, value = line.split(":", 1)
        value = value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = json.loads(value) if value[0] == '"' else value[1:-1].replace("''", "'")
        out[key.strip()] = value
    return out


def his_name(name):
    match = re.match(r"(?i)hj[_ ]+(.+)", name)
    return match.group(1).strip() if match else None


def slug(name):
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")[:40] or "spot"


def main():
    dry = "--dry-run" in sys.argv
    if not OVERLAY.is_dir():
        sys.exit(f"No places folder at {OVERLAY}")
    found = 0
    for path in sorted(OVERLAY.glob("*.yaml")):
        record = read_flat_yaml(path)
        name = his_name(record.get("name", ""))
        if not name:
            continue
        found += 1
        if not record.get("space"):
            print(f"  skip {path.name}: no space")
            continue
        new_id = "hjalti_" + slug(name)
        lines = [f"id: {new_id}", f"name: {json.dumps(name, ensure_ascii=False)}"]
        lines += [f"{key}: {record[key]}" for key in FIELDS if record.get(key, "") != ""]
        target = PLUGIN_PLACES / f"{new_id}.yaml"
        print(f"  {path.name} -> places/{target.name}  ({name})")
        if not dry:
            PLUGIN_PLACES.mkdir(parents=True, exist_ok=True)
            target.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{found} HJ_ place(s){' (dry run)' if dry else ''}")


if __name__ == "__main__":
    main()
