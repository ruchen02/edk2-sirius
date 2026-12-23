#
#  D6503 UART RX test variant: the console driver drains the debug UART and
#  echoes every byte it receives as "[rx] 0xNN 'c'" instead of feeding the
#  console input path, so a terminal on the PC can prove that RX (GPIO5) is
#  wired and working. Autoboot is disabled so the firmware stays at the Shell
#  where the detector is active.
#
#  Build:
#    DEVICE=MSM8974Pkg/Devices/d6503-rx-test.dsc ./scripts/d6503.sh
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
  gMSM8974PkgTokenSpaceGuid.PcdUartRxTest|TRUE
  gMSM8974PkgTokenSpaceGuid.PcdAutobootGrub|FALSE
  # Let the firmware mux GPIO4 (TX) and GPIO5 (RX) itself, so the test does
  # not depend on the bootloader having configured the RX pin.
  gMSM8974PkgTokenSpaceGuid.PcdSerialConfigureInFirmware|TRUE
