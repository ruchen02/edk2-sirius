/** @file
  Device tree handoff: publish an FDT as the UEFI configuration table.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MSM8974_FDT_H_
#define MSM8974_FDT_H_

/**
  Validate a device tree blob and publish a copy of it as the UEFI FDT
  configuration table (gFdtTableGuid). Installing the table again replaces any
  previous one.

  @param[in] Blob     Candidate device tree.
  @param[in] MaxSize  Bytes readable at Blob (used to validate its own size).

  @retval EFI_SUCCESS    The tree was valid and is now the FDT table.
  @retval EFI_NOT_FOUND  Blob does not hold a device tree.
**/
EFI_STATUS
FdtPublishFromMemory (
  IN VOID   *Blob,
  IN UINTN  MaxSize
  );

#endif
