/** @file
  Text console on the MSM8974 panel, drawn into the framebuffer the bootloader
  left running.

  LK brings MDSS/MDP5 and the DSI panel up for the boot splash and keeps them
  alive across the handover ("Continuous splash enabled, keeping panel alive").
  On this device the live pipeline is the RGB0 source pipe and the firmware
  sees it as:

      [panel] live pipe RGB0: base=0x03200000 1080x1920 stride=3240 (3 bytes/px)

  i.e. packed 24 bpp RGB888, confirmed by the hardware's own CURRENT_SRC0
  register (and by a marker painted into it showing up on the panel). So
  instead of rebuilding the DSI PHY, the panel command sequence and the MDP5
  pipeline, this driver probes those registers read-only, finds the buffer the
  pipe is scanning, and draws text straight into it. No MDP5 register is
  written, so nothing here can break the display configuration LK left behind.

  It installs EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL, so ConSplitter adds the panel to
  ConOut next to the UART console.

  Cache coherency matters: the framebuffer is normal write-back cached RAM for
  the CPU, while MDP5 fetches it from DDR. Drawing therefore tracks a dirty
  rectangle and cleans it with WriteBackDataCacheRange() before the display
  could read stale lines.

  Font: Resources/font5x12.h (the Android/LK 5x12 font): two 32-bit words per
  glyph, bits 0..4 of word 0 are the top row with bit 0 the leftmost pixel, and
  word 1 holds the bottom six rows - the convention LK's fbcon uses.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Platform/iomap.h>
#include <Resources/font5x12.h>

/* MDP5 (MDSS) registers, from CAF's mdss_mdp_hwio.h. */
#define MDP5_SSPP_SRC_SIZE      0x000
#define MDP5_SSPP_SRC_YSTRIDE0  0x024
#define MDP5_SSPP_SRC_FORMAT    0x030
#define MDP5_SSPP_CURRENT_SRC0  0x0A4

typedef struct {
  CONST CHAR8  *Name;
  UINT32        Offset;
} MDP5_PIPE;

/* MDSS_MDP_SSPP_VIG0..2, RGB0..2, DMA0..1 (this device's pipe offsets). */
STATIC CONST MDP5_PIPE  mPipes[] = {
  { "VIG0", 0x1200 }, { "VIG1", 0x1600 }, { "VIG2", 0x1A00 },
  { "RGB0", 0x1E00 }, { "RGB1", 0x2200 }, { "RGB2", 0x2600 },
  { "DMA0", 0x2A00 }, { "DMA1", 0x2E00 },
};

#define FONT_W       5
#define FONT_H       12
#define CELL_W       8
#define CELL_H       16
#define CELL_PAD_X   1
#define CELL_PAD_Y   2

/*
 * PcdPanelTextScale: integer pixel scale applied to the 5x12 font and its
 * 8x16 cell. On the 1080x1920 panel scale 1 is 135x120 tiny cells; the device
 * configuration picks 2 (67x60) or 3 (45x40) for readable firmware text.
 */
STATIC UINT32  mTextScale = 1;

#define SCALED_CELL_W  (CELL_W * mTextScale)
#define SCALED_CELL_H  (CELL_H * mTextScale)

typedef struct {
  UINT8   *Base;
  UINT32   Stride;
  UINT32   Bpp;
  UINT32   Width;
  UINT32   Height;
  UINT32   Cols;
  UINT32   Rows;
  UINT32   CursorX;
  UINT32   CursorY;
  UINT32   Fg;
  UINT32   Bg;
  /* Dirty rectangle in pixels, for the cache maintenance in CleanDirty(). */
  UINT32   DirtyX0;
  UINT32   DirtyY0;
  UINT32   DirtyX1;
  UINT32   DirtyY1;
  BOOLEAN  Dirty;
} PANEL_CONSOLE;

STATIC PANEL_CONSOLE  mCon;

/* The classic 16 colour EGA palette as 0xRRGGBB. */
STATIC CONST UINT32  mPalette[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
  0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
  0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
  0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE  mMode = {
  1,    /* MaxMode: a single console mode */
  0,    /* Mode */
  0x07, /* Attribute: light grey on black */
  0,    /* CursorColumn */
  0,    /* CursorRow */
  TRUE  /* CursorVisible */
};

STATIC
VOID
CleanDirty (
  VOID
  )
{
  UINT32  Row;
  UINT8  *Line;

  if (!mCon.Dirty) {
    return;
  }

  for (Row = mCon.DirtyY0; Row <= mCon.DirtyY1; Row++) {
    Line = mCon.Base + (UINTN)Row * mCon.Stride + (UINTN)mCon.DirtyX0 * mCon.Bpp;
    WriteBackDataCacheRange (Line, (UINTN)(mCon.DirtyX1 - mCon.DirtyX0 + 1) * mCon.Bpp);
  }

  ArmDataSynchronizationBarrier ();
  mCon.Dirty = FALSE;
}

STATIC
VOID
MarkDirty (
  IN UINT32  X,
  IN UINT32  Y
  )
{
  if ((X >= mCon.Width) || (Y >= mCon.Height)) {
    return;
  }

  if (!mCon.Dirty) {
    mCon.DirtyX0 = X;
    mCon.DirtyY0 = Y;
    mCon.DirtyX1 = X;
    mCon.DirtyY1 = Y;
    mCon.Dirty  = TRUE;
    return;
  }

  if (X < mCon.DirtyX0) {
    mCon.DirtyX0 = X;
  }

  if (Y < mCon.DirtyY0) {
    mCon.DirtyY0 = Y;
  }

  if (X > mCon.DirtyX1) {
    mCon.DirtyX1 = X;
  }

  if (Y > mCon.DirtyY1) {
    mCon.DirtyY1 = Y;
  }
}

STATIC
VOID
PutPixel (
  IN UINT32  X,
  IN UINT32  Y,
  IN UINT32  Color
  )
{
  UINT8  *Pixel;

  if ((X >= mCon.Width) || (Y >= mCon.Height)) {
    return;
  }

  Pixel = mCon.Base + (UINTN)Y * mCon.Stride + (UINTN)X * mCon.Bpp;
  MarkDirty (X, Y);

  switch (mCon.Bpp) {
    case 2:
      *(volatile UINT16 *)Pixel = (UINT16)(((Color >> 19) & 0x1F) << 11 |
                                           (((Color >> 10) & 0x3F) << 5) |
                                           ((Color >> 3) & 0x1F));
      break;
    case 3:
      Pixel[0] = (UINT8)(Color & 0xFF);
      Pixel[1] = (UINT8)((Color >> 8) & 0xFF);
      Pixel[2] = (UINT8)((Color >> 16) & 0xFF);
      break;
    default:
      *(volatile UINT32 *)Pixel = Color & 0x00FFFFFF;
      break;
  }
}

STATIC
VOID
FillRect (
  IN UINT32  X,
  IN UINT32  Y,
  IN UINT32  Width,
  IN UINT32  Height,
  IN UINT32  Color
  )
{
  UINT32  Row;
  UINT32  Col;

  for (Row = 0; Row < Height; Row++) {
    for (Col = 0; Col < Width; Col++) {
      PutPixel (X + Col, Y + Row, Color);
    }
  }
}

/**
  Draw one character cell: clear it to the background colour, then paint the
  glyph's set pixels in the foreground colour.
**/
STATIC
VOID
DrawCell (
  IN UINT32  CellX,
  IN UINT32  CellY,
  IN CHAR8   Char
  )
{
  UINT32        X0;
  UINT32        Y0;
  UINT32        Row;
  UINT32        Col;
  CONST UINT32  *Glyph;

  X0 = CellX * SCALED_CELL_W;
  Y0 = CellY * SCALED_CELL_H;

  FillRect (X0, Y0, SCALED_CELL_W, SCALED_CELL_H, mCon.Bg);

  if ((Char < 32) || (Char > 126)) {
    return;
  }

  Glyph = &font5x12[(Char - 32) * 2];

  for (Row = 0; Row < FONT_H; Row++) {
    /* Word 0 holds rows 0..5, word 1 rows 6..11; bit 0 is the leftmost pixel. */
    UINT32  Bits = Glyph[Row / 6] >> ((Row % 6) * FONT_W);

    for (Col = 0; Col < FONT_W; Col++) {
      if ((Bits & (1U << Col)) != 0) {
        FillRect (
          X0 + (CELL_PAD_X + Col) * mTextScale,
          Y0 + (CELL_PAD_Y + Row) * mTextScale,
          mTextScale,
          mTextScale,
          mCon.Fg
          );
      }
    }
  }
}

STATIC
VOID
ScrollOneCellRow (
  VOID
  )
{
  UINTN  RowBytes;

  RowBytes = (UINTN)(mCon.Height - SCALED_CELL_H) * mCon.Stride;
  CopyMem (mCon.Base, mCon.Base + (UINTN)SCALED_CELL_H * mCon.Stride, RowBytes);
  FillRect (0, mCon.Height - SCALED_CELL_H, mCon.Width, SCALED_CELL_H, mCon.Bg);

  /* The memmove above touched everything, not just the last cell row. */
  mCon.DirtyX0 = 0;
  mCon.DirtyY0 = 0;
  mCon.DirtyX1 = mCon.Width - 1;
  mCon.DirtyY1 = mCon.Height - 1;
  mCon.Dirty   = TRUE;
}

STATIC
VOID
DrawCursor (
  IN BOOLEAN  Visible
  )
{
  UINT32  X0;
  UINT32  Y0;

  if (!mMode.CursorVisible) {
    return;
  }

  X0 = mCon.CursorX * SCALED_CELL_W;
  Y0 = mCon.CursorY * SCALED_CELL_H;

  FillRect (
    X0 + CELL_PAD_X * mTextScale,
    Y0 + SCALED_CELL_H - 2 * mTextScale,
    FONT_W * mTextScale,
    2 * mTextScale,
    Visible ? mCon.Fg : mCon.Bg
    );
}

STATIC
VOID
PutChar (
  IN CHAR8  Char
  )
{
  if (Char == '\r') {
    DrawCursor (FALSE);
    mCon.CursorX       = 0;
    mMode.CursorColumn = 0;
    return;
  }

  if (Char == '\n') {
    DrawCursor (FALSE);
    mCon.CursorX       = 0;
    mMode.CursorColumn = 0;
    mCon.CursorY++;
    if (mCon.CursorY >= mCon.Rows) {
      ScrollOneCellRow ();
      mCon.CursorY = mCon.Rows - 1;
    }

    mMode.CursorRow = (INT32)mCon.CursorY;
    return;
  }

  if (Char == 0x08) {
    if (mCon.CursorX > 0) {
      DrawCursor (FALSE);
      mCon.CursorX--;
      DrawCell (mCon.CursorX, mCon.CursorY, ' ');
      mMode.CursorColumn = (INT32)mCon.CursorX;
    }

    return;
  }

  DrawCell (mCon.CursorX, mCon.CursorY, Char);
  mCon.CursorX++;
  if (mCon.CursorX >= mCon.Cols) {
    PutChar ('\n');
    return;
  }

  mMode.CursorColumn = (INT32)mCon.CursorX;
}

STATIC
EFI_STATUS
EFIAPI
PanelReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  mMode.Attribute     = 0x07;
  mMode.CursorColumn  = 0;
  mMode.CursorRow     = 0;
  mMode.CursorVisible = TRUE;
  mCon.CursorX        = 0;
  mCon.CursorY        = 0;
  mCon.Fg             = mPalette[0x07];
  mCon.Bg             = mPalette[0x00];

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  while ((String != NULL) && (*String != 0)) {
    if ((*String >= 0x20) && (*String < 0x7F)) {
      PutChar ((CHAR8)*String);
    } else if (*String == L'\n') {
      PutChar ('\r');
      PutChar ('\n');
    } else if (*String == L'\r') {
      PutChar ('\r');
    } else if (*String == L'\b') {
      PutChar (0x08);
    }

    String++;
  }

  DrawCursor (TRUE);
  CleanDirty ();

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelQueryMode (
  IN  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN  UINTN                            ModeNumber,
  OUT UINTN                            *Columns,
  OUT UINTN                            *Rows
  )
{
  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }

  *Columns = mCon.Cols;
  *Rows    = mCon.Rows;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }

  DrawCursor (FALSE);
  CleanDirty ();

  mMode.Mode         = 0;
  mMode.CursorColumn = 0;
  mMode.CursorRow    = 0;
  mCon.CursorX       = 0;
  mCon.CursorY       = 0;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  mMode.Attribute = (INT32)(Attribute & 0x7F);
  mCon.Fg         = mPalette[mMode.Attribute & 0x0F];
  mCon.Bg         = mPalette[(mMode.Attribute >> 4) & 0x07];

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  FillRect (0, 0, mCon.Width, mCon.Height, mCon.Bg);
  CleanDirty ();

  mCon.CursorX       = 0;
  mCon.CursorY       = 0;
  mMode.CursorColumn = 0;
  mMode.CursorRow    = 0;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  if ((Column >= mCon.Cols) || (Row >= mCon.Rows)) {
    return EFI_UNSUPPORTED;
  }

  DrawCursor (FALSE);
  CleanDirty ();

  mCon.CursorX       = (UINT32)Column;
  mCon.CursorY       = (UINT32)Row;
  mMode.CursorColumn = (INT32)Column;
  mMode.CursorRow    = (INT32)Row;

  DrawCursor (TRUE);
  CleanDirty ();

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PanelEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  DrawCursor (FALSE);
  mMode.CursorVisible = Visible;
  DrawCursor (TRUE);
  CleanDirty ();

  return EFI_SUCCESS;
}

/* A minimal device path (Vendor -> End), because consumers such as
 * ConPlatformDxe expect every console device to have one. */
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} PANEL_DEVICE_PATH;

STATIC CONST PANEL_DEVICE_PATH  mPanelDevicePathFull = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) }
    },
    { 0x9c1d5b34, 0x2f4a, 0x4e77, { 0x8b, 0x31, 0x6d, 0x2c, 0x7a, 0x9e, 0x54, 0x11 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mPanelTextOut = {
  PanelReset,
  PanelOutputString,
  PanelTestString,
  PanelQueryMode,
  PanelSetMode,
  PanelSetAttribute,
  PanelClearScreen,
  PanelSetCursorPosition,
  PanelEnableCursor,
  &mMode
};

/**
  Find the framebuffer the running MDP5 pipeline is scanning out.
**/
STATIC
BOOLEAN
FindLiveFramebuffer (
  OUT UINT32  *Base,
  OUT UINT32  *Width,
  OUT UINT32  *Height,
  OUT UINT32  *Stride,
  OUT UINT32  *Bpp
  )
{
  UINTN   Index;
  UINT32  PipeBase;
  UINT32  Cur0;
  UINT32  SrcSize;

  for (Index = 0; Index < ARRAY_SIZE (mPipes); Index++) {
    PipeBase = MDP_BASE + mPipes[Index].Offset;
    Cur0     = MmioRead32 (PipeBase + MDP5_SSPP_CURRENT_SRC0);
    SrcSize  = MmioRead32 (PipeBase + MDP5_SSPP_SRC_SIZE);

    if ((Cur0 == 0) || (SrcSize == 0)) {
      continue;
    }

    *Base   = Cur0;
    *Width  = SrcSize & 0xFFFF;
    *Height = SrcSize >> 16;
    *Stride = MmioRead32 (PipeBase + MDP5_SSPP_SRC_YSTRIDE0);
    *Bpp    = 0;

    if ((*Width != 0) && ((*Stride % *Width) == 0)) {
      *Bpp = *Stride / *Width;
    }

    DEBUG ((
      EFI_D_INFO | EFI_D_LOAD,
      "[panel] live pipe %a: base=0x%08x %ux%u stride=%u (%u bytes/px) fmt=0x%08x\n",
      mPipes[Index].Name,
      *Base,
      *Width,
      *Height,
      *Stride,
      *Bpp,
      MmioRead32 (PipeBase + MDP5_SSPP_SRC_FORMAT)
      ));

    if ((*Bpp == 2) || (*Bpp == 3) || (*Bpp == 4)) {
      return TRUE;
    }
  }

  return FALSE;
}

EFI_STATUS
EFIAPI
MsmPanelTextOutEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;
  UINT32      Base;
  UINT32      Width;
  UINT32      Height;
  UINT32      Stride;
  UINT32      Bpp;

  /*
   * The panel console can be switched off from the platform configuration:
   * it draws into memory the bootloader's display pipeline is scanning, which
   * is worth ruling out while chasing a memory-corruption bug.
   */
  if (!FixedPcdGetBool (PcdSpiPanelTextOut)) {
    DEBUG ((EFI_D_INFO | EFI_D_LOAD, "[panel] disabled by PcdSpiPanelTextOut\n"));
    return EFI_SUCCESS;
  }

  DEBUG ((
    EFI_D_INFO | EFI_D_LOAD,
    "\n[panel] looking for the framebuffer the bootloader left running\n"
    ));

  if (!FindLiveFramebuffer (&Base, &Width, &Height, &Stride, &Bpp)) {
    DEBUG ((
      EFI_D_ERROR,
      "[panel] no live MDP5 scanout found - the panel console is disabled\n"
      ));
    return EFI_SUCCESS;
  }

  mTextScale = FixedPcdGet32 (PcdPanelTextScale);
  if (mTextScale == 0) {
    mTextScale = 1;
  }

  mCon.Base    = (UINT8 *)(UINTN)Base;
  mCon.Width   = Width;
  mCon.Height  = Height;
  mCon.Stride  = Stride;
  mCon.Bpp     = Bpp;
  mCon.Cols    = Width / SCALED_CELL_W;
  mCon.Rows    = Height / SCALED_CELL_H;
  mCon.CursorX = 0;
  mCon.CursorY = 0;
  mCon.Fg      = mPalette[0x07];
  mCon.Bg      = mPalette[0x00];
  mCon.Dirty   = FALSE;

  DEBUG ((
    EFI_D_INFO | EFI_D_LOAD,
  "[panel] console %ux%u cells (scale %u) on a %ux%u, %u bytes/px buffer at 0x%08x\n",
    mCon.Cols,
    mCon.Rows,
  mTextScale,
    mCon.Width,
    mCon.Height,
    mCon.Bpp,
    (UINT32)(UINTN)mCon.Base
    ));

  /*
   * Nothing is painted until there is something to print. This used to draw a
   * white and a black rectangle here, to prove on the panel itself that the
   * buffer the pipeline scans is reachable - which stopped being a question a
   * long time ago, and left a white block sitting on the screen that an OS boot
   * menu then had to paint over. The bootloader's splash now survives the
   * firmware, with only our console text on top of it.
   */

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mPanelDevicePathFull,
                  &gEfiSimpleTextOutProtocolGuid,
                  &mPanelTextOut,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "[panel] could not install ConOut: %r\n", Status));
    return Status;
  }

  /*
   * Take ConOut over directly. ConSplitterDxe replaces gST->ConOut once it
   * aggregates this device, which is fine - it then includes the panel - but
   * until something binds it (see the boot manager's connect passes) the Shell
   * would otherwise print into ConSplitter's empty aggregate. The MSM8905 port
   * uses the same trick for its panel console.
   */
  gST->ConOut = &mPanelTextOut;
  gST->ConOut->OutputString (gST->ConOut, L"[panel] console ready\r\n");

  DEBUG ((EFI_D_INFO | EFI_D_LOAD, "[panel] text console installed\n"));

  return EFI_SUCCESS;
}
