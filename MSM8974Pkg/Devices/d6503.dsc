#
#  Sony Xperia Z2 (D6503, "sirius") - MSM8974AB, 3 GiB, 1080x1920 panel.
#
#  This is the device configuration used by scripts/d6503.sh. The values behind
#  each PCD are justified in docs/PORTING-NOTES.md; the ones that still need
#  hardware confirmation are marked "VERIFY".
#
#  Copyright (c) 2026, the MSM8974 port contributors
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
[Defines]
  PLATFORM_NAME                  = MSM8974Pkg
  PLATFORM_GUID                  = 93ba952d-7a78-4017-9bd3-98898e93d0c4
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = ARM
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = MSM8974Pkg/MSM8974Pkg.fdf

!include MSM8974Pkg/MSM8974Pkg.dsc

[PcdsFixedAtBuild.common]
  #
  # DDR: 3 GiB total. The regions the boot chain keeps for itself (secure
  # world, DSPs, SMEM, rdtags) are reserved in
  # Include/Configuration/DeviceMemoryMap.h, which was written from this
  # device's own memblock/iomem output - read back with
  # scripts/backup-d6503.ps1 (or .sh) into info/memblock-memory.
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x00000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0xC0000000

  # UefiMemoryBase = PcdSystemMemoryBase + PcdPreAllocatedMemorySize, and the
  # pool has to match the "UEFI pool" entry of the memory map.
  gMSM8974PkgTokenSpaceGuid.PcdPreAllocatedMemorySize|0x78000000
  gMSM8974PkgTokenSpaceGuid.PcdUefiMemPoolSize|0x04000000

  # Early stack used by PrePi's assembly entry point before PrePi relocates it
  # to the top of the UEFI pool. Both live inside the pool window.
  gEmbeddedTokenSpaceGuid.PcdPrePiStackBase|0x7B000000
  gEmbeddedTokenSpaceGuid.PcdPrePiStackSize|0x00040000

  #
  # Debug console: BLSP1 UART2 at 0xF991E000, GPIO4 (TX) / GPIO5 (RX), mux 2.
  # This is the UART the stock LK logs to and the one mainline keeps enabled
  # for shinano. See Library/MsmUartDmSerialPortLib for the details.
  #
  gMSM8974PkgTokenSpaceGuid.PcdSerialUartBase|0xF991E000
  gMSM8974PkgTokenSpaceGuid.PcdSerialBaudRate|115200
  # The firmware owns the UART clock: it sets the BLSP1 UART2 apps clock to
  # 1.8432 MHz with divisor code 0xFF, the combination Windows' MSM8974 debug
  # transport assumes for 115200 baud. With LK's 7.3728 MHz / 0xCC setup the
  # firmware runs at 115200 too, but Windows KD would run at 460800 baud.
  gMSM8974PkgTokenSpaceGuid.PcdSerialConfigureInFirmware|TRUE
  gMSM8974PkgTokenSpaceGuid.PcdSerialTxGpio|4
  gMSM8974PkgTokenSpaceGuid.PcdSerialRxGpio|5
  gMSM8974PkgTokenSpaceGuid.PcdSerialGpioFunc|2

  #
  # Panel. The D6503 has a 1080x1920 DSI panel behind MDSS/MDP5. MDSS is NOT
  # initialised by this port yet, so these values only describe the panel and
  # reserve a framebuffer window that stays clear of the UEFI FD at 0x7CC00000.
  #
  # 0x03200000 is where the bootloader's still-running MDP5 splash pipeline
  # scans out from (found by the panel console driver, which draws into it).
  # Devices/d6503.dsc and Include/Configuration/DeviceMemoryMap.h must agree:
  # the region is reserved there so DxeCore cannot hand it to anybody.
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferAddress|0x03200000
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferWidth|1080
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferHeight|1920
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferPixelBpp|24
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferVisibleWidth|1080
  gMSM8974PkgTokenSpaceGuid.PcdMipiFrameBufferVisibleHeight|1920

  #
  # Image protection is not usable yet: GCC links the modules with 0x20 section
  # alignment while the memory-protection code wants 0x1000, so it fails to
  # build an image properties record for every module ("Image Section
  # Alignment(0x20) does not match Required Alignment (0x1000)") - and on the
  # MSM8905 port the same path made runtime drivers abort while loading.
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdImageProtectionPolicy|0x0
  gEfiMdeModulePkgTokenSpaceGuid.PcdDxeNxMemoryProtectionPolicy|0x0

  # TRUE: MsmPanelTextOutDxe draws console text into the bootloader's MDP5
  # framebuffer.
  gMSM8974PkgTokenSpaceGuid.PcdSpiPanelTextOut|TRUE
  # Panel firmware text size: the 5x12 font in 8x16 cells is 135x120 tiny
  # cells on 1080x1920 at scale 1. Scale 2 -> 67x60 cells, 3 -> 45x40.
  gMSM8974PkgTokenSpaceGuid.PcdPanelTextScale|3
  # The device tree the bootloader left in DRAM (its log: 'tags/device tree @
  # 0x1e00000'). FdtDxe publishes it; a '\dtb' file on the boot volume overrides.
  gMSM8974PkgTokenSpaceGuid.PcdFdtAddress|0x01E00000

  #
  # Autoboot. The debug UART is wired for output only (no RX), so nothing can be
  # typed at the Shell prompt: the boot medium is tried first and the Shell is
  # only the fallback.
  #
  gMSM8974PkgTokenSpaceGuid.PcdAutobootGrub|TRUE
  gEfiMdePkgTokenSpaceGuid.PcdDefaultTerminalType|4

  #
  # Heap guard stays OFF. It was enabled to hunt the pool corruption, and the
  # corruption is fixed - but the guard itself cannot work here: it needs the
  # CPU arch protocol to read-protect the guard pages, and ArmPkg's ArmMmuLib
  # on this platform answers Unsupported. DxeCore's HeapGuard code ASSERTS on
  # that answer (HeapGuard.c(524) and (571), 214 and 870 times in one boot) and
  # its bookkeeping then hands misaligned ranges to the page allocator
  # (Page.c(854)), which stops the boot before the Shell starts.
  #
  # (For the record: PcdHeapGuardPoolType/PageType are bitmasks of memory types
  # - 0x7E = LoaderCode|LoaderData|BootServicesCode|BootServicesData|
  #        RuntimeServicesCode|RuntimeServicesData -
  # so the property mask alone guards nothing if no type is selected.)
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdHeapGuardPropertyMask|0x00
  gEfiMdeModulePkgTokenSpaceGuid.PcdHeapGuardPoolType|0x00
  gEfiMdeModulePkgTokenSpaceGuid.PcdHeapGuardPageType|0x00

  #
  # Verbose UEFI debug output. 0x0FEF4DCF turns on everything, which is what
  # the source-level DEBUG() calls in this port (and EDK2's own message
  # plumbing, which is compiled into a DEBUG build) print through - handy while
  # bringing a subsystem up, but it floods the 115200 UART and would bury the
  # Shell prompt. See README.md, "Quieting the debug log", for the two values.
  #
  # ERROR|INFO|LOAD|WARN|INIT: the port's own progress plus EDK2's errors and
  # warnings. 0x0FEF4DCF (everything) is for deep dives; it buries the prompt.
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000047
  # gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x0FEF4DCF
  # gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000047

  #
  # Bring-up visibility. EDK2 defaults to DEBUG_ERROR only, which keeps the
  # firmware's own progress (the PrePi banner, MMU/GIC messages) off the UART -
  # that is why the first flash attempt looked completely silent even though
  # the firmware ran as far as the timer library constructor.
  #
  # 0x80000047 = ERROR | INFO | LOAD | WARN | INIT
  #
  # Verbose while the Shell startup is being diagnosed (see the block above).
  #
  # gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000047
  # 0x0F = DEBUG_ASSERT + DEBUG_PRINT + DEBUG_CODE + CLEAR_MEMORY, i.e. keep
  # asserts printing but do NOT let them dead-loop (a dead-loop on a device with
  # no display is indistinguishable from a hang).
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x0F
