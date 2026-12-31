"""Build the import surface required by existing GWCA plugins, with no second runtime."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
linker, destination = sys.argv[1:]
target = Path(destination)
target.parent.mkdir(parents=True, exist_ok=True)

# 4.8.10 and the pinned 4.8.5 image export the same decorated C++ names.
dump = subprocess.check_output([linker, "/dump", "/exports", root / "bin/gwca.dll"])
legacy = sorted(re.findall(r"^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)", dump.decode("ascii", "replace"), re.M))
digest = hashlib.sha256("\n".join(legacy).encode("ascii")).hexdigest()
if digest != "6bca86343375ff056bc98d4bc2e8976c69e28a140c2f67ab647ccb3ec0317b6e":
    raise SystemExit(f"Unexpected legacy GWCA export list ({len(legacy)} names)")

sdk = json.loads((root / "sdk/exports.json").read_text(encoding="utf-8"))
names = legacy + [sdk["validation_export"]] + [e["name"] for e in sdk["exports"]]
definition = target.with_suffix(".def")
definition.write_text("LIBRARY gwca.dll\nEXPORTS\n" + "".join(
    f'    {name}=GWToolboxdll.{name}\n' for name in names
), encoding="ascii")
subprocess.run([linker, "/nologo", "/dll", "/noentry", "/nodefaultlib", "/noimplib",
                "/noexp", "/ignore:4001", "/machine:x86", "/Brepro", f"/def:{definition}", f"/out:{target}"], check=True)
