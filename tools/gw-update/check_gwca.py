"""Validate GWCA's native StoC opcode map against the client's registration tables."""

import argparse
from collections import defaultdict
import csv
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys

from detect_build import PeFile


ROOT = Path(__file__).resolve().parents[2]
OPCODES = ROOT / "Dependencies/GWCA/include/GWCA/Packets/Opcodes.h"
PUSH = rb"(?:\x6a.|\x68.{4})"
# Each game-server registration pushes two table/count pairs and two zero keys.
REGISTER = re.compile(
    rb"(" + PUSH + rb")(" + PUSH + rb")" + PUSH * 2
    + rb"\x6a\x00\x6a\x00\xe8(.{4})\x83\xc4\x18\xc3", re.S
)
SLOTS = 0x1E8
UNREGISTERED = {0x4F, 0x55, 0x7F, 0x14A, 0x1DB}


def read_tables(path):
    image = PeFile(path.read_bytes())
    text = image.section(".text")
    base = image.image_base + text.virtual_address
    registrations = defaultdict(list)
    for match in REGISTER.finditer(image.data[text.raw_ptr:text.raw_ptr + text.raw_size]):
        destination = base + match.end(3) + int.from_bytes(match[3], "little", signed=True)
        count, table = [int.from_bytes(match[i][1:], "little") for i in (1, 2)]
        if 0 < count <= SLOTS and table:
            registrations[destination].append((count, table))
    if not registrations:
        sys.exit(f"No packet registrations in {path}")
    groups = max(registrations.values(), key=len)
    packets = {}
    for count, table in groups:
        offset = image.rva_to_offset(table - image.image_base)
        for row in range(count):
            fields, length, handler = struct.unpack_from("<III", image.data, offset + row * 12)
            if not base <= handler < base + text.virtual_size or length > 512:
                sys.exit(f"Unexpected packet descriptor at {table + row * 12:#x}")
            # Five connection messages acquire their lengths during startup.
            schema = struct.unpack_from(f"<{max(length, 1)}I", image.data, image.rva_to_offset(fields - image.image_base))
            header = schema[0]
            if header in packets or header >= SLOTS:
                sys.exit(f"Duplicate or out-of-range header {header:#x}")
            packets[header] = (length, schema, handler)
    missing = set(range(SLOTS)) - packets.keys()
    if missing != UNREGISTERED:
        sys.exit(f"Unexpected unregistered slots in {path.name} {list(map(hex, sorted(missing)))}")
    dynamic = sorted(h for h, (length, _, _) in packets.items() if not length)
    if dynamic != list(range(10, 15)):
        sys.exit(f"Unexpected runtime-sized schemas {dynamic}")
    print(f"{path.name} {hashlib.sha256(image.data).hexdigest()}  {len(packets)} handlers in {len(groups)} groups")
    return image, packets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("--previous", type=Path)
    parser.add_argument("--handlers", type=Path, help="Write packet handler addresses for ExportGwcaRanges.java")
    parser.add_argument("--ranges", type=Path, help="Ghidra ExportGwcaRanges.java TSV for this client")
    parser.add_argument("--check", type=Path, help="Path to the built gwca_client_check.exe")
    args = parser.parse_args()
    image, packets = read_tables(args.client)
    if args.handlers:
        args.handlers.write_text("".join(f"{handler:08x}\n" for _, _, handler in packets.values()), encoding="ascii")
    definitions = OPCODES.read_text(encoding="utf-8")
    opcodes = re.findall(r"^#define\s+(GAME_SMSG_\w+)\s+\((0x[\da-fA-F]+)( \+ GWCA_SMSG_SHIFT)?\)", definitions, re.M)
    if not opcodes or len(opcodes) != definitions.count("#define GAME_SMSG_"):
        sys.exit("Unrecognized opcode definitions")
    invalid = [name for name, value, shifted in opcodes if int(value, 16) + bool(shifted) not in packets]
    if invalid:
        sys.exit(f"Opcodes with no registered handler {invalid}")
    print(f"{len(opcodes)} named opcodes have handlers")
    if args.previous:
        _, old = read_tables(args.previous)
        changed = [hex(h) for h in packets if packets[h][:2] != old[h][:2]]
        if changed:
            sys.exit(f"Changed packet descriptors {changed}")
        print("478 static schemas and 5 runtime-sized header IDs match")
    if args.ranges:
        with args.ranges.open(encoding="utf-8") as stream:
            entries = {int(row["entry"], 16) for row in csv.DictReader(stream, delimiter="\t")}
        missing = [hex(h) for h, (_, _, handler) in packets.items() if handler not in entries]
        if missing:
            sys.exit(f"Packet handlers without a Ghidra function entry {missing}")
        print(f"{len(packets)} packet handlers begin at Ghidra function entries")
    if args.check:
        output = subprocess.check_output([args.check, args.client.resolve()], text=True)
        targets = {image.image_base + int(rva, 16) for rva in re.findall(r"^Target RVA (0x\w+)$", output, re.M)}
        if len(targets) != 40:
            sys.exit(f"Expected 40 manager targets, found {len(targets)}")
        if args.ranges and targets - entries:
            sys.exit(f"Unrecognized manager targets {list(map(hex, sorted(targets - entries)))}")
        print(f"{len(targets)} distinct client targets" + (" at Ghidra function entries" if args.ranges else ""))


if __name__ == "__main__":
    main()
