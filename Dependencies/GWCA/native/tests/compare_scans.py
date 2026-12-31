"""Compare the reference and native results for recorded scanner calls on the same offline image."""

import csv
from pathlib import Path
import subprocess
import sys


def replay(program, image):
    output = subprocess.check_output([program, image], text=True)
    return [(site, operation, int(rva, 16)) for site, operation, rva in csv.reader(output.splitlines())]


def main():
    reference, native, *images = sys.argv[1:]
    if not images:
        sys.exit("Expected both replay executables and at least one client image")
    for image in images:
        baseline = replay(reference, Path(image).resolve())
        actual = replay(native, Path(image).resolve())
        if len(baseline) != 317 or len(actual) != 317:
            sys.exit("Expected 317 recorded scanner calls")
        differences = 0
        for before, after in zip(baseline, actual):
            if before[:2] != after[:2] or not after[2]:
                sys.exit(f"Missing or reordered call {before} -> {after}")
            if before == after:
                continue
            # The original searches for bytes containing live pointers in a separately mapped image.
            if before[0] not in {"0x0001565D", "0x00015666"} or before[2]:
                sys.exit(f"Different target {before} -> {after}")
            differences += 1
        print(f"{Path(image).name}  {len(actual) - differences} identical results, {differences} recovered frame lookups")


if __name__ == "__main__":
    main()
