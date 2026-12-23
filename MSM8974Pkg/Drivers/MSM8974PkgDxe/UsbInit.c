/** @file
  MSM8974 USB3 (DWC3) controller bring-up.

  Enables the USB30 GDSC, the GCC clocks (USB30 master 125 MHz, mock UTMI
  48 MHz divided to 24 MHz, sleep/PHY sleep clocks and the AXI interface),
  releases the USB30/USB2A/USB3 PHY resets, selects USB3 on the primary port
  and initialises the QSCRATCH HS/SS PHY registers.  The Windows UFX/UR
  Synopsys drivers then own the DWC3 core.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Platform/iomap.h>

#include "UsbInit.h"

#define USB30_MASTER_CMD_RCGR   GCC_USB30_MASTER_CMD_RCGR
#define USB30_MASTER_CFG_RCGR   GCC_USB30_MASTER_CFG_RCGR
#define USB30_MASTER_M          GCC_USB30_MASTER_M
#define USB30_MASTER_N          GCC_USB30_MASTER_N
#define USB30_MASTER_D          GCC_USB30_MASTER_D

#define QS_GENERAL_CFG          0x08
#define QS_HS_PHY_CTRL          0x10
#define QS_HS_PHY_PARAM         0x14
#define QS_CGCTL                0x28
#define QS_SS_PHY_CTRL          0x30

#define USB30_GDSC_PWR_ON       (1U << 31)

static BOOLEAN
WaitRegMask (
  UINTN   Reg,
  UINT32  Mask,
  BOOLEAN Set
  )
{
  UINT32  i;

  for (i = 0; i < 100000; i++) {
    UINT32  Val = MmioRead32 (Reg);
    if (((Val & Mask) != 0) == Set) {
      return TRUE;
    }

    gBS->Stall (1);
  }

  return FALSE;
}

static VOID
RcgStart (
  UINTN  CmdReg
  )
{
  MmioOr32 (CmdReg, 1);
  WaitRegMask (CmdReg, 1, FALSE);
}

static VOID
UsbClocksInit (
  VOID
  )
{
  UINT32  Val;
  UINT32  i;

  /* GPLL0 (600 MHz) feeds the USB30 master and UTMI clock sources. */
  MmioOr32 (APCS_GPLL_ENA_VOTE, 1);

  /* USB30 GDSC: disable HW control / SW override, clear collapse, poll on. */
  Val  = MmioRead32 (GCC_USB30_GDSC);
  Val &= ~0x7U;
  Val &= ~((0xFU << 20) | (0xFU << 16) | (0xFU << 12));
  Val |= (0x2U << 20) | (0x8U << 16) | (0x2U << 12);
  MmioWrite32 (GCC_USB30_GDSC, Val);
  WaitRegMask (GCC_USB30_GDSC, USB30_GDSC_PWR_ON, TRUE);

  /* usb30_master_clk_src: GPLL0 * 5 / 24 = 125 MHz (dual-edge MND). */
  MmioWrite32 (USB30_MASTER_M, 5);
  MmioWrite32 (USB30_MASTER_N, ~(24U - 5U));
  MmioWrite32 (USB30_MASTER_D, ~24U);
  MmioWrite32 (USB30_MASTER_CFG_RCGR, (2U << 12) | (1U << 8) | 1U);
  RcgStart (USB30_MASTER_CMD_RCGR);

  /* usb30_mock_utmi_clk_src: GPLL0 / 12.5 = 48 MHz (HID 24), then /2. */
  MmioWrite32 (GCC_USB30_MOCK_UTMI_CFG_RCGR, (1U << 8) | 24U);
  RcgStart (GCC_USB30_MOCK_UTMI_CMD_RCGR);

  /* Branch enables. */
  MmioOr32 (GCC_USB30_MASTER_CBCR, 1);
  MmioOr32 (SYS_NOC_USB3_AXI_CBCR, 1);
  MmioOr32 (GCC_USB30_SLEEP_CBCR, 1);
  MmioOr32 (GCC_USB2A_PHY_SLEEP_CBCR, 1);

  /* mock UTMI branch divider: CDIV = 1 (divide source by 2 -> 24 MHz). */
  Val  = MmioRead32 (GCC_USB30_MOCK_UTMI_CBCR);
  Val &= ~(0xFFU << 16);
  Val |= (1U << 16) | 1U;
  MmioWrite32 (GCC_USB30_MOCK_UTMI_CBCR, Val);

  /* USB_HS (HSUSB/PHY block at 0xF9A55000): GPLL0 / 8 = 75 MHz. */
  MmioWrite32 (USB_HS_SYSTEM_CFG_RCGR, (1U << 8) | 15U);
  MmioOr32 (USB_HS_SYSTEM_CMD_RCGR, 1);
  WaitRegMask (USB_HS_SYSTEM_CMD_RCGR, 1, FALSE);
  MmioOr32 (USB_HS_AHB_CBCR, 1);
  MmioOr32 (USB_HS_SYSTEM_CBCR, 1);

  /* Reset the USB30 core, SS PHY, USB2A PHY and USB_HS blocks. */
  MmioOr32 (GCC_USB_30_BCR, 1);
  MmioOr32 (GCC_USB3_PHY_BCR, 1);
  MmioOr32 (GCC_USB2A_PHY_BCR, 1);
  MmioOr32 (USB_HS_BCR, 1);
  gBS->Stall (1000);
  MmioAnd32 (GCC_USB_30_BCR, ~1U);
  MmioAnd32 (GCC_USB3_PHY_BCR, ~1U);
  MmioAnd32 (GCC_USB2A_PHY_BCR, ~1U);
  MmioAnd32 (USB_HS_BCR, ~1U);
  gBS->Stall (1000);

  for (i = 0; i < 1000; i++) {
    if ((MmioRead32 (GCC_USB30_MASTER_CBCR) & (1U << 31)) == 0 &&
        (MmioRead32 (GCC_USB30_MOCK_UTMI_CBCR) & (1U << 31)) == 0) {
      break;
    }
    gBS->Stall (10);
  }
}

static VOID
UlpiWake (
  VOID
  )
{
  UINT32  i;

  MmioWrite32 (MSM_USB_BASE + 0x170, (1U << 31) | (1U << 29));
  for (i = 0; i < 2000; i++) {
    if ((MmioRead32 (MSM_USB_BASE + 0x170) & (1U << 31)) == 0) {
      break;
    }
    gBS->Stall (1);
  }
}

static VOID
UlpiWrite (
  UINT8  Addr,
  UINT8  Value
  )
{
  UINT32  i;

  UlpiWake ();
  MmioWrite32 (MSM_USB_BASE + 0x170, (1U << 30) | (1U << 29) | ((UINT32)Addr << 16) | Value);
  for (i = 0; i < 2000; i++) {
    if ((MmioRead32 (MSM_USB_BASE + 0x170) & (1U << 30)) == 0) {
      break;
    }
    gBS->Stall (1);
  }
}

static UINT32
UlpiRead (
  UINT8  Addr
  )
{
  UINT32  i;
  UINT32  v;

  UlpiWake ();
  MmioWrite32 (MSM_USB_BASE + 0x170, (1U << 30) | ((UINT32)Addr << 16));
  for (i = 0; i < 2000; i++) {
    v = MmioRead32 (MSM_USB_BASE + 0x170);
    if ((v & (1U << 30)) == 0) {
      return (v >> 8) & 0xFF;
    }
    gBS->Stall (1);
  }
  return 0xFFFF;
}

static VOID
UsbPhyInit (
  VOID
  )
{
  /*
   * Synopsys 28nm HS PHY used by the ChipIdea (CI) USB2 controller
   * (Sony msm_otg reset sequence): select the primary PHY in TCSR, link
   * reset, PORTSC PTS = ULPI (2 << 30, value 0x80000000), POR pulses on
   * USB_PHY_CTRL around the ULPI vendor init write, then force VBUS valid.
   */
  MmioWrite32 (USB2_PHY_SEL, 0);

  {
    UINT32  AhbMode = MmioRead32 (MSM_USB_BASE + 0x98);
    if (AhbMode & (1U << 31)) {
      MmioWrite32 (MSM_USB_BASE + 0x98, AhbMode & ~(1U << 31));
    }
  }

  /* Link reset, then configure AHB mode and ULPI PHY on PORTSC. */
  MmioWrite32 (MSM_USB_BASE + 0x140, 2);
  WaitRegMask (MSM_USB_BASE + 0x140, 2, FALSE);
  MmioWrite32 (MSM_USB_BASE + 0x184, 0x80000000);
  MmioWrite32 (MSM_USB_BASE + 0x90, 0);
  MmioWrite32 (MSM_USB_BASE + 0x98, 8);
  gBS->Stall (100000);

  /* PHY POR pulse, ULPI vendor init (0x81 = 0x64 on Z2), second POR. */
  MmioAnd32 (MSM_USB_BASE + 0x240, ~1U);
  MmioOr32 (MSM_USB_BASE + 0x240, 1U);
  gBS->Stall (20);
  MmioAnd32 (MSM_USB_BASE + 0x240, ~1U);
  gBS->Stall (20);
  UlpiWrite (0x81, 0x64);
  MmioOr32 (MSM_USB_BASE + 0x240, 1U);
  gBS->Stall (20);
  MmioAnd32 (MSM_USB_BASE + 0x240, ~1U);
  gBS->Stall (20);
  UlpiWrite (0x89, 0x01);   /* ULPI_SET(0x88): OTG comparator disable */
  UlpiWrite (0x97, 0x03);   /* ULPI_SET(0x96): VBUSVLDEXTSEL | VBUSVLDEXT */

  /* QSCRATCH SS PHY reset/power sequence. */
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_SS_PHY_CTRL, 0x10210002);
  gBS->Stall (30000);
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_SS_PHY_CTRL, 0x10210082);
  gBS->Stall (2000);
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_SS_PHY_CTRL, 0x10210002);
  gBS->Stall (2000);
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_SS_PHY_CTRL, 0x11210102);
  gBS->Stall (2000);

  /* QSCRATCH HS PHY control and board tuning (Z2: 0xd0cc27). */
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_HS_PHY_CTRL, 0x05220BB2);
  gBS->Stall (2000);
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_GENERAL_CFG, 0x4);
  MmioWrite32 (MSM_USB30_QSCRATCH_BASE + QS_HS_PHY_PARAM, 0x00D0CC27);
  MmioOr32 (MSM_USB30_QSCRATCH_BASE + QS_CGCTL, 0x18);
}

VOID
UsbInit (
  VOID
  )
{
  UsbClocksInit ();
  UsbPhyInit ();

  DEBUG ((DEBUG_ERROR, "UsbInit: CI ID=%x HWGEN=%x PHYCTRL=%x TCSR=%x\n",
    MmioRead32 (MSM_USB_BASE + 0x00),
    MmioRead32 (MSM_USB_BASE + 0x04),
    MmioRead32 (MSM_USB_BASE + 0x240),
    MmioRead32 (USB2_PHY_SEL)));
  DEBUG ((DEBUG_ERROR, "UsbInit: PORTSC=%x\n", MmioRead32 (MSM_USB_BASE + 0x184)));

  /*
   * UEFI device-mode connection test: reset the controller, keep PORTSC at
   * ULPI PTS, configure device mode with OTGSC.OT cleared (device-mode
   * DP/DM pull-downs would otherwise mask the D+ pull-up) and assert the
   * D+ pull-up for ~20 seconds.
   */
  MmioWrite32 (MSM_USB_BASE + 0x140, 2);
  WaitRegMask (MSM_USB_BASE + 0x140, 2, FALSE);
  {
    UINT32  Ps = MmioRead32 (MSM_USB_BASE + 0x184);
    DEBUG ((DEBUG_ERROR, "UsbInit: POSTRST PORTSC=%x\n", Ps));
    MmioWrite32 (MSM_USB_BASE + 0x184, (Ps & ~(3U << 30)) | (2U << 30));
  }
  MmioWrite32 (MSM_USB_BASE + 0x90, 0);
  MmioWrite32 (MSM_USB_BASE + 0x98, 8);
  MmioAnd32 (MSM_USB_BASE + 0x9C, ~(1U << 4));
  MmioAnd32 (MSM_USB_BASE + 0xA0, ~(1U << 19));
  MmioOr32 (MSM_USB_BASE + 0xA0, (1U << 7));
  MmioWrite32 (MSM_USB_BASE + 0x1A8, 0xA);
  MmioWrite32 (MSM_USB_BASE + 0x144, 0xFFFFFFFF);
  MmioAnd32 (MSM_USB_BASE + 0x1A4, ~8U);
  MmioOr32 (MSM_USB_BASE + 0x140, (1U << 25) | 1U);
  gBS->Stall (200000);
  DEBUG ((DEBUG_ERROR, "UsbInit: DEV PORTSC=%x OTG=%x STS=%x CMD=%x MODE=%x ULPI=%x/%x/%x\n",
    MmioRead32 (MSM_USB_BASE + 0x184), MmioRead32 (MSM_USB_BASE + 0x1A4),
    MmioRead32 (MSM_USB_BASE + 0x144), MmioRead32 (MSM_USB_BASE + 0x140),
    MmioRead32 (MSM_USB_BASE + 0x1A8), UlpiRead (0x80), UlpiRead (0x04), UlpiRead (0x0A)));
  gBS->Stall (20000000);
  MmioAnd32 (MSM_USB_BASE + 0x140, ~((1U << 25) | 1U));
  gBS->Stall (100000);
}
