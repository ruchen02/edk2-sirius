/** @file
  Calls into the MSM8974's secure world: Qualcomm's "SCM" (secure channel
  manager) over the SMC instruction.

  This port needs it for exactly one thing so far - telling the secure world
  where a secondary Krait core should start - because on this SoC that address
  is *not* a register a non-secure firmware can write:

    * the Kernel brings the other cores up by calling scm_set_boot_addr()
      (SCM_SVC_BOOT / SCM_BOOT_ADDR) and then releasing each core through its
      APCS block;
    * LK/SBL leave cores 1..3 parked in the boot pen, and the "boot monitor"
      jumps to whatever address the secure world registered for them.

  The interface implemented here is the one msm-3.4/3.10 uses
  (arch/arm/mach-msm/scm.c): an SMC with r0 = 1, r1 = the physical address of a
  4 byte context word the secure world fills in, and r2 = the physical address
  of an SCM command buffer. The command buffer is

    struct scm_command {  u32 len; u32 buf_offset; u32 resp_hdr_offset; u32 id; }
    u32 id = (service << 10) | command;
    <command payload>                    at buf_offset
    struct scm_response { u32 len; u32 buf_offset; u32 is_complete; }
    <response payload>

  See docs/PSCI-PARKING.md for why this is the route to secondary cores here.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef QCOM_SCM_LIB_H_
#define QCOM_SCM_LIB_H_

#include <Uefi.h>

/* Services and commands (arch/arm/mach-msm/include/mach/scm.h). */
#define QCOM_SCM_SVC_BOOT  0x1
#define QCOM_SCM_BOOT_ADDR 0x1

/* Which cores a boot address applies to (arch/arm/mach-msm/scm-boot.h). */
#define QCOM_SCM_FLAG_COLDBOOT_CPU1  0x01
#define QCOM_SCM_FLAG_COLDBOOT_CPU2  0x08
#define QCOM_SCM_FLAG_COLDBOOT_CPU3  0x20
#define QCOM_SCM_FLAG_WARMBOOT_CPU0  0x04
#define QCOM_SCM_FLAG_WARMBOOT_CPU1  0x02
#define QCOM_SCM_FLAG_WARMBOOT_CPU2  0x10
#define QCOM_SCM_FLAG_WARMBOOT_CPU3  0x40

/* The secure world's "call me again" and "I do not know this call" answers. */
#define QCOM_SCM_INTERRUPTED      0xFFFFFFFDu
#define QCOM_SCM_CONTEXT_INVALID  0xFFFFFFFFu

/**
  Send one SCM command.

  @param[in]  ServiceId       SCM service, e.g. QCOM_SCM_SVC_BOOT.
  @param[in]  CommandId       Command within that service.
  @param[in]  CommandBuffer   Command payload, or NULL.
  @param[in]  CommandLength   Length of the payload in bytes, 0 if none.
  @param[out] ResponseBuffer  Where the response payload is copied, or NULL.
  @param[in]  ResponseLength  Length of the response payload, 0 if none.
  @param[out] ScmResult       The value the secure world returned in r0, which
                              is 0 on success and a negative error otherwise.
                              Reported even when the call fails, since it is the
                              only thing that says *why*.

  @retval EFI_SUCCESS           The secure world completed the command.
  @retval EFI_UNSUPPORTED       The context word came back invalid, which is how
                                a secure world that does not know the call answers.
  @retval EFI_DEVICE_ERROR      The secure world returned an error.
  @retval EFI_TIMEOUT           The response never became complete.
**/
EFI_STATUS
EFIAPI
QcomScmCall (
  IN  UINT32  ServiceId,
  IN  UINT32  CommandId,
  IN  CONST VOID  *CommandBuffer,
  IN  UINTN   CommandLength,
  OUT VOID    *ResponseBuffer,
  IN  UINTN   ResponseLength,
  OUT UINT32  *ScmResult
  );

/**
  Point one (or more) cores at an entry point for their next cold boot.

  This is what a non-secure caller cannot do itself on MSM8974: the address
  lives behind the secure world.

  @param[in] Flags    QCOM_SCM_FLAG_COLDBOOT_CPUx / _WARMBOOT_CPUx, or-ed.
  @param[in] Address  Physical address the core should start executing at.

  @retval EFI_SUCCESS  The secure world accepted the address.
**/
EFI_STATUS
EFIAPI
QcomScmSetBootAddr (
  IN UINT32  Flags,
  IN UINT32  Address
  );

#endif /* QCOM_SCM_LIB_H_ */
