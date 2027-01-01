import argparse
import hashlib
import json
import re
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--bin", type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
versions = (root / "cmake/fork_versions.cmake").read_text(encoding="utf-8")


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def constant(name):
    match = re.search(rf"^set\({name} (\d+)\)", versions, re.M)
    require(match and 0 < int(match[1]) <= 2147483647, f"Invalid or missing {name}")
    return int(match[1])


version = constant("GWTOOLBOX_FORK_VERSION")
abi = constant("GWTOOLBOX_PLUGIN_ABI")
notes = (root / "GWToolboxdll/GWToolboxdll.patch.txt").read_text(encoding="utf-8-sig")
headings = [int(n) for n in re.findall(r"^## v(\d+) - \d{4}-\d{2}-\d{2}$", notes, re.M)]
require(headings == sorted(set(headings)), "Toolbox patch note revisions must be unique and increasing")
require(headings and headings[-1] == version, f"Expected Toolbox patch notes for v{version}")
require(re.search(r"^- \S", notes.rsplit("\n## ", 1)[-1], re.M), f"Missing patch notes for v{version}")

if args.bin:
    manifest = json.loads((args.bin / "GWToolboxdll.version.json").read_text(encoding="utf-8"))
    require(manifest.get("name") == "GWToolboxdll", "Unexpected manifest name")
    require(type(manifest.get("version")) is int and manifest["version"] == version,
            f"Expected integer manifest revision {version}")
    require(type(manifest.get("toolbox_abi")) is int and manifest["toolbox_abi"] == abi,
            f"Expected Toolbox ABI {abi}")
    require(manifest.get("build_id") and manifest.get("compiled_at"), "Missing build ID or timestamp")
    require("display_version" not in manifest, "The display version belongs in the DLL")
    digest = hashlib.sha256((args.bin / "GWToolboxdll.dll").read_bytes()).hexdigest()
    require(manifest.get("sha256") == digest, "Manifest SHA-256 does not match GWToolboxdll.dll")
    require((args.bin / "GWToolboxdll.pdb").stat().st_size > 0, "Missing local Toolbox symbols")

print(f"Toolbox v{version} release metadata is valid (ABI {abi}).")
