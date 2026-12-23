/** @file
  Secondary cores on MSM8974, described to the OS the way this SoC can: with the
  ACPI *parking protocol* rather than PSCI.

  Why not PSCI: MSM8974's secure world does not offer it, and a firmware running
  at EL1 cannot answer an SMC itself, so a PSCI client would have nobody to talk
  to. What this SoC does have is a "boot pen": cores 1..3 are left parked by the
  boot chain, and the address they start at when released is registered with the
  secure world (SCM_SVC_BOOT / SCM_BOOT_ADDR). The parking protocol is the
  ACPI-visible form of the same idea, and it is what Windows on ARM used on
  platforms without PSCI: the OS writes an entry point into a per-core mailbox
  that the parked core is already polling (MADT GICC "parked address", "parking
  protocol version").

  Releasing a Krait core, as msm-3.4/3.10 does it (arch/arm/mach-msm/platsmp.c):

    1. scm_set_boot_addr(entry, SCM_FLAG_COLDBOOT_CPUx)   - secure world, once
    2. APCS at 0xF9088000 + cpu * 0x10000, register +0x04:
         0x021, 0x020, 0x000, 0x080  (short delays)       - power the core up
    3. SGI 1 to that core through GICD_SGIR               - leaves the pen

  This driver does all three, then waits for the core to report itself in its
  mailbox, which is the trampoline's first act (see QcomCpuParkTrampoline.S).
  A core that does not report is logged and left alone: the firmware carries on
  on the core it already has.

  The MADT still advertises no parked addresses - that flips on when the OS is
  meant to drive these mailboxes, since an OS that sees a parked address waits
  for a handshake that never comes. See docs/PSCI-PARKING.md.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Configuration/CpuPark.h>

#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/QcomScmLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiDriverEntryPoint.h>

/* From QcomCpuParkTrampoline.S: the blob copied into the parking page. */
extern UINT8  QcomParkTrampoline[];
extern UINT8  QcomParkTrampolineEnd[];

/* What the trampoline writes into a mailbox's reserved word once it is parked. */
#define PARK_MAGIC                0x504B4D31

/* ARM "b ." - what the rest of the parking page is filled with. */
#define ARM_BRANCH_SELF           0xEAFFFFFEu

/* APCS block of core 1 and the GIC distributor (Include/Platform/iomap.h). */
#define APCS_BASE                 0xF9088000
#define APCS_CORE_STRIDE          0x10000
#define APCS_CPU_PWR_CTL          0x04
#define APC_PWR_GATE_CTL          0x14

/* APCS_CPU_PWR_CTL bits (mainline arch/arm/mach-qcom/platsmp.c). */
#define COREPOR_RST               0x20
#define CORE_PWRD_UP              0x80
#define CLAMP                     0x01

/* APC_PWR_GATE_CTL: the core's own head switches and LDO. */
#define BHS_EN                    0x01
#define BHS_SEG_SHIFT             1
#define LDO_BYP_SHIFT             8
#define LDO_PWR_DWN_SHIFT         16
#define BHS_CNT_SHIFT             24

#define L2_SAW_BASE               0xF9012000
#define APCS_SAW2_2_VCTL          0x1c

#define GICD_BASE                 0xF9000000
#define GICD_SGIR                 (GICD_BASE + 0xF00)

/* Longest we wait for a released core to show up in its mailbox. */
#define PARK_ARRIVAL_TIMEOUT_MS   1000

typedef struct {
  UINT32    CpuId;
  UINT32    Reserved;
  UINT64    EntryPoint;
} QCOM_PARK_MAILBOX;

STATIC CONST UINT32  mColdBootFlags[CPU_PARK_CORE_COUNT] = {
  0,                          /* CPU0: the core this firmware runs on */
  QCOM_SCM_FLAG_COLDBOOT_CPU1,
  QCOM_SCM_FLAG_COLDBOOT_CPU2,
  QCOM_SCM_FLAG_COLDBOOT_CPU3
};

STATIC CONST UINT32  mWarmBootFlags[CPU_PARK_CORE_COUNT] = {
  QCOM_SCM_FLAG_WARMBOOT_CPU0,
  QCOM_SCM_FLAG_WARMBOOT_CPU1,
  QCOM_SCM_FLAG_WARMBOOT_CPU2,
  QCOM_SCM_FLAG_WARMBOOT_CPU3
};

STATIC CONST UINT32  mGicTarget[CPU_PARK_CORE_COUNT] = { 0x1, 0x2, 0x4, 0x8 };

/**
  Power a core up through its APCS block.

  This is mainline's kpssv2_release_secondary sequence, which is self-contained:
  it turns on the core's own head switches (BHS) and LDO and gives the L2 power
  manager its phase count before the core is taken out of reset. The first
  attempt here used only the four APCS_CPU_PWR_CTL writes (the CAF variant) and
  the phone reset: CAF can rely on the Krait regulator driver having set the rail
  up first, and a firmware has no such driver.
**/
STATIC
VOID
QcomCpuParkReleaseCore (
  IN UINT32  Core
  )
{
  UINTN  Apcs = APCS_BASE + (Core * APCS_CORE_STRIDE);
  UINT32 Value;

  /* BHS on, LDO powered down and bypassed, then the BHS segments and bypass. */
  Value = (64u << BHS_CNT_SHIFT) | (0x3F << LDO_PWR_DWN_SHIFT) | BHS_EN;
  MmioWrite32 (Apcs + APC_PWR_GATE_CTL, Value);
  MicroSecondDelay (1);

  Value |= 0x3F << BHS_SEG_SHIFT;
  MmioWrite32 (Apcs + APC_PWR_GATE_CTL, Value);
  MicroSecondDelay (1);

  Value |= 0x3F << LDO_BYP_SHIFT;
  MmioWrite32 (Apcs + APC_PWR_GATE_CTL, Value);

  /* Let the L2 power manager run at full phase count while a core comes up. */
  MmioWrite32 (L2_SAW_BASE + APCS_SAW2_2_VCTL, 0x10003);
  MicroSecondDelay (50);

  /* Core power-on reset, then release: clamp off, reset off, power up. */
  Value = COREPOR_RST | CLAMP;
  MmioWrite32 (Apcs + APCS_CPU_PWR_CTL, Value);
  MicroSecondDelay (2);

  Value &= ~CLAMP;
  MmioWrite32 (Apcs + APCS_CPU_PWR_CTL, Value);
  MicroSecondDelay (2);

  Value &= ~COREPOR_RST;
  MmioWrite32 (Apcs + APCS_CPU_PWR_CTL, Value);

  Value |= CORE_PWRD_UP;
  MmioWrite32 (Apcs + APCS_CPU_PWR_CTL, Value);
}

/**
  Take a released core out of the pen: a software interrupt, which is what makes
  the boot monitor look at the boot address it was given.
**/
STATIC
VOID
QcomCpuParkWakeCore (
  IN UINT32  Core
  )
{
  /* GICD_SGIR: target list filter 0 (use the list below), SGI 1 to one core. */
  MmioWrite32 (GICD_SGIR, (mGicTarget[Core] << 8) | 1);
}

/**
  Wait for a core's trampoline to say it is parked.
**/
STATIC
BOOLEAN
QcomCpuParkWaitForCore (
  IN QCOM_PARK_MAILBOX  *Mailboxes,
  IN UINT32             Core
  )
{
  UINTN  Waited;

  for (Waited = 0; Waited < PARK_ARRIVAL_TIMEOUT_MS; Waited++) {
    InvalidateDataCacheRange (&Mailboxes[Core], sizeof (Mailboxes[Core]));
    if (Mailboxes[Core].Reserved == PARK_MAGIC) {
      return TRUE;
    }

    MicroSecondDelay (1000);
  }

  InvalidateDataCacheRange (&Mailboxes[Core], sizeof (Mailboxes[Core]));
  return Mailboxes[Core].Reserved == PARK_MAGIC;
}

EFI_STATUS
EFIAPI
QcomCpuParkEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  QCOM_PARK_MAILBOX  *Mailboxes;
  UINT8              *ParkPage;
  UINTN              TrampolineSize;
  UINTN              Offset;
  UINT32             Core;
  UINT32             ScmResult;
  EFI_STATUS         Status;
  BOOLEAN            Release;

  TrampolineSize = (UINTN)(QcomParkTrampolineEnd - QcomParkTrampoline);
  if (TrampolineSize > (CPU_PARK_PAGE_SIZE - CPU_PARK_TRAMPOLINE_OFFSET)) {
    DEBUG ((DEBUG_ERROR, "QcomCpuPark: trampoline is too big (%d bytes)\n", TrampolineSize));
    return EFI_OUT_OF_RESOURCES;
  }

  /*
   * The page is fixed and reserved (Configuration/CpuPark.h and
   * DeviceMemoryMap.h): the OS is told about it through the MADT, so it cannot
   * be memory the firmware allocated for itself and handed back afterwards.
   */
  ParkPage = (UINT8 *)(UINTN)CPU_PARK_PAGE_BASE;

  ZeroMem (ParkPage, CPU_PARK_PAGE_SIZE);
  Mailboxes = (QCOM_PARK_MAILBOX *)ParkPage;
  for (Core = 0; Core < CPU_PARK_CORE_COUNT; Core++) {
    Mailboxes[Core].CpuId = Core;
  }

  /*
   * Everything after the mailboxes becomes "branch to itself", so a core that
   * comes out of the pen somewhere other than the trampoline spins inside this
   * page rather than running on into whatever follows it - which is what reset
   * the phone the first time this was tried. The trampoline is copied over its
   * slot below.
   */
  for (Offset = CPU_PARK_CORE_COUNT * sizeof (QCOM_PARK_MAILBOX);
       Offset + sizeof (UINT32) <= CPU_PARK_PAGE_SIZE;
       Offset += sizeof (UINT32))
  {
    *(UINT32 *)(ParkPage + Offset) = ARM_BRANCH_SELF;
  }

  CopyMem (ParkPage + CPU_PARK_TRAMPOLINE_OFFSET, QcomParkTrampoline, TrampolineSize);
  WriteBackDataCacheRange (ParkPage, CPU_PARK_PAGE_SIZE);

  DEBUG ((
    DEBUG_ERROR,
    "QcomCpuPark: mailboxes at 0x%08x, trampoline at 0x%08x (%d bytes)\n",
    (UINT32)(UINTN)Mailboxes,
    (UINT32)(UINTN)(ParkPage + CPU_PARK_TRAMPOLINE_OFFSET),
    TrampolineSize
    ));

  Release = PcdGetBool (PcdReleaseSecondaryCores);

  for (Core = 1; Core < CPU_PARK_CORE_COUNT; Core++) {
    /*
     * Register both addresses. A core that is off when it is powered up comes
     * out of reset and takes the cold boot address; a core the boot chain left
     * parked in its pen is resumed through the warm boot one. The first attempt
     * registered only the cold address, and the phone reset as soon as core 1
     * was released - consistent with it resuming into a stale address.
     */
    ScmResult = 0;
    Status    = QcomScmSetBootAddr (
                  mColdBootFlags[Core],
                  (UINT32)(UINTN)(ParkPage + CPU_PARK_TRAMPOLINE_OFFSET)
                  );
    DEBUG ((
      DEBUG_ERROR,
      "QcomCpuPark: core %d cold boot address 0x%08x (flag 0x%02x): %r (scm 0x%x)\n",
      Core,
      (UINT32)(UINTN)(ParkPage + CPU_PARK_TRAMPOLINE_OFFSET),
      mColdBootFlags[Core],
      Status,
      ScmResult
      ));

    ScmResult = 0;
    Status    = QcomScmSetBootAddr (
                  mWarmBootFlags[Core],
                  (UINT32)(UINTN)(ParkPage + CPU_PARK_TRAMPOLINE_OFFSET)
                  );
    DEBUG ((
      DEBUG_ERROR,
      "QcomCpuPark: core %d warm boot address 0x%08x (flag 0x%02x): %r (scm 0x%x)\n",
      Core,
      (UINT32)(UINTN)(ParkPage + CPU_PARK_TRAMPOLINE_OFFSET),
      mWarmBootFlags[Core],
      Status,
      ScmResult
      ));

    if (!Release) {
      continue;
    }

    DEBUG ((DEBUG_ERROR, "QcomCpuPark: releasing core %d\n", Core));
    QcomCpuParkReleaseCore (Core);
    MicroSecondDelay (1000);
    QcomCpuParkWakeCore (Core);

    if (QcomCpuParkWaitForCore (Mailboxes, Core)) {
      DEBUG ((DEBUG_ERROR, "QcomCpuPark: core %d is parked and waiting\n", Core));
    } else {
      DEBUG ((DEBUG_ERROR, "QcomCpuPark: core %d never showed up\n", Core));
    }
  }

  if (!Release) {
    DEBUG ((DEBUG_ERROR, "QcomCpuPark: release disabled (PcdReleaseSecondaryCores)\n"));
  }

  return EFI_SUCCESS;
}
