# edk2-d6503 — EDK2 UEFI port for the Sony Xperia Z2 (D6503)

An EDK2 (UEFI) firmware port for the **Sony Xperia Z2, model D6503** (board
codename *sirius*, platform family *shinano*), SoC **Qualcomm MSM8974AB**
(Snapdragon 801, 4x Krait 400, 3 GiB LPDDR3, PM8941 + PM8841 PMICs).

The firmware is built as a normal EDK2 ARM firmware volume and chain-loaded by
the **stock, unmodified bootloader**: the firmware volume is packed into a
boot image together with a small `BootShim`, and the stock LK/aboot loads it
exactly like it would load a Linux kernel. Nothing on the device has to be
replaced except the `boot` partition.

```
boot.img kernel := [ zImage-like header ][ BootShim ][ EDK2 firmware volume ]
                                     |
        stock LK/aboot loads this at 0x00008000 and branches into it
                                     |
        BootShim copies the firmware volume to 0x7CC00000 and jumps there
                                     |
        EDK2 PrePi -> DXE -> BDS -> UEFI Shell over the debug UART
```

## Layout

```
MSM8974Pkg/            EDK2 platform package (drivers, libraries, device configs)
  Devices/d6503.dsc          D6503 device configuration (memory, console, panel)
  Devices/d6503-uart-init.dsc  A/B variant: firmware programs the UART itself
  Include/Platform/iomap.h   MSM8974 register map (UART, SDCC, TLMM, SPMI, GIC)
  Include/Configuration/     Device memory map (DDR, reservations, MMIO)
  Library/QcomPlatformClockInitLib/msm8974-clock.c
  Library/MsmUartDmSerialPortLib/   UARTDM console (TX/RX, optional full init)
  Drivers/                   Clock, GpioTlmm(+interrupts), Spmi, Pm8x41, SdhciMMCHS,
                             platform Dxe (RPM SMD, USB init), exception dumper, SMBIOS
BootShim/              position independent chain-loader (relocates the FV)
scripts/               build + packaging + backup + stock-image analysis tools
```

## Building

Tested with Ubuntu 24.04 on WSL2 and GCC 13 (`arm-linux-gnueabi-`).

Requirements (see the EDK2 Linux instructions for details):

```sh
sudo apt install build-essential uuid-dev iasl git nasm python3-distutils \
                 crossbuild-essential-armel
```

EDK2 sources (EDK2 **edk2-stable202405** is what this port was built against):

```sh
git clone https://github.com/tianocore/edk2.git -b edk2-stable202405 --recursive
git clone https://github.com/tianocore/edk2-platforms.git
```

The three trees do not have to sit next to each other; point the scripts at
them:

```sh
EDK2_DIR=~/edk2 \
EDK2_PLATFORMS_DIR=~/edk2-platforms \
WORKSPACE=~/edk2-d6503-build/workspace \
  ./scripts/d6503.sh
```

On the first run build BaseTools first: `./scripts/firstrun.sh`.

The build ends with a boot image:

```
Firmware    : <WORKSPACE>/d6503-uefi.img
Flash it    : fastboot flash boot <WORKSPACE>/d6503-uefi.img
```

## The image format this bootloader uses

The D6503's boot partition does **not** hold an Android boot image. It holds a
Sony "S1 boot" image: a 32-bit ARM ELF whose program headers say what LK loads
where, followed by a Sony trailer carrying the kernel command line and the image
signature (this unit is signed with Sony's test root key, `S1_Root_Test_b3160`):

```
+0x0000  ELF header (ET_EXEC, EM_ARM, entry 0x8000)
+0x0034  PT_LOAD  kernel   @ 0x00008000   (ARM zImage, entry point)
         PT_LOAD  qcdt     @ 0x01E00000   (16 device trees; LK's DTB source)
         PT_LOAD  ramdisk  @ 0x02000000
+0xb6c2a4 Sony trailer: qcdt address, kernel cmdline, S1 signature
         ...zero padding to the 20 MiB partition
```

`scripts/d6503.sh` repacks that image: the kernel segment becomes the EDK2
firmware linked at `0x7CC00000` with the ELF entry set to the same address, while
the qcdt, the ramdisk and the trailer are copied through byte-for-byte. LK then
loads the firmware exactly where it was linked, still finds the device tree at
`0x01E00000`, and jumps straight into UEFI — no BootShim, no zImage wrapper.
`scripts/package_bootimg.py --sony-elf` does the repacking and prints the
resulting segment table; the `BootShim` + `mkbootimg` path is kept as a fallback
for bootloaders that only accept Android boot images
(`set STOCK_BOOT=...` / unset it to force that mode).

This is also why the port needs a pristine copy of the stock boot image (the one
in `device-backup/full/boot.img`) rather than just a QCDT: the ramdisk, the 16
device trees and the trailer all come from it.

`scripts/extract_stock_bootimg.py` is still useful for looking inside a stock
image: it decodes every device tree in the QCDT (`/memory`,
`/reserved-memory`, `qcom,msm-id`, `qcom,board-id`) and dumps the kernel,
ramdisk and QCDT.

## Quieting the debug log

A `DEBUG` build prints this port's own `DEBUG()`/`BmPuts` messages with
`PcdDebugPrintErrorLevel = 0x80000047` (the device configuration's value). To
see *everything* EDK2 can say, including messages from EDK2's own libraries,
set it to `0x0FEF4DCF` in `MSM8974Pkg/Devices/d6503.dsc`:

```ini
gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x0FEF4DCF
```

Expect a lot of output on a 115200 line (it also slows boot noticeably and
buries the Shell prompt), so switch it back for normal use. That level is how
the TerminalDxe problem was found: the messages EDK2's `Terminal.c` produces
through `DEBUG()` only appear with it enabled.

## Flashing

```sh
fastboot flash boot d6503-uefi.img
```

The image is unsigned, so the bootloader has to be unlocked. After flashing, the
phone boots the firmware instead of Android — recovering means flashing the
backed-up `boot` image.

## Credits

This port stands on other people's work:

* [rickliu2000/Lumia930Pkg](https://github.com/rickliu2000/Lumia930Pkg) — the
  first EDK2 port for MSM8974 (Lumia 930); its memory map, MSM8974 clock
  definitions and driver set are the starting point for the platform data here.
* [imbushuo](https://github.com/imbushuo) — `boot-shim`, `SimpleFbDxe` lineage
  and the Lumia950XLPkg/PrimeG2Pkg work everything above is modelled on.
* [konradybcio/Lumia-EDK2-Guide](https://github.com/konradybcio/Lumia-EDK2-Guide)
  — the porting guide this port follows.
* Code Aurora / LK (`platform/msm8974`) and the mainline MSM8974 GCC/pinctrl
  drivers for the register level MSM8974 data.
* Sony's open source MSM8974 kernel (shinano/sirius device trees) for the board
  wiring (debug UART, panel, memory reservations).

## Licence

BSD-2-Clause-Patent for the port code, matching EDK2. Drivers and clock/register
definitions carry their original Qualcomm/CAF BSD or GPLv2 headers — check the
individual files before reusing them elsewhere.
