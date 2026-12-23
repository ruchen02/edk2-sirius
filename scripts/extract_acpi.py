#!/usr/bin/env python3
"""Extract ACPI tables from a firmware image, installer or any other blob.

Written for the Windows-on-ARM goal: the drivers in a Windows image bind to
Qualcomm-specific ACPI identifiers, so the reference for an MSM8974 device is
the Windows-10-ARM32 package built for the Lumia 930 (same SoC). Point this at
that package's UEFI image and it will find and dump every ACPI table inside it,
with the header fields decoded - which is what the placeholders in
MSM8974Pkg/AcpiTables/DSDT.asl have to be replaced with.

    python3 scripts/extract_acpi.py <image or directory> --output-dir device-originals/acpi

Tables are located by their signatures and validated by their length field and
checksum, so a signature that merely happens to appear in code or data is
skipped. DSDTs and SSDTs are additionally listed with their namespace-ish
strings (device names and _HID values) so the interesting parts are visible
without a decompiler in reach.
"""

import argparse
import pathlib
import re
import struct
import sys

SIGNATURES = [
    b"FACP",
    b"FACS",
    b"APIC",
    b"GTDT",
    b"DBG2",
    b"DSDT",
    b"SSDT",
    b"CSRT",
    b"FPDT",
    b"SPCR",
    b"SDEV",
    b"TPM2",
    b"MCFG",
    b"IORT",
    b"BGRT",
    b"PPTT",
    b"SPMI",
]

HEADER_SIZE = 36
MAX_TABLE = 0x400000  # 4 MiB: bigger than any real ACPI table


def looks_like_table(blob: bytes, offset: int) -> int:
    """Return the length if a valid table header sits at offset, else 0."""
    if offset + HEADER_SIZE > len(blob):
        return 0

    length = struct.unpack_from("<I", blob, offset + 4)[0]
    if length < HEADER_SIZE or length > MAX_TABLE or offset + length > len(blob):
        return 0

    table = blob[offset : offset + length]
    if sum(table) & 0xFF:
        return 0  # checksum must be zero

    revision = blob[offset + 8]
    if revision == 0 or revision > 0x20:
        return 0

    return length


def describe(blob: bytes, offset: int, length: int) -> dict:
    return {
        "signature": blob[offset : offset + 4].decode("ascii", "replace"),
        "length": length,
        "revision": blob[offset + 8],
        "oem_id": blob[offset + 10 : offset + 16].decode("ascii", "replace").strip(),
        "oem_table_id": blob[offset + 16 : offset + 24].decode("ascii", "replace").strip(),
        "offset": offset,
    }


def strings(blob: bytes, minimum: int = 4) -> list:
    out = []
    for match in re.finditer(rb"[ -~]{%d,}" % minimum, blob):
        text = match.group().decode("ascii", "replace")
        out.append(text)
    return out


def scan(blob: bytes, name: str, outdir: pathlib.Path, dump: bool) -> list:
    found = []
    for signature in SIGNATURES:
        start = 0
        while True:
            offset = blob.find(signature, start)
            if offset < 0:
                break
            start = offset + 4

            length = looks_like_table(blob, offset)
            if not length:
                continue

            table = blob[offset : offset + length]
            info = describe(blob, offset, length)
            found.append(info)
            print(
                f"  {info['signature']} at 0x{offset:08x}  {length:6} bytes  "
                f"rev {info['revision']}  oem '{info['oem_id']}' "
                f"table '{info['oem_table_id']}'"
            )

            if dump:
                path = outdir / f"{name}-{info['signature']}-{offset:x}.aml"
                path.write_bytes(table)

                if info["signature"] in ("DSDT", "SSDT"):
                    # Namespace strings: device names and _HID values live here.
                    interesting = [
                        s
                        for s in strings(table, 4)
                        if s.startswith("_") or s[:1].isupper() or "QCOM" in s.upper()
                    ]
                    print("      " + " | ".join(interesting[:40]))

    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", help="firmware image, installer or directory to scan")
    parser.add_argument("--output-dir", default="device-originals/acpi")
    parser.add_argument(
        "--no-dump",
        action="store_true",
        help="only list the tables found, do not write them out",
    )
    args = parser.parse_args()

    target = pathlib.Path(args.image)
    if not target.exists():
        raise SystemExit(f"{target} does not exist")

    files = [target]
    if target.is_dir():
        files = sorted(p for p in target.rglob("*") if p.is_file())

    outdir = pathlib.Path(args.output_dir)
    if not args.no_dump:
        outdir.mkdir(parents=True, exist_ok=True)

    total = 0
    for path in files:
        blob = path.read_bytes()
        if not blob:
            continue

        # Skip unless the file looks plausibly like it contains tables.
        if not any(signature in blob for signature in SIGNATURES):
            continue

        print(f"{path} ({len(blob)} bytes)")
        found = scan(blob, path.name, outdir, not args.no_dump)
        total += len(found)
        if not found:
            print("  (no valid ACPI tables)")

    print(f"\n{total} table(s) found")
    if total and not args.no_dump:
        print(f"written to {outdir}")
        if total and any(p.suffix == ".aml" for p in outdir.iterdir()):
            print("decompile any of them with:  iasl -d <file>.aml")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
