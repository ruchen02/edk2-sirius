#!/usr/bin/env python3
"""Extract the pieces of a stock (Sony) boot image the port needs.

The MSM8974 port needs two things from a stock Sony Xperia Z2 (D6503) boot
image:

  * the device tree container (QCDT) - LK picks the board device tree from it
    and refuses to hand a device tree to the payload it cannot match, so the
    stock one is passed through unchanged;
  * the stock ramdisk, to keep a generated image structurally close to what the
    bootloader expects (and because fastboot's flash path validates images as
    Android boot images, which carry one).

Both formats this device can hold are handled:

  * a Sony "S1 boot" image (what the D6503 boot partition contains - an ARM ELF
    with kernel/qcdt/ramdisk segments and a Sony trailer holding the kernel
    command line):
        python3 scripts/extract_stock_bootimg.py --sony-elf device-backup/full/boot.img
  * an Android boot image ("ANDROID!" magic), whose device trees may be a QCDT
    blob appended to the kernel:
        python3 scripts/extract_stock_bootimg.py stock-boot.img

Everything found is written next to --output-dir and the device trees are
decoded, so the memory map the port has to agree with can be read straight from
the stock firmware.
"""

import argparse
import json
import pathlib
import struct
import sys

ANDROID_MAGIC = b"ANDROID!"
QCDT_MAGIC = b"QCDT"
FDT_MAGIC = 0xD00DFEED
ELF_MAGIC = b"\x7fELF"

FDT_BEGIN_NODE = 1
FDT_END_NODE = 2
FDT_PROP = 3
FDT_NOP = 4
FDT_END = 9


class Fdt:
    """Minimal flattened-device-tree walker."""

    def __init__(self, blob: bytes):
        if struct.unpack_from(">I", blob, 0)[0] != FDT_MAGIC:
            raise ValueError("not a device tree blob")
        (
            _magic,
            self.totalsize,
            self.off_struct,
            self.off_strings,
            self.off_mem_rsvmap,
            self.version,
            _last_comp_version,
            _boot_cpuid,
            self.size_strings,
            self.size_struct,
        ) = struct.unpack_from(">10I", blob, 0)
        self.blob = blob

    def string(self, offset: int) -> str:
        end = self.blob.index(b"\x00", self.off_strings + offset)
        return self.blob[self.off_strings + offset : end].decode("utf-8", "replace")

    def property(self, name: str, raw: bytes):
        if name in ("compatible", "bootargs", "model", "device_type", "status"):
            return raw.rstrip(b"\x00").decode("utf-8", "replace")
        if len(raw) % 4 == 0 and len(raw) <= 16:
            values = struct.unpack(f">{len(raw) // 4}I", raw)
            if len(values) == 1:
                return values[0]
            return list(values)
        return raw.hex()

    def walk(self):
        """Return (root_node, reservations)."""
        reservations = []
        pos = self.off_mem_rsvmap
        while True:
            address, size = struct.unpack_from(">QQ", self.blob, pos)
            pos += 16
            if address == 0 and size == 0:
                break
            reservations.append({"address": address, "size": size})

        pos = self.off_struct
        root = None
        stack = []
        while True:
            token = struct.unpack_from(">I", self.blob, pos)[0]
            pos += 4
            if token == FDT_BEGIN_NODE:
                end = self.blob.index(b"\x00", pos)
                name = self.blob[pos:end].decode("utf-8", "replace")
                pos = (end + 4) & ~3
                node = {"name": name or "/", "props": {}, "children": []}
                if stack:
                    stack[-1]["children"].append(node)
                elif root is None:
                    root = node
                else:
                    raise ValueError("multiple root nodes in device tree")
                stack.append(node)
            elif token == FDT_END_NODE:
                stack.pop()
            elif token == FDT_PROP:
                length, nameoff = struct.unpack_from(">II", self.blob, pos)
                pos += 8
                raw = self.blob[pos : pos + length]
                pos = (pos + length + 3) & ~3
                name = self.string(nameoff)
                stack[-1]["props"][name] = self.property(name, raw)
            elif token == FDT_NOP:
                continue
            elif token == FDT_END:
                break
            else:
                raise ValueError(f"unexpected FDT token {token:#x} at {pos - 4:#x}")
        return root, reservations


def parse_android_header(blob: bytes) -> dict:
    if blob[:8] != ANDROID_MAGIC:
        raise ValueError("not an Android boot image (no ANDROID! magic)")
    fields = struct.unpack_from("<8I", blob, 8)
    header = {
        "kernel_size": fields[0],
        "kernel_addr": fields[1],
        "ramdisk_size": fields[2],
        "ramdisk_addr": fields[3],
        "second_size": fields[4],
        "second_addr": fields[5],
        "tags_addr": fields[6],
        "page_size": fields[7],
    }
    # The Qualcomm variant puts dt_size where AOSP puts header_version.
    extra = struct.unpack_from("<I", blob, 0x28)[0]
    header["dt_size"] = extra
    header["header_version"] = extra
    return header


def extract_android_sections(blob: bytes, header: dict) -> dict:
    page = header["page_size"]
    if page == 0 or page & (page - 1):
        raise ValueError(f"implausible page size {page}")

    sections = {}
    offset = page
    for name, size in (
        ("kernel", header["kernel_size"]),
        ("ramdisk", header["ramdisk_size"]),
        ("second", header["second_size"]),
    ):
        if size == 0:
            sections[name] = b""
            continue
        sections[name] = blob[offset : offset + size]
        offset += (size + page - 1) // page * page
    return sections


def parse_elf32(blob: bytes):
    """Minimal ELF32 program-header reader (no pyelftools dependency)."""
    if blob[:4] != ELF_MAGIC:
        raise ValueError("not an ELF image")
    if blob[4] != 1:
        raise ValueError("only 32-bit ELF images are supported")

    entry = struct.unpack_from("<I", blob, 0x18)[0]
    phoff = struct.unpack_from("<I", blob, 0x1C)[0]
    phentsize = struct.unpack_from("<H", blob, 0x2A)[0]
    phnum = struct.unpack_from("<H", blob, 0x2C)[0]

    headers = []
    for index in range(phnum):
        off = phoff + index * phentsize
        (p_type, p_offset, p_vaddr, p_paddr, p_filesz,
         p_memsz, p_flags, p_align) = struct.unpack_from("<8I", blob, off)
        headers.append(
            {
                "type": p_type,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "paddr": p_paddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
            }
        )
    return entry, headers


def sony_elf_segments(blob: bytes) -> tuple[list[dict], bytes]:
    """Return the PT_LOAD segments of a Sony S1 image and its trailer."""
    entry, headers = parse_elf32(blob)
    segments = [
        {
            "paddr": h["paddr"],
            "vaddr": h["vaddr"],
            "size": h["filesz"],
            "data": blob[h["offset"] : h["offset"] + h["filesz"]],
        }
        for h in headers
        if h["type"] == 1 and h["filesz"]
    ]
    if not segments:
        raise ValueError("no loadable segments")
    trailer = blob[max(h["offset"] + h["filesz"] for h in headers) :]
    return segments, trailer


def classify_sony_elf(blob: bytes) -> dict:
    """Pull the interesting pieces out of a Sony S1/ELF boot image.

    The kernel cmdline and the device tree address live in the Sony trailer
    that follows the segments (that is why the image is not a plain ELF file).
    """
    segments, trailer = sony_elf_segments(blob)
    out = {"segments": segments, "kernel": None, "ramdisk": None, "qcdt": None, "cmdline": None}

    for segment in segments:
        data = segment["data"]
        if data[:4] == QCDT_MAGIC or QCDT_MAGIC in data[:64]:
            out["qcdt"] = segment
        elif data[:2] == b"\x1f\x8b" or data[:6] == b"070701":
            out["ramdisk"] = segment

    if out["qcdt"] is None:
        raise ValueError("no QCDT segment found in the image")

    kernel = [s for s in segments if s not in (out["qcdt"], out["ramdisk"])]
    if kernel:
        out["kernel"] = min(kernel, key=lambda s: s["paddr"])

    if len(trailer) >= 8:
        qcdt_addr, = struct.unpack_from("<I", trailer, 4)
        end = trailer.find(b"\x00", 8)
        if end > 8:
            out["cmdline"] = trailer[8:end].decode("ascii", "replace")
        out["qcdt_addr"] = qcdt_addr

    return out


def parse_qcdt(blob: bytes, base: int) -> dict:
    """Parse a QCDT container that starts at `base` inside `blob`.

    Entry offsets are relative to the start of the QCDT (that is how LK walks
    the container), so all sizes below are computed against `base`.
    """
    version, num_entries = struct.unpack_from("<II", blob, base + 4)
    entries = []
    pos = base + 12
    for _ in range(num_entries):
        platform_id, variant_id, subtype_id, soc_rev, offset, size = struct.unpack_from(
            "<6I", blob, pos
        )
        pos += 24
        if base + offset + size > len(blob):
            raise ValueError("QCDT entry out of range")
        entries.append(
            {
                "platform_id": platform_id,
                "variant_id": variant_id,
                "subtype_id": subtype_id,
                "soc_rev": soc_rev,
                "offset": offset,
                "size": size,
                "blob_offset": base + offset,
            }
        )
    end = pos
    if entries:
        end = max(end, max(e["blob_offset"] + e["size"] for e in entries))
    return {"version": version, "num_entries": num_entries, "entries": entries, "end": end}


def find_qcdt(blob: bytes):
    base = blob.find(QCDT_MAGIC)
    while base >= 0:
        try:
            qcdt = parse_qcdt(blob, base)
            if 0 < qcdt["num_entries"] < 64:
                return base, qcdt
        except (struct.error, ValueError):
            pass
        base = blob.find(QCDT_MAGIC, base + 4)
    return None, None


def collect(node: dict, path: str = ""):
    here = f"{path}/{node['name']}" if path else "/"
    rows = [(here, node)]
    for child in node["children"]:
        rows += collect(child, here)
    return rows


def decode_dtb(blob: bytes) -> dict:
    fdt = Fdt(blob)
    root, reservations = fdt.walk()
    rows = collect(root)
    summary = {
        "size": len(blob),
        "model": root["props"].get("model"),
        "compatible": root["props"].get("compatible"),
        "msm_id": root["props"].get("qcom,msm-id"),
        "board_id": root["props"].get("qcom,board-id"),
        "pmic_id": root["props"].get("qcom,pmic-id"),
        "bootargs": None,
        "memory": [],
        "reserved_memory": [],
        "dt_reservations": reservations,
    }
    for path, node in rows:
        props = node["props"]
        if path.endswith("/chosen") and "bootargs" in props:
            summary["bootargs"] = props["bootargs"]
        if props.get("device_type") == "memory" and "reg" in props:
            summary["memory"].append({"path": path, "reg": props["reg"]})
        if "/reserved-memory/" in path and "reg" in props:
            summary["reserved_memory"].append(
                {
                    "path": path,
                    "reg": props["reg"],
                    "no_map": "no-map" in props,
                    "compatible": props.get("compatible"),
                }
            )
    return summary


def report_qcdt(qcdt_blob: bytes, outdir: pathlib.Path, prefix: str, report: dict) -> None:
    """Decode every device tree in an extracted QCDT blob."""
    qcdt = parse_qcdt(qcdt_blob, 0)
    report["qcdt"] = {
        "version": qcdt["version"],
        "num_entries": qcdt["num_entries"],
        "entries": [
            {k: v for k, v in entry.items() if k != "blob_offset"}
            for entry in qcdt["entries"]
        ],
    }
    report["device_trees"] = []

    for index, entry in enumerate(qcdt["entries"]):
        dtb = qcdt_blob[entry["blob_offset"] : entry["blob_offset"] + entry["size"]]
        dtb_path = outdir / f"{prefix}-dt-{index}.dtb"
        dtb_path.write_bytes(dtb)
        print(
            f"\nDTB {index}: platform 0x{entry['platform_id']:08x} "
            f"variant 0x{entry['variant_id']:08x} subtype 0x{entry['subtype_id']:08x} "
            f"soc_rev 0x{entry['soc_rev']:x} -> {dtb_path}"
        )
        try:
            summary = decode_dtb(dtb)
        except (ValueError, struct.error, IndexError) as exc:
            print(f"  (not a decodable device tree: {exc})")
            continue

        report["device_trees"].append({"entry": entry, "summary": summary})
        print(f"  model        : {summary['model']}")
        print(f"  compatible   : {summary['compatible']}")
        print(f"  qcom,msm-id  : {summary['msm_id']}")
        print(f"  qcom,board-id: {summary['board_id']}")
        for mem in summary["memory"]:
            print(f"  memory       : {mem['reg']}")
        if summary["reserved_memory"]:
            print("  reserved-memory:")
            for res in summary["reserved_memory"]:
                flag = " (no-map)" if res["no_map"] else ""
                print(f"    {res['path']}: {res['reg']}{flag}")
        if summary["dt_reservations"]:
            print("  DTB reservation map (address, size):")
            for res in summary["dt_reservations"]:
                print(f"    0x{res['address']:x} 0x{res['size']:x}")


def extract_sony_elf(blob: bytes, outdir: pathlib.Path, prefix: str, report: dict) -> int:
    """Handle a Sony S1/ELF image (what the D6503 boot partition holds)."""
    found = classify_sony_elf(blob)
    report["format"] = "sony-elf"
    report["segments"] = [
        {"paddr": s["paddr"], "size": s["size"]} for s in found["segments"]
    ]

    print("Sony S1 (ELF) boot image:")
    for segment in found["segments"]:
        print(f"  segment @0x{segment['paddr']:08x}: {segment['size']} bytes")
    if found.get("qcdt_addr") is not None:
        print(f"  trailer   : qcdt address 0x{found['qcdt_addr']:08x}")
    if found["cmdline"]:
        print(f"  cmdline   : {found['cmdline']}")
        report["cmdline"] = found["cmdline"]

    written = []
    for name, key in (("kernel", "kernel"), ("ramdisk", "ramdisk")):
        segment = found[key]
        if not segment:
            continue
        path = outdir / f"{prefix}-{name}"
        path.write_bytes(segment["data"])
        written.append(path)
        print(f"  extracted {name:8s} -> {path} ({segment['size']} bytes)")

    qcdt_segment = found["qcdt"]
    qcdt_path = outdir / f"{prefix}-qcdt.bin"
    qcdt_path.write_bytes(qcdt_segment["data"])
    written.append(qcdt_path)
    print(
        f"  extracted qcdt     -> {qcdt_path} ({qcdt_segment['size']} bytes)"
    )

    if found["cmdline"]:
        cmdline_path = outdir / f"{prefix}-cmdline"
        cmdline_path.write_text(found["cmdline"] + "\n")
        written.append(cmdline_path)
        print(f"  extracted cmdline  -> {cmdline_path}")

    report_qcdt(qcdt_segment["data"], outdir, prefix, report)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", help="stock boot image (Sony S1/ELF or Android)")
    parser.add_argument("--output-dir", default="device-originals")
    parser.add_argument(
        "--prefix", default="d6503", help="file name prefix for the extracted pieces"
    )
    args = parser.parse_args()

    image = pathlib.Path(args.image)
    blob = image.read_bytes()
    outdir = pathlib.Path(args.output_dir)
    outdir.mkdir(parents=True, exist_ok=True)

    report = {"image": str(image), "size": len(blob)}

    if blob[:4] == ELF_MAGIC:
        status = extract_sony_elf(blob, outdir, args.prefix, report)
        (outdir / f"{args.prefix}-bootimg.json").write_text(json.dumps(report, indent=2))
        return status

    try:
        header = parse_android_header(blob)
    except ValueError as exc:
        raise SystemExit(f"{image}: {exc}")

    report["format"] = "android"
    report["header"] = header
    print("Android boot image header:")
    for key in ("kernel_size", "kernel_addr", "ramdisk_size", "ramdisk_addr",
                "second_size", "second_addr", "tags_addr", "page_size"):
        print(f"  {key:14s} = 0x{header[key]:x}")
    print(f"  header_version/dt_size = 0x{header['header_version']:x}")

    try:
        sections = extract_android_sections(blob, header)
    except ValueError as exc:
        raise SystemExit(str(exc))

    for name, data in sections.items():
        if not data:
            continue
        path = outdir / f"{args.prefix}-{name}"
        path.write_bytes(data)
        print(f"  extracted {name:8s} -> {path} ({len(data)} bytes)")

    base, qcdt = find_qcdt(blob)
    if qcdt is None:
        print("no QCDT blob found in the image", file=sys.stderr)
        return 1

    qcdt_path = outdir / f"{args.prefix}-qcdt.bin"
    qcdt_data = blob[base : qcdt["end"]]
    qcdt_path.write_bytes(qcdt_data)
    print(f"\nQCDT at 0x{base:x}: version {qcdt['version']}, {qcdt['num_entries']} entries")
    print(f"  extracted -> {qcdt_path} ({len(qcdt_data)} bytes)")

    report_qcdt(qcdt_data, outdir, args.prefix, report)

    if (outdir / f"{args.prefix}-qcdt.bin").exists():
        print(
            "\nCompare the /memory and /reserved-memory output above with\n"
            "MSM8974Pkg/Include/Configuration/DeviceMemoryMap.h and the PcdSystemMemory*\n"
            "values in MSM8974Pkg/Devices/d6503.dsc - they must agree before booting\n"
            "anything that hands memory to an operating system."
        )

    (outdir / f"{args.prefix}-bootimg.json").write_text(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
