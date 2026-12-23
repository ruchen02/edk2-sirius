#!/bin/bash
#
# Build the MSM8974 UEFI firmware for the Sony Xperia Z2 (D6503) and package it
# as an image the stock bootloader (LK/aboot) will chain-load.
#
#   ./scripts/d6503.sh                       # DEBUG build, default device file
#   DEVICE=MSM8974Pkg/Devices/d6503-uart-init.dsc ./scripts/d6503.sh
#   STOCK_BOOT=stock/boot.img ./scripts/d6503.sh
#   FORMAT=sony-elf ./scripts/d6503.sh        # S1/ELF repack instead
#
# Two output formats, because this bootloader is fussy about both:
#
#  * FORMAT=android (default): an Android boot image (ANDROID! magic) whose
#    kernel is [zImage-like header][BootShim][firmware]. This is what
#    `fastboot flash boot` accepts - LK's flash path checks the magic and
#    otherwise answers "image is not a boot image", which is exactly what an
#    S1/ELF image gets. The qcdt, the ramdisk and the command line are taken
#    from the stock image so LK finds its device tree where it expects it
#    (0x01E00000).
#  * FORMAT=sony-elf: the stock partition image repacked as S1/ELF (kernel
#    segment replaced by the firmware, everything else byte-identical). Only
#    useful with Sony's S1 flashing service; fastboot refuses it.
#
# STOCK_BOOT points at a pristine copy of the stock boot partition; the default
# is the one taken by scripts/backup-d6503.* before anything was flashed.
#
# EDK2_DIR / EDK2_PLATFORMS_DIR / WORKSPACE can be overridden exactly as in
# scripts/build_common.sh.
#
set -e

cd "$(dirname "$0")/.."
. ./scripts/build_common.sh

#
# The memory map drives the MMU and the HOBs handed to DXE, and overlapping
# entries there corrupt DxeCore's bookkeeping in ways that only surface much
# later (a corrupted pool header, a wild allocation). Validate it on every
# build - see scripts/check_memory_map.py.
#
python3 scripts/check_memory_map.py

#
# (Re)generate the ACPI tables from their values and validate them: Windows on
# ARM takes its hardware description from these, so they are as much part of the
# build as the code. See scripts/build_acpi.py.
#
python3 scripts/build_acpi.py

DEVICE="${DEVICE:-MSM8974Pkg/Devices/d6503.dsc}"
BUILD_TARGET="${BUILD_TARGET:-DEBUG}"
STOCK_BOOT="${STOCK_BOOT:-device-backup/full/boot.img}"
# android (default): an Android boot image, which is the only thing LK's
#   *flash* path accepts - it checks for the "ANDROID!" magic ("image is not a
#   boot image" otherwise). LK's *boot* path then falls back from ELF to
#   "vendor form", i.e. it boots this.
# sony-elf: repack the stock S1/ELF image (kernel segment -> firmware). Not
#   accepted by fastboot; use it with Sony's S1 flashing service/Emma.
FORMAT="${FORMAT:-android}"
QCDT="${QCDT:-device-originals/d6503-qcdt.bin}"

# Must match the FD base address in MSM8974Pkg/MSM8974Pkg.fdf and the
# "UEFI FD" window in Include/Configuration/DeviceMemoryMap.h.
UEFI_BASE="${UEFI_BASE:-0x7CC00000}"
UEFI_SIZE="${UEFI_SIZE:-0x00100000}"

GCC5_ARM_PREFIX="${GCC5_ARM_PREFIX:-arm-linux-gnueabi-}" \
  build -j"$(nproc)" -s -n 0 -a ARM -b "$BUILD_TARGET" -t GCC5 -p "$DEVICE"

FD="$WORKSPACE/Build/MSM8974Pkg/${BUILD_TARGET}_GCC5/FV/MSM8974PKG_UEFI.fd"
[ -f "$FD" ] || { echo "build did not produce $FD" >&2; exit 1; }

echo "firmware    : $FD ($(stat -c%s "$FD") bytes)"
if [ "$(stat -c%s "$FD")" -gt "$((UEFI_SIZE))" ]; then
  echo "firmware does not fit the $UEFI_SIZE byte UEFI window" >&2
  exit 1
fi

if [ "$FORMAT" = "sony-elf" ]; then
  [ -f "$STOCK_BOOT" ] || { echo "FORMAT=sony-elf needs STOCK_BOOT (the stock boot partition image)" >&2; exit 1; }
  python3 scripts/package_bootimg.py \
    --fd "$FD" \
    --sony-elf "$STOCK_BOOT" \
    --uefi-base "$UEFI_BASE" \
    --output "$WORKSPACE/d6503-uefi.img"
else
  #
  # Android boot image. Take the qcdt, the ramdisk and the kernel command line
  # from the stock image so the result looks like something this device's
  # bootloader already knows how to load.
  #
  if [ -f "$STOCK_BOOT" ]; then
    STOCK_DIR="$WORKSPACE/d6503-stock"
    python3 scripts/extract_stock_bootimg.py "$STOCK_BOOT" \
      --output-dir "$STOCK_DIR" --prefix d6503 >/dev/null
    [ -f "$STOCK_DIR/d6503-qcdt.bin" ] && QCDT="$STOCK_DIR/d6503-qcdt.bin"
    RAMDISK=""
    [ -f "$STOCK_DIR/d6503-ramdisk" ] && RAMDISK="$STOCK_DIR/d6503-ramdisk"
    [ -f "$STOCK_DIR/d6503-cmdline" ] && CMDLINE="$(cat "$STOCK_DIR/d6503-cmdline")"
    echo "stock pieces: qcdt=$QCDT ramdisk=${RAMDISK:-none}"
  fi

  make -C BootShim UEFI_BASE="$UEFI_BASE" UEFI_SIZE="$UEFI_SIZE"

  set -- \
    --fd "$FD" \
    --bootshim BootShim/BootShim.bin \
    --output "$WORKSPACE/d6503-uefi.img" \
    --workdir "$WORKSPACE"
  if [ -n "$QCDT" ]; then set -- "$@" --qcdt "$QCDT"; fi
  if [ -n "${RAMDISK:-}" ]; then set -- "$@" --ramdisk "$RAMDISK"; fi
  if [ -n "${CMDLINE:-}" ]; then set -- "$@" --cmdline "$CMDLINE"; fi
  python3 scripts/package_bootimg.py "$@"
fi

echo
echo "Firmware    : $WORKSPACE/d6503-uefi.img"
echo "Flash it    : fastboot flash boot $WORKSPACE/d6503-uefi.img"
