"""Record the exact asset load order observed in one isolated OpenStarbound run."""

import argparse
from collections import Counter
import json
from pathlib import Path
import re


def observe(directory, role):
    fixture = json.loads((directory / "fixture.json").read_text(encoding="utf-8"))
    name = "starbound" if role == "client" else "starbound_server"
    log = (directory / "logs" / f"{name}.log").read_text(encoding="utf-8", errors="replace")
    runtime = json.loads((directory / "storage" / f"{name}.config").read_text(encoding="utf-8"))
    expected = [Path(a["path"]).resolve() for a in fixture["requested_asset_order"]]
    actual = [Path(p).resolve() for p in re.findall(r"Loading assets from: '([^']+)'", log)]
    revisions = re.findall(r"Source ID: ([0-9a-f]{40})", log)
    return {
        "role": role,
        "source_id": revisions[0] if revisions else None,
        "expected_source_id": fixture["revision"],
        "source_id_matches": bool(revisions) and revisions[0] == fixture["revision"],
        "asset_order": [p.as_posix() for p in actual],
        "same_asset_set": Counter(expected) == Counter(actual),
        "same_asset_order": expected == actual,
        "workshop_auto_include": runtime.get("includeUGC"),
        "workshop_auto_load_messages": log.count("Loading mods from user generated content"),
        "graceful_shutdown": (
            "Application: stopped gracefully" if role == "client" else "Server shutdown gracefully"
        ) in log,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("role", choices=("client", "server"))
    args = parser.parse_args()
    directory = args.directory.resolve(strict=True)
    result = observe(directory, args.role)
    text = json.dumps(result, ensure_ascii=False, indent=2)
    print(text)
    try:
        with (directory / "observed-assets.json").open("x", encoding="utf-8") as report:
            report.write(text + "\n")
    except FileExistsError:
        pass
    ok = (result["same_asset_set"] and result["source_id_matches"] and result["graceful_shutdown"]
          and result["workshop_auto_include"] is False and not result["workshop_auto_load_messages"])
    raise SystemExit(0 if ok else 1)
