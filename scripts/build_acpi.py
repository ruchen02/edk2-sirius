#!/usr/bin/env python3
"""Build the ACPI tables this firmware publishes, from the SoC data we measured.

Windows on ARM takes its hardware description from ACPI only (it ignores the
device tree), which is why this port ships ACPI tables at all. The tables are
generated here rather than hand-assembled so that the values stay in one place,
are visible in the diff, and can be validated (checksums, and a decompile pass
with iasl when it is installed).

Tables written into MSM8974Pkg/AcpiTables/:

  FACP  fixed ACPI description: an ARM platform has no ACPI PM registers, so
        this is mostly the header plus the ARM boot architecture flags. The
        DSDT/X_DSDT fields are left zero: AcpiTableDxe patches them when the
        DSDT is installed.
  FACS  firmware ACPI control structure (required by the spec, trivial content).
  MADT  CPUs and interrupt controller - 4 Krait cores, GIC distributor at
        0xF9000000 and CPU interface at 0xF9002000 (the values the firmware
        itself runs on).
  GTDT  the ARM generic timer: PPIs 18 (secure EL1), 19 (non-secure EL1, the one
        this firmware and the Lumia 930 port both use), 20 (virtual), 17 (EL2).
  DBG2  the debug UART, so a kernel debugger can find it: BLSP1 UART2 at
        0xF991E000, which the DSDT below declares as \\_SB.UAR2 (ACPI name segments\n        are four characters).
  DSDT  compiled from DSDT.asl with iasl - the platform namespace.

The device identifiers in the DSDT are placeholders: the drivers in a Windows
image bind to Qualcomm-specific HIDs, and the authoritative values for an
MSM8974 device are the ones in the Windows-on-ARM package for the Lumia 930
(same SoC). scripts/extract_acpi.py lifts tables out of such a package so they
can be compared field by field - see docs/PORTING-NOTES.md, "Windows".
"""

import argparse
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

OEM_ID = b"QCOM  "
OEM_TABLE_ID = b"QCOMEDK2"
OEM_REVISION = 0x00000001
CREATOR_ID = b"QCOM"
CREATOR_REVISION = 0x00000001

# Measured on the device / taken from its own register map.
GICC_BASE = 0xF9002000
GICD_BASE = 0xF9000000
SECURE_EL1_TIMER_GSIV = 18
NONSECURE_EL1_TIMER_GSIV = 19
VIRTUAL_EL1_TIMER_GSIV = 20
NONSECURE_EL2_TIMER_GSIV = 17
CONSOLE_UART_BASE = 0xF991E000
CONSOLE_UART_GSIV = 108
CPU_COUNT = 4

# DBG2 USB KDNET-EEM entry from the Lumia 930 (same MSM8974 SoC): a Qualcomm
# "Net" debug port (Port Type 0x8003, Subtype 0x5143) for \_SB.UFN0.  It points
# at the shared HS PHY (0xF9A55000), the TCSR PHY-select register (0xFD4AB000)
# and carries the FIX1 register-write script used to put the controller into the
# device-mode KDNET-EEM configuration.
LUMIA930_USB_EEM_ENTRY = bytes.fromhex(
    "01c200020a0036006c00560003804351000016002e00002000200050a5f9"
    "000000000020002000b04afd0000000000100000001000005c5f53422e55"
    "464e30000000000000000000000000000000000000000000000001000000"
    "315849460500000001000000000000000000000000004000000000004e45"
    "543100009000000000000000000000009800000000000800000000009c00"
    "00000000b00c000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000"
)


def header(signature: bytes, revision: int, length: int) -> bytearray:
    table = bytearray(36)
    table[0:4] = signature
    struct.pack_into("<I", table, 4, length)
    table[8] = revision
    table[9] = 0  # checksum, filled in at the end
    table[10:16] = OEM_ID
    table[16:24] = OEM_TABLE_ID
    struct.pack_into("<I", table, 24, OEM_REVISION)
    table[28:32] = CREATOR_ID
    struct.pack_into("<I", table, 32, CREATOR_REVISION)
    return table


def finish(table: bytearray) -> bytes:
    """Fill in the checksum: the bytes of the table must sum to zero."""
    table[9] = 0
    table[9] = (0x100 - (sum(table) & 0xFF)) & 0xFF
    return bytes(table)


def build_facp() -> bytes:
    # FADT revision 5 is what the ARM platforms in the tree use; 244 bytes.
    table = header(b"FACP", 5, 244)
    table += bytearray(244 - 36)
    # Offsets are from the start of the table; see ACPI 6.x, 5.2.9.
    struct.pack_into("<I", table, 40, 0)                # DSDT  (patched later)
    struct.pack_into("<Q", table, 140, 0)               # X_DSDT (patched later)
    struct.pack_into("<H", table, 109, 0)               # Boot architecture flags (x86)
    # HW_REDUCED_ACPI (bit 20): the platform has no ACPI PM registers, timers or
    # interrupt controller in the x86 sense - everything is described by the
    # MADT/GTDT/DSDT. Every ARM platform sets this, and Windows expects it.
    struct.pack_into("<I", table, 112, 0x00100000)     # Flags
    # ARM boot architecture: bit 0 = PSCI compliant, bit 1 = PSCI uses HVC.
    # Cleared, and deliberately so: this SoC has no PSCI to offer, and the
    # secondary cores are described with the ACPI parking protocol instead -
    # see docs/PSCI-PARKING.md (the MADT GICC parked addresses are only filled
    # in once the parked cores are actually running).
    struct.pack_into("<H", table, 129, 0)               # ARM boot architecture
    return finish(table)


def build_facs() -> bytes:
    # FACS is not a standard "table" (no header): signature, length, version,
    # then the fields. Hardware signature and wake vector are zero.
    table = bytearray(64)
    table[0:4] = b"FACS"
    struct.pack_into("<I", table, 4, len(table))
    struct.pack_into("<I", table, 8, 0)  # version
    return bytes(table)


def cpu_park_page_base() -> int:
    """The parking page address, read from the header the firmware uses.

    Both sides have to agree: the firmware builds the mailboxes there, and the
    MADT tells the OS to hand cores their entry points through them.
    """
    header = (
        pathlib.Path(__file__).resolve().parent.parent
        / "MSM8974Pkg"
        / "Include"
        / "Configuration"
        / "CpuPark.h"
    )
    match = re.search(
        r"^\s*#define\s+CPU_PARK_PAGE_BASE\s+(0x[0-9a-fA-F]+)\s*$",
        header.read_text(),
        re.MULTILINE,
    )
    if not match:
        raise SystemExit(f"CPU_PARK_PAGE_BASE not found in {header}")
    return int(match.group(1), 16)


def build_madt() -> bytes:
    # Revision 3, with full 76 byte GICC entries: the parking protocol fields
    # (version, parked address) live at their spec offsets, because an OS that
    # has no PSCI to call uses them to start the cores this firmware parked.
    # See docs/PSCI-PARKING.md.
    gicc_entry_size = 76
    gicd_entry_size = 24
    length = 36 + 8 + CPU_COUNT * gicc_entry_size + gicd_entry_size
    table = header(b"APIC", 3, length)
    table += bytearray(8)  # Local APIC address + flags, filled in below

    struct.pack_into("<I", table, 36, GICC_BASE)  # "Local APIC" = CPU interface
    struct.pack_into("<I", table, 40, 0)          # flags

    parking_base = cpu_park_page_base()

    for cpu in range(CPU_COUNT):
        entry = bytearray(gicc_entry_size)
        entry[0] = 0x0B  # GICC
        entry[1] = gicc_entry_size
        struct.pack_into("<I", entry, 4, cpu)   # CPU interface number
        struct.pack_into("<I", entry, 8, cpu)   # ACPI processor UID
        struct.pack_into("<I", entry, 12, 1)    # enabled
        # Parking protocol version 1, and the address of this core's mailbox:
        # the OS writes an entry point there, and the parked core (running the
        # trampoline QcomCpuParkDxe left in that page) takes it.
        struct.pack_into("<I", entry, 16, 1)    # parking protocol version
        struct.pack_into("<I", entry, 20, 0)    # performance interrupt GSIV
        struct.pack_into("<Q", entry, 24, parking_base + cpu * 0x10)  # parked address
        struct.pack_into("<Q", entry, 32, GICC_BASE)  # GIC CPU interface base
        struct.pack_into("<Q", entry, 40, 0)    # GICV (no virtualization here)
        struct.pack_into("<Q", entry, 48, 0)    # GICH
        struct.pack_into("<I", entry, 56, 0)    # VGIC maintenance interrupt
        struct.pack_into("<Q", entry, 60, 0)    # GICR base (GICv2 has none)
        struct.pack_into("<Q", entry, 68, 0)    # MPIDR (GICv2: unused)
        table += entry

    gicd = bytearray(gicd_entry_size)
    gicd[0] = 0x0C  # GICD
    gicd[1] = gicd_entry_size
    struct.pack_into("<I", gicd, 4, 0)             # GIC ID
    struct.pack_into("<Q", gicd, 8, GICD_BASE)     # physical base
    gicd[20] = 2                                   # GIC version: GICv2
    table += gicd

    return finish(table)


def build_gtdt() -> bytes:
    # No platform timer blocks: the SoC's APCS QTimer is not an ARMv8 GT block,
    # and only the architected timers are used (the firmware itself runs on the
    # non-secure EL1 timer, PPI 19).
    length = 36 + 60
    table = header(b"GTDT", 2, length)
    table += bytearray(60)

    struct.pack_into("<Q", table, 36, 0xFFFFFFFFFFFFFFFF)  # counter control: none
    struct.pack_into("<I", table, 44, 0)                    # reserved
    base = 48
    for gsiv in (
        SECURE_EL1_TIMER_GSIV,
        NONSECURE_EL1_TIMER_GSIV,
        VIRTUAL_EL1_TIMER_GSIV,
        NONSECURE_EL2_TIMER_GSIV,
    ):
        struct.pack_into("<I", table, base, gsiv)
        struct.pack_into("<I", table, base + 4, 0)  # level triggered, always on
        base += 8

    struct.pack_into("<Q", table, base, 0)           # counter read base: none
    struct.pack_into("<I", table, base + 8, 0)       # no platform timers
    struct.pack_into("<I", table, base + 12, 0)      # (their offset is unused)
    return finish(table)


def build_dbg2() -> bytes:
    """
    One debug device: the console UART, named as the DSDT declares it.

    Windows uses this table to find a debug port for its own debugger (bootmgr
    and winload with `bootdebug Yes`). The layout is Microsoft's, and it is easy
    to get subtly wrong - this table used to be: the debug device offset and
    count were swapped in the header, the entry's fields were shifted, and the
    port type was zeroed by a later field patch. That is why a `bootdebug` would
    have found no debug port at all. See "Debug Port Table 2 (DBG2)" in the
    Windows driver documentation:

      header (36) + OffsetDbgDeviceInfo (4) + NumberDbgDeviceInfo (4), so the
      first device entry is at offset 44;
      entry: Revision(0, 1) Length(1, 2) NumberofGenericAddressRegisters(3, 1)
             NamespaceStringLength(4, 2) NamespaceStringOffset(6, 2)
             OemDataLength(8, 2) OemDataOffset(10, 2)
             PortType(12, 2) PortSubtype(14, 2) Reserved(16, 2)
             BaseAddressRegisterOffset(18, 2) AddressSizeOffset(20, 2)
             then the GAS (12 bytes) and the address size (4), then the name.
    """
    name = b"\\_SB.UAR2\x00"

    # The UART's registers are 32 bits wide at 4-byte spacing (a 16550 clone
    # with a fourth register stride), hence port subtype 0x0012 "16550-compatible
    # with a Generic Address Structure" and a GAS saying so: system memory,
    # 32-bit registers, dword access. (The subtypes 0x0000/0x0001 assume a
    # byte-wide 16550.)
    #
    # Actually this is the Qualcomm UART_DM ("data mover") block, which is not a
    # 16550 register map at all, and Microsoft's table has a subtype for exactly
    # that SoC:
    #
    #     0x0009  MSM8974
    #
    # so that is what this declares: Windows' debugger then uses its own driver
    # for this UART rather than a generic 16550 one that would read the wrong
    # registers. The GAS still gives the base address and access width.
    gas = struct.pack("<BBBBQ", 0, 32, 0, 3, CONSOLE_UART_BASE)
    address_size = struct.pack("<I", 0x1000)

    entry = bytearray(22)
    struct.pack_into("<B", entry, 0, 1)                    # Revision (Qualcomm uses 1)
    struct.pack_into("<H", entry, 1, 0)                    # Length, patched below
    struct.pack_into("<B", entry, 3, 1)                    # NumberofGenericAddressRegisters
    struct.pack_into("<H", entry, 4, len(name))            # NamespaceStringLength
    struct.pack_into("<H", entry, 6, 22 + len(gas) + len(address_size))  # NamespaceStringOffset
    struct.pack_into("<H", entry, 8, 0)                    # OemDataLength
    struct.pack_into("<H", entry, 10, 0)                   # OemDataOffset
    struct.pack_into("<H", entry, 12, 0x8000)              # Port Type: serial
    struct.pack_into("<H", entry, 14, 0x0009)              # Port Subtype: MSM8974
    struct.pack_into("<H", entry, 16, 0)                   # Reserved
    struct.pack_into("<H", entry, 18, 22)                  # BaseAddressRegisterOffset
    struct.pack_into("<H", entry, 20, 22 + len(gas))       # AddressSizeOffset
    entry += gas
    entry += address_size
    entry += name
    struct.pack_into("<H", entry, 1, len(entry))           # Length

    payload = struct.pack("<II", 44, 2) + entry + LUMIA930_USB_EEM_ENTRY
    table = header(b"DBG2", 1, 36 + len(payload))
    table += payload
    return finish(table)


def compile_dsdt(asl_dir: pathlib.Path, output: pathlib.Path) -> bool:
    source = asl_dir / "DSDT.asl"
    if not source.exists():
        print(f"{source} is missing", file=sys.stderr)
        return False

    try:
        # iasl rejects underscores in _HID strings (error 6002) but Nokia's
        # Windows touch driver binds to the string "NOKIA_TOUCH", which the
        # real Lumia tables carry verbatim; let that one through.
        subprocess.run(
            ["iasl", "-ve", "-vw", "6002", "-p", str(output.with_suffix("")), str(source)],
            check=True,
            capture_output=True,
            text=True,
        )
    except FileNotFoundError:
        print("iasl not found: the DSDT cannot be compiled", file=sys.stderr)
        return False
    except subprocess.CalledProcessError as exc:
        print(exc.stdout or exc.stderr, file=sys.stderr)
        return False

    return True


def verify(path: pathlib.Path) -> bool:
    """Decompile with iasl when available: it catches structural mistakes.

    Runs in a scratch directory so the decompiled .dsl files do not end up in
    the repository.
    """
    try:
        with tempfile.TemporaryDirectory() as scratch:
            # Decompile a copy in the scratch directory: iasl writes the .dsl
            # next to its input, and that must not land in the repository.
            local = pathlib.Path(scratch) / path.name
            local.write_bytes(path.read_bytes())
            result = subprocess.run(
                ["iasl", "-d", str(local)],
                capture_output=True,
                text=True,
                cwd=scratch,
            )
    except FileNotFoundError:
        return True

    # iasl -d prints "Acpi Data Table [...] decoded" on success and nothing
    # resembling an error count.
    # iasl reports "decoded" on success. Its "Firmware Error" notes about
    # missing PM registers are expected on an ARM platform (they are what the
    # ARM FADTs in the tree look like too), so only a parse failure counts.
    output = ((result.stdout or "") + (result.stderr or "")).lower()
    ok = "decoded" in output and "syntax error" not in output and "could not" not in output
    if not ok:
        print(f"iasl could not parse {path.name}:\n{output}", file=sys.stderr)
    return ok


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--out",
        default="MSM8974Pkg/AcpiTables",
        help="where the .aml files are written",
    )
    args = parser.parse_args()

    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    tables = {
        "FACP.aml": build_facp(),
        "FACS.aml": build_facs(),
        "MADT.aml": build_madt(),
        "GTDT.aml": build_gtdt(),
        "DBG2.aml": build_dbg2(),
    }

    problems = 0
    for name, blob in tables.items():
        path = out / name
        path.write_bytes(blob)

        if name == "FACS.aml":
            # FACS is not a table with a header and a checksum: signature,
            # length and a version, and that is all.
            print(f"{name:10} {len(blob):5} bytes  (FACS: no checksum field)")
            continue

        size = struct.unpack_from("<I", blob, 4)[0]
        checksum = sum(blob) & 0xFF
        print(f"{name:10} {len(blob):5} bytes  length field {size:5}  checksum OK: {checksum == 0}")
        if size != len(blob) or checksum != 0:
            problems += 1
        if not verify(path):
            problems += 1

    if not compile_dsdt(out, out / "DSDT.aml"):
        problems += 1
    else:
        dsdt = (out / "DSDT.aml").read_bytes()
        print(f"DSDT.aml   {len(dsdt):5} bytes  checksum OK: {(sum(dsdt) & 0xFF) == 0}")

    return 1 if problems else 0


if __name__ == "__main__":
    raise SystemExit(main())
