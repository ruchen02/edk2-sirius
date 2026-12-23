/** @file
  Serial port library for the Qualcomm UARTDM block on MSM8974.

  On the Sony Xperia Z2 (D6503, "sirius") the debug UART is BLSP1 UART2 at
  0xF991E000 on GPIO4 (TX) / GPIO5 (RX), function 2. That is the port the
  stock LK/aboot logs to and the port mainline enables for shinano
  ("blsp1_uart2", serial0).

  Two modes, selected by gMSM8974PkgTokenSpaceGuid.PcdSerialConfigureInFirmware:

    FALSE (default) - the bootloader already brought the UART up as 115200 8N1
      and this library only drives the transfer path. This mirrors what the
      MSM8905/MSM8909 ports do (there lk2nd configures the port) and is the
      right choice when the stock LK has already initialised the console.

    TRUE - the firmware re-initialises the port itself: TLMM pin mux, the
      BLSP AHB + UART application clock (1.8432 MHz off GPLL0), line control
      and a channel reset, replicating LK's uart_dm_init() register sequence.
      Use this when nothing comes out of the port, or to prove that the
      firmware - not the bootloader - can bring the console up.

  The firmware sets the UART application clock to 1.8432 MHz and the divisor
  code to 0xFF, which is what Windows' built-in MSM8974 kernel debugger
  transport (kdserial/msm8974.c) assumes when it writes 0xFF for 115200 baud.
  LK leaves the clock at 7.3728 MHz with code 0xCC (also 115200 baud), which
  makes Windows' debugger run the line at 460800 baud instead.

  Copyright (c) 2026, the MSM8974 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/SerialPortLib.h>
#include <Platform/iomap.h>

/* Register offsets of the BLSP-based UARTDM block. */
#define UART_DM_MR1               0x000
#define UART_DM_MR2               0x004
#define UART_DM_IPR               0x018
#define UART_DM_TFWR              0x01C
#define UART_DM_RFWR              0x020
#define UART_DM_HCR               0x024
#define UART_DM_DMRX              0x034
#define UART_DM_DMEN              0x03C
#define UART_DM_NO_CHARS_FOR_TX   0x040
#define UART_DM_CSR               0x0A0
#define UART_DM_SR                0x0A4
#define UART_DM_CR                0x0A8
#define UART_DM_IMR               0x0B0
#define UART_DM_IRDA              0x0B8
#define UART_DM_TF                0x100
#define UART_DM_RF                0x140

/* MR2: 8 data bits (3 << 4), 1 stop bit (1 << 2), no parity (0 << 0). */
#define UART_DM_MR2_8N1           0x34

#define UART_DM_SR_TXRDY          (1U << 2)
#define UART_DM_SR_TXEMT          (1U << 3)
#define UART_DM_SR_RXRDY          (1U << 0)
#define UART_DM_SR_OVERRUN        (1U << 4)

/* Channel commands live in bits 4..7 and 11..14 of the command register. */
#define UART_DM_CR_CH_CMD(x)      ((((x) & 0xF) << 4) | (((x) >> 4) << 11))
#define UART_DM_CMD_RESET_RX      UART_DM_CR_CH_CMD(1)
#define UART_DM_CMD_RESET_TX      UART_DM_CR_CH_CMD(2)
#define UART_DM_CMD_RESET_ERR     UART_DM_CR_CH_CMD(3)
#define UART_DM_CMD_RES_STALE     UART_DM_CR_CH_CMD(8)
#define UART_DM_CMD_RES_TX_ERR    UART_DM_CR_CH_CMD(0x10)
#define UART_DM_CMD_CLR_TX_DONE   UART_DM_CR_CH_CMD(0x11)
/* General command 3 = reset the TX_READY interrupt. */
#define UART_DM_GCMD_RES_TX_RDY   (3U << 8)

#define UART_DM_CR_RX_ENABLE      1U
#define UART_DM_CR_TX_ENABLE      4U

/*
 * Bit rate divisor codes for the 1.8432 MHz UART application clock, the same
 * table Windows' kdserial/msm8974.c writes for each baud rate. 115200 is
 * divisor 1 = 0xFF (see also Linux msm_serial.c msm_find_best_baud).
 */
STATIC
UINT32
UartBaudCode (
  IN UINT32  BaudRate
  )
{
  switch (BaudRate) {
    case 4800:   return 0x77;
    case 9600:   return 0x99;
    case 19200:  return 0xBB;
    case 38400:  return 0xDD;
    case 57600:  return 0xEE;
    case 115200:
    default:     return 0xFF;
  }
}

#define UART_DM_DMRX_DEFAULT      0x220U

#define UART_TX_SPIN_LIMIT        1000000U

STATIC UINT32 mUartBase = 0;

STATIC
UINT32
UartBase (
  VOID
  )
{
  if (mUartBase == 0) {
    mUartBase = PcdGet32 (PcdSerialUartBase);
  }

  return mUartBase;
}

/**
  Configure the TLMM pins of the console UART.
**/
STATIC
VOID
UartConfigurePins (
  VOID
  )
{
  UINT32  TxPin;
  UINT32  RxPin;
  UINT32  Func;

  TxPin = PcdGet32 (PcdSerialTxGpio);
  RxPin = PcdGet32 (PcdSerialRxGpio);
  Func  = PcdGet32 (PcdSerialGpioFunc);

  /* TX: output, 8 mA, no pull. RX: input, 8 mA, pull-up. */
  MmioWrite32 (
    MSM8974_TLMM_GPIO_CFG (TxPin),
    MSM8974_GPIO_CFG_FUNC (Func) | MSM8974_GPIO_CFG_DRV_8MA | MSM8974_GPIO_CFG_PULL_NONE
    );
  MmioWrite32 (
    MSM8974_TLMM_GPIO_CFG (RxPin),
    MSM8974_GPIO_CFG_FUNC (Func) | MSM8974_GPIO_CFG_DRV_8MA | MSM8974_GPIO_CFG_PULL_UP
    );
}

/**
  Program the BLSP1 UART2 application clock to 1.8432 MHz.

  The RCG is driven from GPLL0 (600 MHz) with M=48, N=15625, D=1 -
  600 MHz * 48 / 15625 = 1.8432 MHz. Windows' MSM8974 debugger transport
  writes divisor code 0xFF for 115200 baud, which produces 115200 only at
  this clock rate (1.8432 MHz / 16 / 1).

  The MND register encoding follows clock_lib2_rcg_set_rate_mnd() and the F()
  macro in MSM8974-clock.c: the N and D registers hold the ones' complement
  values, CFG_RCGR selects GPLL0 (1) with divider 1 (2*1-1) and dual-edge
  mode, and CMD_RCGR bit 0 triggers and reports the update.
**/
STATIC
VOID
UartConfigureClock (
  VOID
  )
{
  UINT32  Spin;

  /* GPLL0 vote (bit 0 of APCS_GPLL_ENA_VOTE). */
  MmioOr32 (APCS_GPLL_ENA_VOTE, 1);
  for (Spin = 0; Spin < 1000000; Spin++) {
    if ((MmioRead32 (GPLL0_STATUS) & (1U << 17)) != 0) {
      break;
    }
  }

  /* BLSP1 AHB vote (bit 17 of APCS_CLOCK_BRANCH_ENA_VOTE) and branch. */
  MmioOr32 (APCS_CLOCK_BRANCH_ENA_VOTE, 1U << 17);
  MmioOr32 (MSM8974_BLSP1_AHB_CBCR, 1);

  /* MND values: M=48, N=~(15625-48), D=~15625. */
  MmioWrite32 (MSM8974_UART2_APPS_M, 48);
  MmioWrite32 (MSM8974_UART2_APPS_N, ~(15625U - 48U));
  MmioWrite32 (MSM8974_UART2_APPS_D, ~15625U);

  /* CFG_RCGR: divider 1 (bits 0..4), GPLL0 source (bits 8..10), dual-edge. */
  MmioWrite32 (MSM8974_UART2_APPS_CFG_RCGR, 0x2101);

  /* Trigger the RCG update (CMD_UPDATE_BIT = bit 0) and wait for it. */
  MmioOr32 (MSM8974_UART2_APPS_CMD_RCGR, 1);
  for (Spin = 0; Spin < 1000000; Spin++) {
    if ((MmioRead32 (MSM8974_UART2_APPS_CMD_RCGR) & 1) == 0) {
      break;
    }
  }

  /* Enable the application clock branch and wait until it is on. */
  MmioOr32 (MSM8974_UART2_APPS_CBCR, 1);
  for (Spin = 0; Spin < 1000000; Spin++) {
    if ((MmioRead32 (MSM8974_UART2_APPS_CBCR) & (1U << 31)) == 0) {
      break;
    }
  }
}

/*
 * RX state. The UARTDM word FIFO hands out four characters at a time, packed
 * little endian (first character in bits 7:0), so characters are buffered and
 * shifted out one by one.
 */
STATIC BOOLEAN  mRxInitialized = FALSE;
STATIC UINT32   mRxWord        = 0;
STATIC UINT32   mRxRemaining   = 0;
STATIC UINT32   mRxArmedBytes  = 0;

STATIC
VOID
UartRxInitialize (
  VOID
  )
{
  if (mRxInitialized) {
    return;
  }

  /* The bootloader path only sets up the transmit side; enable RX here. */
  MmioWrite32 (UartBase () + UART_DM_CR, UART_DM_CR_RX_ENABLE);
  MmioWrite32 (UartBase () + UART_DM_DMRX, UART_DM_DMRX_DEFAULT);
  mRxArmedBytes  = 0;
  mRxInitialized = TRUE;
}

/**
  Initialize the serial device hardware.

  With PcdSerialConfigureInFirmware = FALSE this is a no-op because the
  bootloader has already configured the port.

  @retval RETURN_SUCCESS  The serial device was initialized.
**/
RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  UINT32  Base;

  if (!PcdGetBool (PcdSerialConfigureInFirmware)) {
    return RETURN_SUCCESS;
  }

  Base = UartBase ();

  UartConfigurePins ();
  UartConfigureClock ();

  /* Line control: 8 data bits, no parity, 1 stop bit. */
  MmioWrite32 (Base + UART_DM_MR1, 0);
  MmioWrite32 (Base + UART_DM_MR2, UART_DM_MR2_8N1);

  /* Watermarks: interrupt when the TX FIFO is empty / RX FIFO is empty. */
  MmioWrite32 (Base + UART_DM_TFWR, 0);
  MmioWrite32 (Base + UART_DM_RFWR, 0);

  /* Stale timeout and interrupt programming. */
  MmioWrite32 (Base + UART_DM_IPR, 0x0F);
  MmioWrite32 (Base + UART_DM_IMR, 0x0);

  /* No IrDA, no hunt character, RX/TX through the FIFO (no data mover). */
  MmioWrite32 (Base + UART_DM_IRDA, 0);
  MmioWrite32 (Base + UART_DM_HCR, 0);
  MmioWrite32 (Base + UART_DM_DMEN, 0);

  /* Channel reset, same order as LK's msm_boot_uart_dm_reset(). */
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RESET_RX);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RESET_TX);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RESET_ERR);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RES_TX_ERR);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RES_STALE);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_CLR_TX_DONE);

  /* Line rate for both directions. */
  MmioWrite32 (Base + UART_DM_CSR, UartBaudCode (PcdGet32 (PcdSerialBaudRate)));

  /* Finally enable the receiver and the transmitter. */
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CR_RX_ENABLE);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_CR_TX_ENABLE);

  mRxInitialized = FALSE;

  return RETURN_SUCCESS;
}

/**
  Write data to the serial device.

  @param  Buffer           The pointers to the data.
  @param  NumberOfBytes    The number of bytes to write.

  @return The number of bytes written.
**/
UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  UINTN   Index;
  UINTN   WordIndex;
  UINTN   Words;
  UINTN   Lane;
  UINT32  Spin;
  UINT32  Sr;
  UINT32  Word;
  UINT32  Base;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  Base = UartBase ();

  /*
   * Wait for the FIFO to drain, then program the transfer length once and push
   * four-character words. Re-programming NO_CHARS_FOR_TX and resetting
   * TX_READY for every character aborts transfers mid-flight and silently
   * drops bytes, which is exactly what a shell does to a console.
   */
  for (Spin = 0; Spin < UART_TX_SPIN_LIMIT; Spin++) {
    Sr = MmioRead32 (Base + UART_DM_SR);
    if ((Sr & UART_DM_SR_TXEMT) != 0) {
      break;
    }
  }

  MmioWrite32 (Base + UART_DM_NO_CHARS_FOR_TX, (UINT32)NumberOfBytes);
  MmioWrite32 (Base + UART_DM_CR, UART_DM_GCMD_RES_TX_RDY);

  Words = (NumberOfBytes + 3) / 4;
  Index = 0;

  for (WordIndex = 0; WordIndex < Words; WordIndex++) {
    Word = 0;
    for (Lane = 0; Lane < 4; Lane++) {
      if (Index < NumberOfBytes) {
        Word |= (UINT32)Buffer[Index++] << (8 * Lane);
      }
    }

    for (Spin = 0; Spin < UART_TX_SPIN_LIMIT; Spin++) {
      Sr = MmioRead32 (Base + UART_DM_SR);
      if ((Sr & UART_DM_SR_TXRDY) != 0) {
        break;
      }
    }

    MmioWrite32 (Base + UART_DM_TF, Word);
  }

  return NumberOfBytes;
}

/**
  Read data from the serial device.

  @param  Buffer           The pointers to the data.
  @param  NumberOfBytes    The number of bytes to read.

  @return The number of bytes read.
**/
UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  UINTN   Read;
  UINT32  Sr;
  UINT8   Char;
  UINT32  Base;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  Base = UartBase ();
  UartRxInitialize ();

  Read = 0;
  while (Read < NumberOfBytes) {
    if (mRxRemaining == 0) {
      Sr = MmioRead32 (Base + UART_DM_SR);
      if ((Sr & UART_DM_SR_RXRDY) == 0) {
        break;
      }

      if ((Sr & UART_DM_SR_OVERRUN) != 0) {
        /* Clear the error status so reception can resume. */
        MmioWrite32 (Base + UART_DM_CR, UART_DM_CMD_RESET_ERR);
      }

      mRxWord      = MmioRead32 (Base + UART_DM_RF);
      mRxRemaining = 4;
      mRxArmedBytes += 4;
      if (mRxArmedBytes >= UART_DM_DMRX_DEFAULT) {
        /* Start a fresh RX transfer; the counter saturates at DMRX. */
        MmioWrite32 (Base + UART_DM_DMRX, UART_DM_DMRX_DEFAULT);
        mRxArmedBytes = 0;
      }
    }

    Char = (UINT8)(mRxWord & 0xFF);
    mRxWord >>= 8;
    if (mRxRemaining != 0) {
      mRxRemaining--;
    }

    /* The FIFO pads short transfers with zeros; a console never sends NUL. */
    if (Char == 0) {
      continue;
    }

    Buffer[Read++] = Char;
  }

  return Read;
}

/**
  Poll the serial device for input.

  @retval TRUE   Data is available.
  @retval FALSE  No data is available.
**/
BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  UartRxInitialize ();

  if (mRxRemaining != 0) {
    return TRUE;
  }

  return (MmioRead32 (UartBase () + UART_DM_SR) & UART_DM_SR_RXRDY) != 0;
}

/**
  Set the control bits on a serial device.

  @param  Control  Control bits.

  @retval RETURN_SUCCESS  The control bits were set.
**/
RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return RETURN_SUCCESS;
}

/**
  Retrieve the status of the control bits on a serial device.

  @param  Control  The control bits.

  @retval RETURN_SUCCESS  The control bits were read.
**/
RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  *Control = 0;
  return RETURN_SUCCESS;
}

/**
  Set the baud rate, receive FIFO depth, transmit/receive time out, parity,
  data bits, and stop bits on a serial device.

  @retval RETURN_UNSUPPORTED  The requested attributes are not supported.
**/
RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
