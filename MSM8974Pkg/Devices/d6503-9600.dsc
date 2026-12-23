#
#  D6503 variant with the debug UART at 9600 baud (instead of 115200), to make
#  serial WinDbg usable when the RX wiring is noisy. Pair with BCD
#  "bcdedit /dbgsettings serial debugport:1 baudrate:9600" and
#  "WinDbg -k com:port=COM3,baud=9600".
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
  gMSM8974PkgTokenSpaceGuid.PcdSerialBaudRate|9600
