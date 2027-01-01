"""Build the import surface required by existing GWCA plugins, with no second runtime."""
from pathlib import Path
import hashlib
import json
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent.parent
linker, destination = sys.argv[1:]
target = Path(destination)
target.parent.mkdir(parents=True, exist_ok=True)

# 4.8.10 and the pinned 4.8.5 image export the same decorated C++ names.
legacy = (root / "native/LegacyExports.txt").read_text(encoding="ascii").splitlines()
digest = hashlib.sha256("\n".join(legacy).encode("ascii")).hexdigest()
if digest != "6bca86343375ff056bc98d4bc2e8976c69e28a140c2f67ab647ccb3ec0317b6e":
    raise SystemExit(f"Unexpected legacy GWCA export list ({len(legacy)} names)")

sdk = json.loads((root / "sdk/exports.json").read_text(encoding="utf-8"))
names = legacy + [sdk["validation_export"]] + [e["name"] for e in sdk["exports"]]
definition = target.with_suffix(".def")
definition.write_text("LIBRARY gwca.dll\nEXPORTS\n" + "".join(
    f'    {name}=GWToolboxdll.{name}\n' for name in names
), encoding="ascii")
args = [linker, "/nologo", "/dll", "/noentry", "/nodefaultlib", "/noimplib",
        "/machine:x86", "/Brepro", f"/def:{definition}", f"/out:{target}"]
if Path(linker).stem.lower() == "lld-link":
    # With only a .def file LLD enters import-library mode, even with /dll and /noimplib.
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        source = Path(tmp) / "empty.c"
        obj = source.with_suffix(".obj")
        source.touch()
        compiler = Path(linker).with_name("clang-cl.exe")
        subprocess.run([compiler, "/nologo", "-m32", "/c", "/Zl", f"/Fo{obj}", source], check=True)
        subprocess.run([*args, obj], check=True)
else:
    subprocess.run([*args, "/noexp", "/ignore:4001"], check=True)
if not target.is_file():
    raise SystemExit(f"Linker did not generate {target}")
