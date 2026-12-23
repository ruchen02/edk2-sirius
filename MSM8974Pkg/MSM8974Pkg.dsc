#
#  EDK2 platform description for MSM8974 (Snapdragon 800/801).
#
#  Device specific configuration (memory, console, panel) lives in
#  MSM8974Pkg/Devices/<device>.dsc, which includes this file.
#
#  Copyright (c) 2018, Linaro Limited. All rights reserved.
#  Copyright (c) 2026, the MSM8974 port contributors
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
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

!include MSM8974Pkg/CommonDsc.dsc.inc


[LibraryClasses]
  ArmGicLib|ArmPkg/Drivers/ArmGic/ArmGicLib.inf
  ArmGicArchLib|ArmPkg/Library/ArmGicArchLib/ArmGicArchLib.inf
  RegisterFilterLib|MdePkg/Library/RegisterFilterLibNull/RegisterFilterLibNull.inf
  VariablePolicyHelperLib|MdeModulePkg/Library/VariablePolicyHelperLib/VariablePolicyHelperLib.inf
  VariableFlashInfoLib|MdeModulePkg/Library/BaseVariableFlashInfoLib/BaseVariableFlashInfoLib.inf

[LibraryClasses.common.DXE_RUNTIME_DRIVER]
  VariablePolicyLib|MdeModulePkg/Library/VariablePolicyLib/VariablePolicyLibRuntimeDxe.inf
  Pm8x41Lib|MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41Lib.inf

[LibraryClasses.common]
  OrderedCollectionLib|MdePkg/Library/BaseOrderedCollectionRedBlackTreeLib/BaseOrderedCollectionRedBlackTreeLib.inf
  ArmLib|ArmPkg/Library/ArmLib/ArmBaseLib.inf
  ArmPlatformLib|MSM8974Pkg/Library/MSM8974PkgLib/MSM8974PkgLib.inf
  CompilerIntrinsicsLib|ArmPkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf

  CapsuleLib|MdeModulePkg/Library/DxeCapsuleLibNull/DxeCapsuleLibNull.inf
  UefiBootManagerLib|MdeModulePkg/Library/UefiBootManagerLib/UefiBootManagerLib.inf
  CustomizedDisplayLib|MdeModulePkg/Library/CustomizedDisplayLib/CustomizedDisplayLib.inf

  # SoC Drivers
  QTimerLib|MSM8974Pkg/Library/QTimerLib/QTimerLib.inf
  InterruptsLib|MSM8974Pkg/Library/InterruptsLib/InterruptsLib.inf
  MallocLib|MSM8974Pkg/Library/MallocLib/MallocLib.inf
  DloadUtilLib|MSM8974Pkg/Library/DloadUtilLib/DloadUtilLib.inf
  QcomPlatformClockInitLib|MSM8974Pkg/Library/QcomPlatformClockInitLib/QcomPlatformClockInitLib.inf
  QcomPlatformMmcLib|MSM8974Pkg/Library/PlatformMmcLib/QcomPlatformMmcLib.inf
  QcomPlatformMmcClockOverrideLib|MSM8974Pkg/Library/QcomPlatformMmcClockOverrideLib/QcomPlatformMmcClockOverrideLib.inf
  QcomTargetMmcSdhciLib|MSM8974Pkg/Library/TargetMmcSdhciLib/QcomTargetMmcSdhciLib.inf
  ArmSmcLib|ArmPkg/Library/ArmSmcLib/ArmSmcLib.inf
  LcmLib|MSM8974Pkg/Library/LcmLib/LcmLib.inf
  # Secure world calls (SCM): the secondary core entry point lives behind them.
  QcomScmLib|MSM8974Pkg/Library/QcomScmLib/QcomScmLib.inf
  MicroLibC|MSM8974Pkg/Library/MicroLibC/MicroLibC.inf
  StrLib|MSM8974Pkg/Library/StrLib/StrLib.inf

  # UiApp dependencies
  ReportStatusCodeLib|MdeModulePkg/Library/DxeReportStatusCodeLib/DxeReportStatusCodeLib.inf
  FileExplorerLib|MdeModulePkg/Library/FileExplorerLib/FileExplorerLib.inf
  DxeServicesLib|MdePkg/Library/DxeServicesLib/DxeServicesLib.inf
  BootLogoLib|MdeModulePkg/Library/BootLogoLib/BootLogoLib.inf

  # Console: the whole firmware talks to the debug UART.
  SerialPortLib|MSM8974Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf
  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf
  TimeBaseLib|EmbeddedPkg/Library/TimeBaseLib/TimeBaseLib.inf

  # USB Requirements
  UefiUsbLib|MdePkg/Library/UefiUsbLib/UefiUsbLib.inf

  # Network Libraries
  UefiScsiLib|MdePkg/Library/UefiScsiLib/UefiScsiLib.inf
  NetLib|NetworkPkg/Library/DxeNetLib/DxeNetLib.inf
  DpcLib|NetworkPkg/Library/DxeDpcLib/DxeDpcLib.inf
  IpIoLib|NetworkPkg/Library/DxeIpIoLib/DxeIpIoLib.inf
  UdpIoLib|NetworkPkg/Library/DxeUdpIoLib/DxeUdpIoLib.inf

  # VariableRuntimeDxe Requirements
  SynchronizationLib|MdePkg/Library/BaseSynchronizationLib/BaseSynchronizationLib.inf
  AuthVariableLib|MdeModulePkg/Library/AuthVariableLibNull/AuthVariableLibNull.inf
  TpmMeasurementLib|MdeModulePkg/Library/TpmMeasurementLibNull/TpmMeasurementLibNull.inf
  VarCheckLib|MdeModulePkg/Library/VarCheckLib/VarCheckLib.inf

  PlatformBootManagerLib|MSM8974Pkg/Library/PlatformBootManagerLibMinimal/PlatformBootManagerLibMinimal.inf
  MemoryInitPeiLib|MSM8974Pkg/Library/MemoryInitPeiLib/PeiMemoryAllocationLib.inf
  PlatformPeiLib|MSM8974Pkg/Library/PlatformPeiLib/PlatformPeiLib.inf

[LibraryClasses.common.SEC]
  PrePiLib|EmbeddedPkg/Library/PrePiLib/PrePiLib.inf
  ExtractGuidedSectionLib|EmbeddedPkg/Library/PrePiExtractGuidedSectionLib/PrePiExtractGuidedSectionLib.inf
  HobLib|EmbeddedPkg/Library/PrePiHobLib/PrePiHobLib.inf
  MemoryAllocationLib|EmbeddedPkg/Library/PrePiMemoryAllocationLib/PrePiMemoryAllocationLib.inf
  PrePiHobListPointerLib|ArmPlatformPkg/Library/PrePiHobListPointerLib/PrePiHobListPointerLib.inf

  # SoC Drivers
  GpioTlmmLib|MSM8974Pkg/Drivers/GpioTlmmDxe/GpioTlmmImplLib.inf
  SpmiLib|MSM8974Pkg/Drivers/SpmiDxe/SpmiImplLib.inf
  Pm8x41Lib|MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41ImplLib.inf
  ClockLib|MSM8974Pkg/Drivers/ClockDxe/ClockImplLib.inf


[LibraryClasses.common.DXE_DRIVER]
  # SoC Drivers
  QcomDxeTimerLib|MSM8974Pkg/Library/QTimerLib/QcomQTimerDxeTimerLib.inf
  GpioTlmmLib|MSM8974Pkg/Drivers/GpioTlmmDxe/GpioTlmmLib.inf
  SpmiLib|MSM8974Pkg/Drivers/SpmiDxe/SpmiLib.inf
  Pm8x41Lib|MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41Lib.inf
  ClockLib|MSM8974Pkg/Drivers/ClockDxe/ClockImplLib.inf

[LibraryClasses.common.UEFI_APPLICATION]
  # SoC Drivers
  GpioTlmmLib|MSM8974Pkg/Drivers/GpioTlmmDxe/GpioTlmmLib.inf
  SpmiLib|MSM8974Pkg/Drivers/SpmiDxe/SpmiLib.inf
  Pm8x41Lib|MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41Lib.inf
  ClockLib|MSM8974Pkg/Drivers/ClockDxe/ClockImplLib.inf

[LibraryClasses.common.UEFI_DRIVER]
  # SoC Drivers
  GpioTlmmLib|MSM8974Pkg/Drivers/GpioTlmmDxe/GpioTlmmLib.inf
  SpmiLib|MSM8974Pkg/Drivers/SpmiDxe/SpmiLib.inf
  Pm8x41Lib|MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41Lib.inf
  ClockLib|MSM8974Pkg/Drivers/ClockDxe/ClockImplLib.inf


################################################################################
#
# Pcd Section - list of all EDK II PCD Entries defined by this Platform
#
################################################################################

[PcdsFeatureFlag.common]
  ## If TRUE, Graphics Output Protocol will be installed on virtual handle created by ConsplitterDxe.
  #  It could be set FALSE to save size.
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutGopSupport|TRUE

[PcdsFixedAtBuild.common]
  gEfiMdePkgTokenSpaceGuid.PcdDefaultTerminalType|4

  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"MSM8974 UEFI"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L"0.1"

  # MSM8974 is a quad-core Krait 400 (Cortex-A15 class) SoC, one cluster.
  gArmPlatformTokenSpaceGuid.PcdCoreCount|4
  gArmPlatformTokenSpaceGuid.PcdClusterCount|1

  #
  # ARM General Interrupt Controller (GICv2 @ KPSS)
  #
  gArmTokenSpaceGuid.PcdGicDistributorBase|0xF9000000
  gArmTokenSpaceGuid.PcdGicInterruptInterfaceBase|0xF9002000
  gEmbeddedTokenSpaceGuid.PcdInterruptBaseAddress|0xF9000000

  #
  # Architected timer: the MSM8974 APCS timer is wired to PPI 19.
  # Registering the virtual/secure timer PPIs as well makes TimerDxe take
  # interrupts whose condition is never cleared (its handler only clears
  # CNTP), which produced a multi-kHz interrupt storm on the closely related
  # MSM8905 - and freezes the platform. Leave them at 0.
  #
  gArmTokenSpaceGuid.PcdArmArchTimerFreqInHz|19200000
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|0x13
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|0x00
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|0x00
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|0x00

  # SoC Drivers GPIO TLMM (MSM8974: 146 pins at 0xFD510000, 0x10 byte stride)
  gQcomTokenSpaceGuid.PcdGpioTlmmBaseAddress|0xFD510000
  gQcomTokenSpaceGuid.PcdGpioTlmmSummaryIrq|240
  gQcomTokenSpaceGuid.PcdGpioTlmmIoOffset|0x1004
  gQcomTokenSpaceGuid.PcdGpioTlmmIoElementSize|0x10
  gQcomTokenSpaceGuid.PcdGpioTlmmCtlOffset|0x1000
  gQcomTokenSpaceGuid.PcdGpioTlmmCtlElementSize|0x10
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrCfgOffset|0x1008
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrCfgElementSize|0x10
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrStatusOffset|0x100c
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrStatusElementSize|0x10
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrTargetOffset|0x1008
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrTargetElementSize|0x10
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrEnableBit|0
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrStatusBit|0
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrAckHigh|FALSE
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrTargetBit|5
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrTargetKpssValue|4
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrRawStatusBit|4
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrPolarityBit|1
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrDetectionBit|2
  gQcomTokenSpaceGuid.PcdGpioTlmmIntrDetectionWidth|2
  gQcomTokenSpaceGuid.PcdGpioTlmmInBit|0
  gQcomTokenSpaceGuid.PcdGpioTlmmOutBit|1
  gQcomTokenSpaceGuid.PcdGpioTlmmOeBit|9
  gQcomTokenSpaceGuid.PcdGpioTlmmMuxBit|2
  gQcomTokenSpaceGuid.PcdGpioTlmmDrvBit|6
  gQcomTokenSpaceGuid.PcdGpioTlmmPullBit|0
  gQcomTokenSpaceGuid.PcdGpioTlmmNumFunctions|12

  # SoC Drivers SPMI (PMIC arbiter v1, PM8941 + PM8841)
  gQcomTokenSpaceGuid.PcdSpmiBaseAddress|0xFC4C0000
  gQcomTokenSpaceGuid.PcdPmicArbCoreAddress|0xFC4C0000
  gQcomTokenSpaceGuid.PcdPmicArbChannelNum|0
  gQcomTokenSpaceGuid.PcdPmicArbOwnerId|0

  # SoC Drivers MMC (SDCC1 = eMMC, SDCC2 = microSD)
  gQcomTokenSpaceGuid.PcdSdccMciHcMode|0x00000078
  gQcomTokenSpaceGuid.PcdSdccHcPwrctlStatusReg|0x000000DC
  gQcomTokenSpaceGuid.PcdSdccHcPwrctlMaskReg|0x000000E0
  gQcomTokenSpaceGuid.PcdSdccHcPwrctlClearReg|0x000000E4
  gQcomTokenSpaceGuid.PcdSdccHcPwrctlCtlReg|0x000000E8
  gQcomTokenSpaceGuid.PcdMmcSdhciDdrCfgVal|0x80040870
  gQcomTokenSpaceGuid.PcdMmcSdc1HdrvPullCtlOffset|0x00002044
  gQcomTokenSpaceGuid.PcdMmcSdc2HdrvPullCtlOffset|0x00002048
  gQcomTokenSpaceGuid.PcdMmcSdc1BamBase|0xF9804000
  gQcomTokenSpaceGuid.PcdMmcSdc1DmlBase|0xF9824800
  gQcomTokenSpaceGuid.PcdMmcSdc2BamBase|0xF9884000
  gQcomTokenSpaceGuid.PcdMmcSdc2DmlBase|0xF98A4800

  # SoC Drivers Misc
  gQcomTokenSpaceGuid.PcdGicSpiStart|32

  # GUID of the UI app
  gEfiMdeModulePkgTokenSpaceGuid.PcdBootManagerMenuFile|{ 0x21, 0xaa, 0x2c, 0x46, 0x14, 0x76, 0x03, 0x45, 0x83, 0x6e, 0x8a, 0xb6, 0xf4, 0x66, 0x23, 0x31 }

  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0

  gEfiMdeModulePkgTokenSpaceGuid.PcdResetOnMemoryTypeInformationChange|FALSE

  gEmbeddedTokenSpaceGuid.PcdMetronomeTickPeriod|1000

  #
  # Make VariableRuntimeDxe work at emulated non-volatile variable mode.
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|TRUE

  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiExposedTableVersions|0x20

# Make it so ConOut will choose what's best at startup
[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|0

################################################################################
#
# Components Section - list of all EDK II Modules needed by this Platform
#
################################################################################
[Components.common]
  #
  # PEI Phase modules
  #
  MSM8974Pkg/PrePi/PrePi.inf

  #
  # DXE
  #
  MdeModulePkg/Core/Dxe/DxeMain.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
      NULL|MdeModulePkg/Library/DxeCrc32GuidedSectionExtractLib/DxeCrc32GuidedSectionExtractLib.inf
  }

  #
  # Architectural Protocols
  #
  ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
  MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
  EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf

  MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  MdeModulePkg/Universal/Console/TerminalDxe/TerminalDxe.inf
  MdeModulePkg/Universal/SerialDxe/SerialDxe.inf

  MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf

  ArmPkg/Drivers/ArmGic/ArmGicDxe.inf
  ArmPkg/Drivers/TimerDxe/TimerDxe.inf

  MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf

  MdeModulePkg/Universal/PCD/Dxe/Pcd.inf

  #
  # SoC Drivers
  #
  MSM8974Pkg/Drivers/GpioTlmmDxe/GpioTlmmDxe.inf
  MSM8974Pkg/Drivers/GpioTlmmInterruptDxe/GpioTlmmInterruptDxe.inf
  MSM8974Pkg/Drivers/SpmiDxe/SpmiDxe.inf
  MSM8974Pkg/Drivers/Pm8x41Dxe/Pm8x41Dxe.inf
  MSM8974Pkg/Drivers/ClockDxe/ClockDxe.inf
  MSM8974Pkg/Drivers/SdhciMMCHSDxe/SdhciMMCHS.inf

  #
  # Platform Dxes
  #
  MSM8974Pkg/Drivers/MSM8974PkgDxe/MSM8974PkgDxe.inf
  # Graphics Output Protocol over the pipeline the bootloader left running: an
  # OS boot loader needs it (Windows' bootmgfw stalls without one).
  MSM8974Pkg/Drivers/MsmGopDxe/MsmGopDxe.inf
  # Secondary cores: registers their entry point with the secure world and
  # publishes the parking page the OS will hand them through.
  MSM8974Pkg/Drivers/QcomCpuParkDxe/QcomCpuParkDxe.inf
  MSM8974Pkg/Drivers/MsmExceptionDumpDxe/MsmExceptionDumpDxe.inf
  MSM8974Pkg/Drivers/MsmPanelTextOutDxe/MsmPanelTextOutDxe.inf
  MSM8974Pkg/Drivers/MsmUartConsoleDxe/MsmUartConsoleDxe.inf
  MSM8974Pkg/Drivers/FdtDxe/FdtDxe.inf

  #
  # FAT filesystem + GPT/MBR partitioning
  #
  MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
  MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
  FatPkg/EnhancedFatDxe/Fat.inf

  #
  # ACPI Support (tables are added by MSM8974Pkg/AcpiTables once available)
  #
  MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf
  MdeModulePkg/Universal/Acpi/AcpiPlatformDxe/AcpiPlatformDxe.inf
  MdeModulePkg/Universal/Acpi/BootGraphicsResourceTableDxe/BootGraphicsResourceTableDxe.inf

  #
  # SMBIOS Support
  #
  MSM8974Pkg/Drivers/SmbiosPlatformDxe/SmbiosPlatformDxe.inf
  MdeModulePkg/Universal/SmbiosDxe/SmbiosDxe.inf

  #
  # Bds
  #
  MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  MdeModulePkg/Universal/DriverHealthManagerDxe/DriverHealthManagerDxe.inf
  MdeModulePkg/Universal/BdsDxe/BdsDxe.inf
  ShellPkg/Application/Shell/Shell.inf {
    <LibraryClasses>
      ShellCommandLib|ShellPkg/Library/UefiShellCommandLib/UefiShellCommandLib.inf
      NULL|ShellPkg/Library/UefiShellLevel2CommandsLib/UefiShellLevel2CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel1CommandsLib/UefiShellLevel1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel3CommandsLib/UefiShellLevel3CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDriver1CommandsLib/UefiShellDriver1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDebug1CommandsLib/UefiShellDebug1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellInstall1CommandsLib/UefiShellInstall1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellNetwork1CommandsLib/UefiShellNetwork1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellAcpiViewCommandLib/UefiShellAcpiViewCommandLib.inf
      HandleParsingLib|ShellPkg/Library/UefiHandleParsingLib/UefiHandleParsingLib.inf
      PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
      BcfgCommandLib|ShellPkg/Library/UefiShellBcfgCommandLib/UefiShellBcfgCommandLib.inf
    <PcdsFixedAtBuild>
      gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0xFF
      gEfiShellPkgTokenSpaceGuid.PcdShellLibAutoInitialize|FALSE
      gEfiMdePkgTokenSpaceGuid.PcdUefiLibMaxPrintBufferSize|8000
  }
