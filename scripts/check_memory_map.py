#!/usr/bin/env python3
"""Sanity-check MSM8974Pkg/Include/Configuration/DeviceMemoryMap.h.

The table drives the MMU and, through BuildMemoryAllocationHob(), what the DXE
GCD considers reserved. Two failure modes are easy to introduce by hand and very
hard to see later:

  * overlapping entries - the same physical range described twice, and with
    different memory types. DxeCore then allocates memory that another entry
    says is reserved, and the pool's bookkeeping comes apart in ways that only
    show up much later (a corrupted pool header somewhere else entirely);
  * accidental overlap between a reserved DDR region and a register window.

This script parses the table as text and reports overlaps and type conflicts.
It is a build-time sanity check, not a full memory-map validator.
"""

import argparse
import pathlib
import re
import sys

ENTRY = re.compile(
    r"^\{\s*0x([0-9a-fA-F]+)\s*,\s*0x([0-9a-fA-F]+)\s*,\s*\"([^\"]*)\"\s*,"
    r"\s*([A-Za-z_]+)\s*,\s*([A-Za-z_]+)\s*,\s*([A-Za-z_]+)\s*,\s*([A-Za-z_]+)\s*,\s*([A-Za-z_]+)\s*\}",
)


def parse(path: pathlib.Path):
    entries = []
    for number, line in enumerate(path.read_text().splitlines(), start=1):
        match = ENTRY.match(line.strip())
        if not match:
            continue
        address = int(match.group(1), 16)
        length = int(match.group(2), 16)
        if address == 0 and length == 0:
            continue  # terminator
        entries.append(
            {
                "line": number,
                "address": address,
                "length": length,
                "end": address + length,
                "name": match.group(3),
                "hob": match.group(4),
                "resource": match.group(5),
                "memory_type": match.group(7),
                "attributes": match.group(8),
            }
        )
    return entries


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "path",
        nargs="?",
        default="MSM8974Pkg/Include/Configuration/DeviceMemoryMap.h",
    )
    args = parser.parse_args()

    path = pathlib.Path(args.path)
    entries = parse(path)
    if not entries:
        raise SystemExit(f"{path}: no memory regions found")

    entries.sort(key=lambda e: e["address"])
    print(f"{path}: {len(entries)} regions")
    for entry in entries:
        print(
            f"  0x{entry['address']:08x}-0x{entry['end'] - 1:08x} "
            f"{entry['length'] / 1024:8.1f} KiB {entry['name']:<20} "
            f"{entry['hob']:<7} {entry['resource']:<9} {entry['memory_type']}"
        )

    failures = 0
    for previous, current in zip(entries, entries[1:]):
        if current["address"] < previous["end"]:
            overlap = previous["end"] - current["address"]
            print(
                f"\nOVERLAP: '{previous['name']}' (line {previous['line']}) and "
                f"'{current['name']}' (line {current['line']}) share "
                f"0x{overlap:x} bytes\n"
                f"  {previous['name']}: 0x{previous['address']:08x}-0x{previous['end'] - 1:08x}"
                f" ({previous['memory_type']}, {previous['hob']})\n"
                f"  {current['name']}: 0x{current['address']:08x}-0x{current['end'] - 1:08x}"
                f" ({current['memory_type']}, {current['hob']})",
                file=sys.stderr,
            )
            failures += 1

    # A region handed to the OS as usable memory must not sit inside a register
    # window, and vice versa.
    usable = [e for e in entries if e["memory_type"] == "Conv"]
    registers = [e for e in entries if e["resource"] == "MMAP_IO"]
    for u in usable:
        for r in registers:
            if u["address"] < r["end"] and r["address"] < u["end"]:
                print(
                    f"\nTYPE CONFLICT: usable '{u['name']}' overlaps register "
                    f"window '{r['name']}'",
                    file=sys.stderr,
                )
                failures += 1

    if failures:
        print(f"\n{failures} problem(s) found", file=sys.stderr)
        return 1

    print("\nno overlaps, no usable/register conflicts")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
