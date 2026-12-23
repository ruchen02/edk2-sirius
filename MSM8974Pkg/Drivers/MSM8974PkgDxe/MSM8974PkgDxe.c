/** @file
*
*  Copyright (c) 2018, Linaro Ltd. All rights reserved.
*
*  This program and the accompanying materials
*  are licensed and made available under the terms and conditions of the BSD License
*  which accompanies this distribution.  The full text of the license may be found at
*  http://opensource.org/licenses/bsd-license.php
*
*  THE PROGRAM IS DISTRIBUTED UNDER THE BSD LICENSE ON AN "AS IS" BASIS,
*  WITHOUT WARRANTIES OR REPRESENTATIONS OF ANY KIND, EITHER EXPRESS OR IMPLIED.
*
**/

#include <Guid/EventGroup.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include <Protocol/Cpu.h>
#include <Protocol/DevicePathFromText.h>
#include <Protocol/EmbeddedGpio.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/PlatformBootManager.h>
#include <Library/LKEnvLib.h>
#include <Protocol/QcomPm8x41.h>

#include <Platform/iomap.h>

#include "MSM8974PkgDxe.h"
#include "RpmSmd.h"
#include "UsbInit.h"

EFI_CPU_ARCH_PROTOCOL     *gCpu;

/**
  Platform specific initialisation that has to happen before the OS is
  started.

  There is no PEP device in this ACPI namespace, so Windows will not turn on
  the USB PHY supplies or clocks itself.  Request the PMIC rails over SMD and
  leave the DWC3 controller, its clocks and PHY initialised before boot.
**/
VOID
InitPeripherals (
  IN VOID
  )
{
  EFI_STATUS  Status;

  Status = RpmSmdEnableUsbRails ();
  DEBUG ((DEBUG_ERROR, "MsmInit: RpmSmdEnableUsbRails -> %r\n", Status));

  {
    QCOM_PM8X41_PROTOCOL  *Pm;

    if (!EFI_ERROR (gBS->LocateProtocol (&gQcomPm8x41ProtocolGuid, NULL, (VOID **)&Pm))) {
      DEBUG ((DEBUG_ERROR, "MsmInit: LDO6 en=%x rng=%x set=%x LDO24 en=%x rng=%x set=%x\n",
        Pm->pm8x41_reg_read (0x14546), Pm->pm8x41_reg_read (0x14540), Pm->pm8x41_reg_read (0x14541),
        Pm->pm8x41_reg_read (0x15746), Pm->pm8x41_reg_read (0x15740), Pm->pm8x41_reg_read (0x15741)));
    } else {
      DEBUG ((DEBUG_ERROR, "MsmInit: no Pm8x41 protocol\n"));
    }
  }

  UsbInit ();
}

/**
  Notification function of the event defined as belonging to the
  EFI_END_OF_DXE_EVENT_GROUP_GUID event group that was created in
  the entry point of the driver.

  This function is called when an event belonging to the
  EFI_END_OF_DXE_EVENT_GROUP_GUID event group is signalled. Such an
  event is signalled once at the end of the dispatching of all
  drivers (end of the so called DXE phase).

  @param[in]  Event    Event declared in the entry point of the driver whose
                       notification function is being invoked.
  @param[in]  Context  NULL
**/
STATIC
VOID
OnEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
}

EFI_STATUS
EFIAPI
MSM8974PkgEntryPoint (
  IN EFI_HANDLE         ImageHandle,
  IN EFI_SYSTEM_TABLE   *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_EVENT             EndOfDxeEvent;

  Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&gCpu);
  ASSERT_EFI_ERROR(Status);

  InitPeripherals ();

  //
  // Create an event belonging to the "gEfiEndOfDxeEventGroupGuid" group.
  // The "OnEndOfDxe()" function is declared as the call back function.
  // It will be called at the end of the DXE phase when an event of the
  // same group is signalled to inform about the end of the DXE phase.
  // Install the INSTALL_FDT_PROTOCOL protocol.
  //
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  OnEndOfDxe,
                  NULL,
                  &gEfiEndOfDxeEventGroupGuid,
                  &EndOfDxeEvent
                  );
  return Status;
}
