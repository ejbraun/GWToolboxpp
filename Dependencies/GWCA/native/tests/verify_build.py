"""Check the x86 GWCA export surface and native Toolbox plugin bindings."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys


REFERENCE_SHA256 = "b33375229bcb06e415b71246ba317966c0ec6c76f71f284bc49f1783685e1975"
EXPORT = re.compile(r"^\s*\d+\s+[\dA-F]+\s+[\dA-F]{8}\s+(\S+)", re.M)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path, help="GWToolboxdll.dll or the standalone gwca_tests.exe")
    parser.add_argument("plugins", nargs="*", type=Path)
    parser.add_argument("--reference", type=Path, default=Path(__file__).resolve().parents[2] / "bin/gwca.dll")
    parser.add_argument("--dumpbin", default="dumpbin.exe")
    args = parser.parse_args()

    def dump(binary, option):
        return subprocess.check_output([args.dumpbin, "/nologo", option, binary]).decode("ascii", errors="replace")

    reference = args.reference.read_bytes()
    if hashlib.sha256(reference).hexdigest() != REFERENCE_SHA256:
        sys.exit("Expected the pinned 4.8.5.0 reference DLL")
    expected = set(EXPORT.findall(dump(args.reference, "/exports")))
    actual = set(EXPORT.findall(dump(args.host, "/exports")))
    if len(expected) != 790:
        sys.exit("Could not read all 790 reference exports")
    errors = []
    for symbol in sorted(expected - actual):
        errors.append(f"Missing export {symbol}")
    print(f"{args.host.name} exports {len(actual & expected)}/{len(expected)} reference names and {len(actual - expected)} others")
    for binary in [args.host, *args.plugins]:
        imports = dump(binary, "/imports")
        if re.search(r"^\s*gwca\.dll\s*$", imports, re.I | re.M):
            errors.append(f"{binary.name} still imports gwca.dll")
        if reference in binary.read_bytes():
            errors.append(f"{binary.name} embeds the reference DLL")
        if binary == args.host:
            continue
        provider = None
        imported = set()
        for line in imports.splitlines():
            if line.strip().lower().endswith(".dll"):
                provider = line.strip().lower()
            elif provider == args.host.name.lower() and len(line.split()) == 2:
                imported.add(line.split()[1])
        if not imported:
            errors.append(f"{binary.name} does not import {args.host.name}")
        for symbol in sorted(imported - actual):
            errors.append(f"{binary.name} imports unknown host symbol {symbol}")
        print(f"{binary.name} imports {len(imported & expected)} GWCA names from {args.host.name}")
    if errors:
        sys.exit("\n".join(errors))


if __name__ == "__main__":
    main()
