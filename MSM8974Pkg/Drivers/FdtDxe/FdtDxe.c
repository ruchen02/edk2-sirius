/** @file
  Publish the device tree the bootloader staged as the UEFI FDT configuration
  table.

  LK extracts the device tree container from the boot image and keeps the
  matching board DTB in DRAM; its own log says where:

      [640] Using DTB entry 218/00010000/8/0 for device 218/00010000/8/0
      [1310] booting linux @ 0x8000, ramdisk @ 0x2000000 (3612366),
             tags/device tree @ 0x1e00000

  That DTB is the vendor (Sony) description of *this* phone, and the memory map
  in Include/Configuration/DeviceMemoryMap.h reserves it so nothing else can
  reuse those pages. This driver copies it into the UEFI pool and publishes the
  copy through gFdtTableGuid, so an OS started through UEFI (e.g. a Linux EFI
  stub) gets a device tree that stays valid after ExitBootServices, when LK's
  staging area has been handed over.

  A device tree dropped on the boot medium takes precedence: the platform boot
  manager calls FdtPublishFromMemory() for "\dtb" or "\EFI\BOOT\dtb" before
  starting anything. That is the no-reflash way to pair a mainline kernel with
  the mainline DTB it needs, since the vendor DTB describes vendor bindings.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Guid/Fdt.h>

#include "Fdt.h"

#define FDT_MAGIC      0xD00DFEEDU
#define FDT_TOTAL_SIZE 4   /* offsetof (fdt_header, totalsize) */

/**
  Validate an FDT blob and return the size it declares.

  Every FDT header field is big-endian, which matters on this little-endian SoC.

  @param[in]  Blob       Candidate device tree.
  @param[in]  MaxSize    Bytes readable at Blob.
  @param[out] TotalSize  Size the blob itself declares.

  @retval TRUE   Blob is a device tree that fits in MaxSize.
  @retval FALSE  It is not.
**/
STATIC
BOOLEAN
FdtValidate (
  IN  VOID   *Blob,
  IN  UINTN  MaxSize,
  OUT UINTN  *TotalSize
  )
{
  UINT32  Magic;
  UINT32  Size;

  if ((Blob == NULL) || (MaxSize < 8)) {
    return FALSE;
  }

  Magic = SwapBytes32 (*(UINT32 *)Blob);
  if (Magic != FDT_MAGIC) {
    return FALSE;
  }

  Size = SwapBytes32 (*(UINT32 *)((UINT8 *)Blob + FDT_TOTAL_SIZE));
  if ((Size < 0x100) || ((UINTN)Size > MaxSize)) {
    return FALSE;
  }

  *TotalSize = (UINTN)Size;
  return TRUE;
}

/**
  Validate a device tree in memory and publish a copy of it as the UEFI FDT
  configuration table (gFdtTableGuid). Installing the table again replaces any
  previous one, which is how the boot medium's DTB overrides this one.

  @param[in] Blob     Candidate device tree.
  @param[in] MaxSize  Bytes readable at Blob.

  @retval EFI_SUCCESS    The tree is now the FDT table.
  @retval EFI_NOT_FOUND  Blob does not hold a device tree.
**/
EFI_STATUS
FdtPublishFromMemory (
  IN VOID   *Blob,
  IN UINTN  MaxSize
  )
{
  UINTN       TotalSize;
  VOID        *Copy;
  EFI_STATUS  Status;

  if (!FdtValidate (Blob, MaxSize, &TotalSize)) {
    return EFI_NOT_FOUND;
  }

  /* The copy has to outlive the source: an OS reads it after handover. */
  Copy = AllocateCopyPool (TotalSize, Blob);
  if (Copy == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->InstallConfigurationTable (&gFdtTableGuid, Copy);
  if (EFI_ERROR (Status)) {
    FreePool (Copy);
    return Status;
  }

  DEBUG ((
    EFI_D_INFO | EFI_D_LOAD,
    "[fdt] published %u bytes from 0x%08x as the FDT table\n",
    (UINT32)TotalSize,
    (UINT32)(UINTN)Blob
    ));

  return EFI_SUCCESS;
}

/**
  Entry point: publish the device tree the bootloader left in DRAM.

  @param  ImageHandle  Image handle of this driver.
  @param  SystemTable  Pointer to the EFI System Table.

  @retval EFI_SUCCESS  A device tree was published.
  @retval Others       There was nothing valid to publish.
**/
EFI_STATUS
EFIAPI
FdtDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINTN       Address;

  Address = (UINTN)PcdGet32 (PcdFdtAddress);
  if (Address == 0) {
    DEBUG ((EFI_D_WARN, "[fdt] no PcdFdtAddress configured\n"));
    return EFI_NOT_FOUND;
  }

  /*
   * The DTB is a little over 500 KB and the memory map reserves 512 KB at that
   * address, so that is the bound validation uses.
   */
  Status = FdtPublishFromMemory ((VOID *)Address, 0x00080000);
  if (EFI_ERROR (Status)) {
    DEBUG ((
      EFI_D_ERROR,
      "[fdt] no device tree at 0x%08x (first word 0x%08x) - an OS will not get one\n",
      (UINT32)Address,
      (UINT32)MmioRead32 (Address)
      ));
    return Status;
  }

  return EFI_SUCCESS;
}
