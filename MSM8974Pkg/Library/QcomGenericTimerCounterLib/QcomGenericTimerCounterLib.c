/** @file
  ArmGenericTimerCounterLib for MSM8974 (Snapdragon 800/801).

  Differences from ArmPkg's ArmGenericTimerPhyCounterLib, both forced by this
  platform running in the non-secure world:

   * ArmGenericTimerSetTimerFreq() must not touch CNTFRQ. The ARM architecture
     only allows the secure world (or firmware at the highest implemented EL) to
     write CNTFRQ; a non-secure write is UNDEFINED and on this SoC the CPU takes
     an undefined-instruction abort on it. EDK2's ArmArchTimerLib constructor
     does exactly that write whenever the CPU reports security extensions -
     which Krait does - and the firmware died at that instruction
     (pc 0x7cc063f0, `mcr p15, 0, r0, c14, c0, 0`) on the first flash attempt.

   * ArmGenericTimerGetTimerFreq() falls back to PcdArmArchTimerFreqInHz when
     CNTFRQ reads back as zero (the secure world owns it on this SoC, and the
     downstream device trees carry `clock-frequency = <19200000>` for the
     architected timer for the same reason). TimerDxe computes its period from
     this value, so returning 0 there would break the timer tick.

  Reading the counter (CNTPCT), the compare value and the timer control
  register works from non-secure and is left as upstream.

  Copyright (c) 2011 - 2014, ARM Ltd. All rights reserved.<BR>
  Copyright (c) 2014, Linaro Ltd. All rights reserved.<BR>
  Copyright (c) 2026, the MSM8974 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/ArmGenericTimerCounterLib.h>
#include <Library/ArmLib.h>
#include <Library/PcdLib.h>

VOID
EFIAPI
ArmGenericTimerEnableTimer (
  VOID
  )
{
  UINTN  TimerCtrlReg;

  TimerCtrlReg  = ArmReadCntpCtl ();
  TimerCtrlReg |= ARM_ARCH_TIMER_ENABLE;
  ArmWriteCntpCtl (TimerCtrlReg);
}

VOID
EFIAPI
ArmGenericTimerReenableTimer (
  VOID
  )
{
}

VOID
EFIAPI
ArmGenericTimerDisableTimer (
  VOID
  )
{
  UINTN  TimerCtrlReg;

  TimerCtrlReg  = ArmReadCntpCtl ();
  TimerCtrlReg &= ~ARM_ARCH_TIMER_ENABLE;
  ArmWriteCntpCtl (TimerCtrlReg);
}

/**
  Deliberately does nothing: CNTFRQ is writable from the secure world only and
  writing it from here raises an undefined-instruction abort.
**/
VOID
EFIAPI
ArmGenericTimerSetTimerFreq (
  IN   UINTN  FreqInHz
  )
{
  (VOID)FreqInHz;
}

UINTN
EFIAPI
ArmGenericTimerGetTimerFreq (
  VOID
  )
{
  UINTN  Freq;

  Freq = ArmReadCntFrq ();
  if (Freq == 0) {
    /* The secure world did not report a frequency; use the platform value. */
    Freq = PcdGet32 (PcdArmArchTimerFreqInHz);
  }

  return Freq;
}

UINTN
EFIAPI
ArmGenericTimerGetTimerVal (
  VOID
  )
{
  return ArmReadCntpTval ();
}

VOID
EFIAPI
ArmGenericTimerSetTimerVal (
  IN   UINTN  Value
  )
{
  ArmWriteCntpTval (Value);
}

UINT64
EFIAPI
ArmGenericTimerGetSystemCount (
  VOID
  )
{
  return ArmReadCntPct ();
}

UINTN
EFIAPI
ArmGenericTimerGetTimerCtrlReg (
  VOID
  )
{
  return ArmReadCntpCtl ();
}

VOID
EFIAPI
ArmGenericTimerSetTimerCtrlReg (
  UINTN  Value
  )
{
  ArmWriteCntpCtl (Value);
}

UINT64
EFIAPI
ArmGenericTimerGetCompareVal (
  VOID
  )
{
  return ArmReadCntpCval ();
}

VOID
EFIAPI
ArmGenericTimerSetCompareVal (
  IN   UINT64  Value
  )
{
  ArmWriteCntpCval (Value);
}
