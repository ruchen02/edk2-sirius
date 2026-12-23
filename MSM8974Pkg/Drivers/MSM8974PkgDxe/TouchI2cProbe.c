/** @file
  Bring-up probe for the touch I2C bus: BLSP2 QUP2 in I2C mode (0xF9964000).

  Sends a one-byte write with the QUP v2 tagged FIFO protocol and reports the
  QUP status/error registers, so the serial log shows whether the bus is
  clocking and which 7-bit address ACKs (D6503 MAX1187x is normally 0x48).
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "TouchI2cProbe.h"

#define QUP_BASE              0xF9964000
#define QUP_CONFIG            0x000
#define QUP_STATE             0x004
#define QUP_IO_MODE           0x008
#define QUP_SW_RESET          0x00C
#define QUP_OUT_FIFO_BASE     0x110
#define QUP_OPERATIONAL       0x018
#define QUP_ERROR_FLAGS       0x01C
#define QUP_HW_VERSION        0x030
#define QUP_MX_OUTPUT_CNT     0x100
#define QUP_MX_WRITE_CNT      0x150
#define QUP_MX_INPUT_CNT      0x200
#define QUP_I2C_CLK_CTL       0x400
#define QUP_I2C_STATUS        0x404
#define QUP_I2C_MASTER_GEN    0x408

#define QUP_STATE_VALID       0x4
#define QUP_I2C_MAST_GEN      0x10

#define QUP_CONFIG_I2C_V2     0x207  /* I2C_MINI_CORE (2<<8) | I2C_N_VAL_V2 (7) */
#define QUP_CONFIG_NO_INPUT   0x80

#define QUP_MX_OUTPUT_DONE    0x400

static BOOLEAN
QuPollState (
  UINT32  ReqState,
  UINT32  Mask
  )
{
  UINT32  i;
  UINT32  Val;

  for (i = 0; i < 10000; i++) {
    Val = MmioRead32 (QUP_BASE + QUP_STATE);
    if (((Val & QUP_STATE_VALID) != 0) && ((Val & Mask) == ReqState)) {
      return TRUE;
    }

    gBS->Stall (1);
  }

  return FALSE;
}

static BOOLEAN
QuSetState (
  UINT32  State
  )
{
  if (!QuPollState (0, 0)) {
    return FALSE;
  }

  MmioWrite32 (QUP_BASE + QUP_STATE, State);
  ArmDataSynchronizationBarrier ();
  return QuPollState (State, 3);
}

static UINT32
QuWriteProbe (
  UINT32  Addr7,
  UINT8   Data
  )
{
  UINT32  i;
  UINT32  Op = 0;
  UINT32  Status = 0;
  UINT32  Err = 0;
  UINT32  Word;

  MmioWrite32 (QUP_BASE + QUP_SW_RESET, 1);
  ArmDataSynchronizationBarrier ();
  if (!QuPollState (0, 0)) {
    return 0x10000; /* reset did not complete */
  }

  MmioWrite32 (QUP_BASE + QUP_CONFIG, QUP_CONFIG_I2C_V2);
  MmioWrite32 (QUP_BASE + QUP_I2C_MASTER_GEN, 1);
  ArmDataSynchronizationBarrier ();
  if (!QuPollState (QUP_I2C_MAST_GEN, QUP_I2C_MAST_GEN)) {
    return 0x20000; /* I2C master mode did not come up */
  }

  /* FIFO mode, byte repacking enabled. */
  MmioWrite32 (QUP_BASE + QUP_MX_OUTPUT_CNT, 0);
  MmioWrite32 (QUP_BASE + QUP_MX_INPUT_CNT, 0);
  MmioWrite32 (QUP_BASE + QUP_IO_MODE, 0xC000);

  /* 4 tag bytes + 1 data byte. */
  MmioWrite32 (QUP_BASE + QUP_MX_WRITE_CNT, 5);
  MmioWrite32 (QUP_BASE + QUP_CONFIG, QUP_CONFIG_I2C_V2 | QUP_CONFIG_NO_INPUT);

  if (!QuSetState (1)) { /* RUN */
    return 0x30000;
  }

  /* 100 kHz from a 19.2 MHz source: hs_div=3, fs_div=93. */
  MmioWrite32 (QUP_BASE + QUP_I2C_CLK_CTL, 0x35D);
  ArmDataSynchronizationBarrier ();

  if (!QuSetState (3)) { /* PAUSE */
    return 0x40000;
  }

  /* QUP v2 tags: START | addr+W | DATAWR_STOP | len, then the data byte. */
  Word = 0x81 | (((Addr7 << 1) & 0xFF) << 8) | (0x83 << 16) | (1U << 24);
  MmioWrite32 (QUP_BASE + QUP_OUT_FIFO_BASE, Word);
  MmioWrite32 (QUP_BASE + QUP_OUT_FIFO_BASE, Data);
  ArmDataSynchronizationBarrier ();

  if (!QuSetState (1)) { /* RUN */
    return 0x50000;
  }

  for (i = 0; i < 2000; i++) {
    Op     = MmioRead32 (QUP_BASE + QUP_OPERATIONAL);
    Status = MmioRead32 (QUP_BASE + QUP_I2C_STATUS);
    Err    = MmioRead32 (QUP_BASE + QUP_ERROR_FLAGS);

    if (((Op & QUP_MX_OUTPUT_DONE) != 0) ||
        ((Status & 0x38000FC) != 0) ||
        ((Err & 0x7C) != 0)) {
      break;
    }

    gBS->Stall (100);
  }

  MmioWrite32 (QUP_BASE + QUP_ERROR_FLAGS, Err & 0x7C);
  MmioWrite32 (QUP_BASE + QUP_I2C_STATUS, Status & 0x38000FC);
  MmioWrite32 (QUP_BASE + QUP_STATE, 0);
  ArmDataSynchronizationBarrier ();

  /* bits 0-27: I2C status errors, bits 8-14: QUP errors, bit 16: timeout */
  return (Status & 0x38000FC) | ((Err & 0x7C) << 8) | ((i >= 2000) ? 0x10000 : 0);
}

VOID
TouchI2cProbe (
  VOID
  )
{
  UINT32  Hw = MmioRead32 (QUP_BASE + QUP_HW_VERSION);
  UINT32  R;

  DEBUG ((DEBUG_ERROR, "TouchI2c: QUP2 hwver=%x\n", Hw));

  R = QuWriteProbe (0x48, 0);
  DEBUG ((DEBUG_ERROR, "TouchI2c: probe %x -> %x\n", 0x48, R));

  R = QuWriteProbe (0x20, 0);
  DEBUG ((DEBUG_ERROR, "TouchI2c: probe %x -> %x\n", 0x20, R));

  R = QuWriteProbe (0x2C, 0);
  DEBUG ((DEBUG_ERROR, "TouchI2c: probe %x -> %x\n", 0x2C, R));

  R = QuWriteProbe (0x4A, 0);
  DEBUG ((DEBUG_ERROR, "TouchI2c: probe %x -> %x\n", 0x4A, R));
}
