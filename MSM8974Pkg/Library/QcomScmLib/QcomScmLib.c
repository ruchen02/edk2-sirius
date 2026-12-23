/** @file
  The SCM (secure channel manager) interface: SMC calls into MSM8974's secure
  world. See Include/Library/QcomScmLib.h for the layout of the command buffer
  and docs/PSCI-PARKING.md for what this port uses it for.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/QcomScmLib.h>

#include <Library/ArmSmcLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>

/* One page is far more than the calls here need, and keeps the buffer aligned. */
#define QCOM_SCM_BUFFER_SIZE  0x1000

/*
 * How long we spin waiting for the response to complete. The secure world
 * answers in microseconds, so this is only here so that a secure world that
 * never answers delays the boot instead of hanging it - and it is a plain spin
 * rather than a timer call so that this library has no timer dependency.
 */
#define QCOM_SCM_RESPONSE_SPINS  1000000

#pragma pack (1)
typedef struct {
  UINT32 Len;
  UINT32 BufOffset;
  UINT32 RespHdrOffset;
  UINT32 Id;
} QCOM_SCM_COMMAND_HEADER;

typedef struct {
  UINT32 Len;
  UINT32 BufOffset;
  UINT32 IsComplete;
} QCOM_SCM_RESPONSE_HEADER;

typedef struct {
  UINT32 Flags;
  UINT32 Address;
} QCOM_SCM_BOOT_ADDR_COMMAND;
#pragma pack ()

STATIC UINT8   *mScmBuffer;
STATIC UINT32  mContextId;

/**
  The SMC itself, as msm-3.4/3.10 issues it: r0 = 1 asks for the buffer
  interface, r1 points at the context word and r2 at the command buffer, both
  physically addressed because the secure world does not share our page tables.
  ArmSmcLib is what executes it, since this firmware is compiled for Thumb and
  the SMC instruction only exists in ARM mode.
**/
STATIC
UINT32
QcomScmSmc (
  IN UINT32  CommandAddress,
  IN UINT32  ContextAddress
  )
{
  UINTN   Arg1;
  UINTN   Arg2;
  UINT32  Result;

  do {
    Arg1 = ContextAddress;
    Arg2 = CommandAddress;

    Result = (UINT32)ArmCallSmc3 (1, &Arg1, &Arg2, NULL);
  } while (Result == QCOM_SCM_INTERRUPTED);

  return Result;
}

EFI_STATUS
EFIAPI
QcomScmCall (
  IN  UINT32       ServiceId,
  IN  UINT32       CommandId,
  IN  CONST VOID   *CommandBuffer,
  IN  UINTN        CommandLength,
  OUT VOID         *ResponseBuffer,
  IN  UINTN        ResponseLength,
  OUT UINT32       *ScmResult
  )
{
  QCOM_SCM_COMMAND_HEADER   *Command;
  QCOM_SCM_RESPONSE_HEADER  *Response;
  UINTN                     TotalLength;
  UINTN                     Waited;
  UINT32                    Result;

  TotalLength = sizeof (QCOM_SCM_COMMAND_HEADER) + CommandLength
              + sizeof (QCOM_SCM_RESPONSE_HEADER) + ResponseLength;

  if (mScmBuffer == NULL) {
    mScmBuffer = AllocatePages (EFI_SIZE_TO_PAGES (QCOM_SCM_BUFFER_SIZE));
    if (mScmBuffer == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
  }

  if (TotalLength > QCOM_SCM_BUFFER_SIZE) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (mScmBuffer, QCOM_SCM_BUFFER_SIZE);

  Command                = (QCOM_SCM_COMMAND_HEADER *)mScmBuffer;
  Command->Len           = (UINT32)TotalLength;
  Command->BufOffset     = sizeof (QCOM_SCM_COMMAND_HEADER);
  Command->RespHdrOffset = Command->BufOffset + (UINT32)CommandLength;
  Command->Id            = (ServiceId << 10) | CommandId;

  if ((CommandBuffer != NULL) && (CommandLength != 0)) {
    CopyMem (mScmBuffer + Command->BufOffset, CommandBuffer, CommandLength);
  }

  /*
   * The secure world reads this buffer with its own cache settings, so it has
   * to be clean in memory before the call and re-read afterwards.
   */
  WriteBackDataCacheRange (mScmBuffer, TotalLength);

  mContextId = QCOM_SCM_CONTEXT_INVALID;
  WriteBackDataCacheRange (&mContextId, sizeof (mContextId));

  Result = QcomScmSmc ((UINT32)(UINTN)mScmBuffer, (UINT32)(UINTN)&mContextId);

  /*
   * The command is complete when the secure world says so; until then the
   * response header may be stale, which is why the range is invalidated before
   * every look at it.
   */
  Response = (QCOM_SCM_RESPONSE_HEADER *)(mScmBuffer + Command->RespHdrOffset);
  for (Waited = 0; Waited < QCOM_SCM_RESPONSE_SPINS; Waited++) {
    InvalidateDataCacheRange (Response, sizeof (*Response));
    if (Response->IsComplete != 0) {
      break;
    }
  }

  if (Response->IsComplete == 0) {
    DEBUG ((DEBUG_ERROR, "QcomScm: response never completed\n"));
    return EFI_TIMEOUT;
  }

  InvalidateDataCacheRange (mScmBuffer, TotalLength);

  if ((ResponseBuffer != NULL) && (ResponseLength != 0)) {
    CopyMem (ResponseBuffer, mScmBuffer + Response->BufOffset, ResponseLength);
  }

  if (ScmResult != NULL) {
    *ScmResult = Result;
  }

  if (Result != 0) {
    DEBUG ((
      DEBUG_ERROR,
      "QcomScm: service 0x%x command 0x%x returned 0x%x (context 0x%x)\n",
      ServiceId,
      CommandId,
      Result,
      mContextId
      ));
    return EFI_DEVICE_ERROR;
  }

  /*
   * r0 = 0 and a completed response is what a handled command looks like. The
   * context word is *not* checked here: msm-3.4/3.10 never reads it back and
   * this secure world leaves it at 0xffffffff even for calls it performs, so
   * treating that as "unknown call" would misreport a working service.
   */
  if (mContextId == QCOM_SCM_CONTEXT_INVALID) {
    DEBUG ((
      DEBUG_WARN,
      "QcomScm: service 0x%x command 0x%x completed, but context is 0x%x\n",
      ServiceId,
      CommandId,
      mContextId
      ));
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
QcomScmSetBootAddr (
  IN UINT32  Flags,
  IN UINT32  Address
  )
{
  QCOM_SCM_BOOT_ADDR_COMMAND  Command;
  UINT32                      ScmResult;

  /* flags first, then the address: that is the order scm_set_boot_addr() uses. */
  Command.Flags   = Flags;
  Command.Address = Address;

  return QcomScmCall (
           QCOM_SCM_SVC_BOOT,
           QCOM_SCM_BOOT_ADDR,
           &Command,
           sizeof (Command),
           NULL,
           0,
           &ScmResult
           );
}
