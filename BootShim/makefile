# BootShim for MSM8974 (Snapdragon 800/801).
#
# The shim is the first thing that runs after the (stock, unmodified) MSM8974
# bootloader hands over to the "kernel" of the flashed boot image. It copies
# the EDK2 firmware volume that follows it in memory to UEFI_BASE and jumps
# there. UEFI_BASE/UEFI_SIZE must match the FD base address in
# MSM8974Pkg/MSM8974Pkg.fdf (gArmTokenSpaceGuid.PcdFdBaseAddress) and the
# "UEFI FD" window described in Include/Configuration/DeviceMemoryMap.h.
#
# 0x7CC00000 is the DRAM window the MSM8974 Lumia 930 EDK2 port uses: just
# below the TrustZone carve-out at 0x7D000000 and well above the low DRAM the
# Qualcomm boot chain stages images in.
ARCH              = arm
TARGET            = arm-linux-gnueabi
CROSS_COMPILE     = $(TARGET)-
CC                = $(CROSS_COMPILE)gcc
OBJCOPY           = $(CROSS_COMPILE)objcopy

UEFI_BASE         ?= 0x7CC00000
UEFI_SIZE         ?= 0x00100000

all: BootShim.elf BootShim.bin

BootShim.bin: BootShim.elf
	$(OBJCOPY) -O binary $< $@

BootShim.elf: BootShim.S
	$(CC) -c $< -o $@ -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE)

clean:
	rm -f BootShim.elf BootShim.bin
