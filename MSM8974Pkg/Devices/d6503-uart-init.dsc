#
#  A/B variant of Devices/d6503.dsc: the firmware - not the bootloader -
#  programs the debug UART (TLMM pins, BLSP1 UART2 application clock off
#  GPLL0, line control, channel reset).
#
#  Use it when nothing appears on the debug UART with the default build, or to
#  prove the firmware can bring the console up from scratch.
#
#  Copyright (c) 2026, the MSM8974 port contributors
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
[Defines]
  PLATFORM_NAME                  = MSM8974Pkg
  PLATFORM_GUID                  = 93ba952d-7a78-4017-9bd3-98898e93d0c4
  DSC_SPECIFICATION              = 0x00010019
  SUPPORTED_ARCHITECTURES        = ARM
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT

!include MSM8974Pkg/Devices/d6503.dsc

[PcdsFixedAtBuild.common]
  gMSM8974PkgTokenSpaceGuid.PcdSerialConfigureInFirmware|TRUE
