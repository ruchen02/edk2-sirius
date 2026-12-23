#!/usr/bin/env python3
"""Assemble a flashable image that chain-loads EDK2 on an MSM8974 device.

There are two packaging modes:

1. ``--sony-elf <stock boot.img>`` - **preferred for the D6503**. The stock boot
   partition of this device holds a Sony "S1 boot" image: a 32-bit ARM ELF whose
   PT_LOAD segments describe what LK should load where

       kernel   @ 0x00008000   (entry point, an ARM zImage)
       qcdt     @ 0x01E00000   (device tree container - where LK looks for it)
       ramdisk  @ 0x02000000

   followed by a Sony trailer holding the kernel command line and the image
   signature. This mode rewrites that image: the kernel segment becomes the
   EDK2 firmware volume, pointed at ``--uefi-base`` (0x7CC00000) with the ELF
   entry set to the same address, while the qcdt, the ramdisk and the trailer
   are copied through untouched. LK then loads the firmware where it was linked
   and jumps straight into it - no BootShim, no zImage wrapper, and the DTB
   still ends up where LK expects it.

2. default (Android boot image + BootShim) - the layout the MSM8905/MSM8909
   ports use: a zImage-like header, BootShim, then the firmware volume, with
   the QCDT passed to mkbootimg. Use it for bootloaders that only accept
   Android boot images.

    boot.img kernel := [ 64 byte zImage-like header ]
                       [ BootShim ]
                       [ EDK2 firmware volume (MSM8974PKG_UEFI.fd) ]

    * LK loads the kernel at `base + kernel_offset` (0x00008000 for MSM8974,
      since its DRAM starts at 0x00000000) and jumps to it, so the branch in
      the header runs first.
    * BootShim then copies the firmware volume to UEFI_BASE (0x7CC00000) and
      jumps into it.
    * The QCDT (device tree container) is passed through unchanged from the
      stock device image - LK uses it to pick the board's device tree and
      refuses to pass a device tree it cannot match.
"""

import argparse
import pathlib
import struct
import subprocess
import sys

ZIMAGE_HEADER_SIZE = 0x40
ZIMAGE_BRANCH_OFFSET = 0x20
ZIMAGE_BRANCH_INSN = 0xEA000006  # branch from 0x20 to 0x40 (+8 for the pipeline)
ZIMAGE_MAGIC = 0x016F2818
ARM_NOP = 0xE1A00000

PT_LOAD = 1
ELF32_EHDR_SIZE = 0x34
ELF32_PHDR_SIZE = 0x20


def payload_offset(bootshim_bin: pathlib.Path) -> int:
    """Offset of the payload inside BootShim.bin (i.e. distance to _Payload).

    objcopy pads the last section, so the binary can be longer than the
    distance to the _Payload label; appending the FD to the whole binary would
    shift it and BootShim would then copy from the wrong address.
    """
    shim_elf = bootshim_bin.with_suffix(".elf")
    if not shim_elf.exists():
        return len(bootshim_bin.read_bytes())

    try:
        nm = subprocess.run(
            ["arm-linux-gnueabi-nm", str(shim_elf)],
            check=True,
            capture_output=True,
            text=True,
        ).stdout
    except (FileNotFoundError, subprocess.CalledProcessError):
        return len(bootshim_bin.read_bytes())

    start = None
    payload = None
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        addr = int(parts[0], 16)
        if parts[2] == "_start" and start is None:
            start = addr
        elif parts[2] == "_Payload":
            payload = addr

    if start is None or payload is None:
        raise SystemExit("could not find _start/_Payload in BootShim.elf")

    return payload - start


def build_kernel(bootshim_bin: pathlib.Path, fd: pathlib.Path) -> bytes:
    shim = bootshim_bin.read_bytes()[: payload_offset(bootshim_bin)]
    firmware = fd.read_bytes()

    header = bytearray(ZIMAGE_HEADER_SIZE)
    for offset in range(0, ZIMAGE_BRANCH_OFFSET, 4):
        struct.pack_into("<I", header, offset, ARM_NOP)
    struct.pack_into("<I", header, ZIMAGE_BRANCH_OFFSET, ZIMAGE_BRANCH_INSN)
    struct.pack_into("<I", header, 0x24, ZIMAGE_MAGIC)
    struct.pack_into("<I", header, 0x28, 0)
    struct.pack_into(
        "<I", header, 0x2C, ZIMAGE_HEADER_SIZE + len(shim) + len(firmware)
    )
    struct.pack_into("<I", header, 0x30, 0x04030201)

    return bytes(header) + shim + firmware


#
# Sony "S1 boot" ELF images (what the D6503 boot partition actually holds).
#

def parse_elf32(blob: bytes):
    if blob[:4] != b"\x7fELF":
        raise SystemExit("--sony-elf expects the stock image: not an ELF")
    if blob[4] != 1:
        raise SystemExit("only 32-bit ELF images are supported")

    entry = struct.unpack_from("<I", blob, 0x18)[0]
    phoff = struct.unpack_from("<I", blob, 0x1C)[0]
    phentsize = struct.unpack_from("<H", blob, 0x2A)[0]
    phnum = struct.unpack_from("<H", blob, 0x2C)[0]

    program_headers = []
    for index in range(phnum):
        off = phoff + index * phentsize
        (p_type, p_offset, p_vaddr, p_paddr, p_filesz,
         p_memsz, p_flags, p_align) = struct.unpack_from("<8I", blob, off)
        program_headers.append(
            {
                "index": index,
                "type": p_type,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "paddr": p_paddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "flags": p_flags,
                "align": p_align,
                "data": blob[p_offset : p_offset + p_filesz],
            }
        )

    return entry, program_headers


def build_sony_elf(stock: bytes, firmware: bytes, uefi_base: int) -> tuple[bytes, str]:
    """Return the repacked stock image and a one-line description of it."""
    stock_entry, headers = parse_elf32(stock)

    segments_end = max((h["offset"] + h["filesz"] for h in headers), default=0)
    trailer = stock[segments_end:]  # Sony trailer: command line + signature

    loads = [h for h in headers if h["type"] == PT_LOAD and h["filesz"]]
    if not loads:
        raise SystemExit("the stock image has no loadable segments")

    # The stock kernel segment is the loadable segment with the lowest physical
    # address (0x00008000 on this device); that is the one the firmware
    # replaces. Its address becomes the firmware's link address.
    kernel = min(loads, key=lambda h: h["paddr"])
    description = (
        f"replacing the kernel segment 0x{kernel['paddr']:08x}"
        f" ({kernel['filesz']} bytes) with the {len(firmware)} byte firmware"
        f" at 0x{uefi_base:08x}"
    )
    kernel["paddr"] = uefi_base
    kernel["vaddr"] = uefi_base
    kernel["data"] = firmware
    kernel["filesz"] = len(firmware)
    kernel["memsz"] = len(firmware)

    # Lay the file out like the stock one: header, program headers, segment
    # data, then the trailer, then zero padding.
    offset = ELF32_EHDR_SIZE + ELF32_PHDR_SIZE * len(headers)
    offset = (offset + 0xFFF) & ~0xFFF
    for header in headers:
        if header["type"] == PT_LOAD and header["data"]:
            header["offset"] = offset
            header["filesz"] = len(header["data"])
            offset += (len(header["data"]) + 0xF) & ~0xF
    trailer_offset = offset

    size = trailer_offset + len(trailer)

    out = bytearray(size)
    out[:ELF32_EHDR_SIZE] = stock[:ELF32_EHDR_SIZE]
    struct.pack_into("<I", out, 0x18, uefi_base)      # e_entry
    struct.pack_into("<I", out, 0x20, 0)              # e_shoff (no section table)
    struct.pack_into("<H", out, 0x2A, ELF32_PHDR_SIZE)  # e_phentsize
    struct.pack_into("<H", out, 0x2C, len(headers))    # e_phnum
    struct.pack_into("<H", out, 0x2E, 0)               # e_shentsize
    struct.pack_into("<H", out, 0x30, 0)               # e_shnum
    struct.pack_into("<H", out, 0x32, 0)               # e_shstrndx

    for index, header in enumerate(headers):
        struct.pack_into(
            "<8I",
            out,
            ELF32_EHDR_SIZE + index * ELF32_PHDR_SIZE,
            header["type"],
            header["offset"],
            header["vaddr"],
            header["paddr"],
            header["filesz"],
            header["memsz"],
            header["flags"],
            header["align"],
        )
        if header["type"] == PT_LOAD and header["data"]:
            out[header["offset"] : header["offset"] + len(header["data"])] = header["data"]

    out[trailer_offset : trailer_offset + len(trailer)] = trailer

    return bytes(out), description


def describe_sony_elf(blob: bytes) -> str:
    entry, headers = parse_elf32(blob)
    lines = [f"  entry 0x{entry:08x}"]
    for h in headers:
        lines.append(
            f"  seg{h['index']} type={h['type']} paddr=0x{h['paddr']:08x} "
            f"filesz=0x{h['filesz']:x} memsz=0x{h['memsz']:x}"
        )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fd", required=True, help="MSM8974PKG_UEFI.fd from the EDK2 build")
    parser.add_argument(
        "--sony-elf",
        help="stock boot image (S1/ELF format) to repack; preferred for the D6503. "
        "The kernel segment is replaced by the firmware at --uefi-base, everything "
        "else (qcdt, ramdisk, Sony trailer with the command line) is kept.",
    )
    parser.add_argument(
        "--uefi-base",
        default="0x7CC00000",
        help="address the firmware is linked at; must match PcdFdBaseAddress in "
        "MSM8974Pkg.fdf and the memory map's UEFI FD window",
    )
    parser.add_argument("--bootshim", help="BootShim/BootShim.bin (Android boot image mode)")
    parser.add_argument("--output", required=True, help="boot image to write")
    parser.add_argument(
        "--qcdt",
        help="stock QCDT (device tree container) extracted from the stock boot image; "
        "LK uses it to select the board device tree",
    )
    parser.add_argument(
        "--ramdisk",
        help="optional ramdisk to keep the image structurally close to a stock one",
    )
    parser.add_argument(
        "--mkbootimg",
        default=str(pathlib.Path(__file__).with_name("mkbootimg")),
        help="path to the mkbootimg tool",
    )
    parser.add_argument(
        "--base",
        default="0x00000000",
        help="boot image base address; MSM8974 DRAM starts at 0x00000000",
    )
    parser.add_argument(
        "--kernel-offset",
        default="0x00008000",
        help="kernel load address = base + this (LK's kernel load address)",
    )
    parser.add_argument(
        "--ramdisk-offset",
        default="0x02000000",
        help="ramdisk load address = base + this (0x02000000 matches the stock"
        " D6503 image; the Android default would be 0x01000000)",
    )
    parser.add_argument(
        "--tags-offset",
        default="0x00000100",
        help="kernel tags load address = base + this",
    )
    parser.add_argument(
        "--cmdline",
        default="console=ttyHSL0,115200,n8 androidboot.hardware=qcom "
        "androidboot.console=ttyHSL0 earlyprintk",
        help="kernel command line stored in the Android boot image header",
    )
    parser.add_argument(
        "--pad",
        type=lambda value: int(value, 0),
        help="pad the output to this size (default: the stock image size, so the "
        "whole partition is replaced)",
    )
    parser.add_argument("--workdir", help="directory for the intermediate kernel blob")
    args = parser.parse_args()

    fd = pathlib.Path(args.fd).resolve()
    output = pathlib.Path(args.output).resolve()

    if not fd.exists():
        raise SystemExit(f"--fd {fd} does not exist (build first)")

    firmware = fd.read_bytes()

    #
    # Mode 1: repack a stock Sony S1/ELF image.
    #
    if args.sony_elf:
        stock_path = pathlib.Path(args.sony_elf).resolve()
        if not stock_path.exists():
            raise SystemExit(f"--sony-elf {stock_path} does not exist")
        stock = stock_path.read_bytes()

        image, description = build_sony_elf(stock, firmware, int(args.uefi_base, 0))
        print(f"stock image : {stock_path} ({len(stock)} bytes)")
        print(f"packing     : {description}")

        pad_to = args.pad if args.pad else len(stock)
        if len(image) > pad_to:
            raise SystemExit(
                f"repacked image is {len(image)} bytes but only {pad_to} bytes are "
                "available; the firmware does not fit this boot partition"
            )
        image = image + b"\x00" * (pad_to - len(image))

        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(image)
        print(f"boot image  : {output} ({len(image)} bytes)")
        print("result      :")
        print(describe_sony_elf(image))
        print(
            "flash with  : fastboot flash boot "
            + output.name
            + "   (needs an unlocked bootloader; the image is unsigned)"
        )
        return 0

    #
    # Mode 2: Android boot image with BootShim.
    #
    if not args.bootshim:
        raise SystemExit("--bootshim is required unless --sony-elf is used")
    bootshim = pathlib.Path(args.bootshim).resolve()
    if not bootshim.exists():
        raise SystemExit(f"--bootshim {bootshim} does not exist")

    if args.qcdt and not pathlib.Path(args.qcdt).exists():
        raise SystemExit(
            f"--qcdt {args.qcdt} does not exist; extract the stock QCDT with "
            "scripts/extract_stock_bootimg.py first"
        )

    kernel = build_kernel(bootshim, fd)

    workdir = pathlib.Path(args.workdir).resolve() if args.workdir else output.parent
    workdir.mkdir(parents=True, exist_ok=True)
    kernel_path = workdir / (output.stem + "-kernel")
    kernel_path.write_bytes(kernel)
    print(f"kernel blob : {kernel_path} ({len(kernel)} bytes)")

    cmd = [
        sys.executable,
        args.mkbootimg,
        f"--kernel={kernel_path}",
        f"--output={output}",
        "--pagesize=2048",
        f"--cmdline={args.cmdline}",
        f"--base={args.base}",
        f"--kernel_offset={args.kernel_offset}",
        f"--ramdisk_offset={args.ramdisk_offset}",
        "--second_offset=0x00F00000",
        f"--tags_offset={args.tags_offset}",
    ]
    if args.qcdt:
        cmd.append(f"--qcdt={pathlib.Path(args.qcdt).resolve()}")
    else:
        print(
            "warning: no --qcdt given; LK may refuse to boot without a device "
            "tree matching the board (see scripts/extract_stock_bootimg.py)",
            file=sys.stderr,
        )
    if args.ramdisk:
        cmd.append(f"--ramdisk={pathlib.Path(args.ramdisk).resolve()}")

    subprocess.run(cmd, check=True)
    print(f"boot image  : {output}")
    print(
        "flash with  : fastboot flash boot "
        + output.name
        + "   (or fastboot boot for a one-shot test where supported)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
