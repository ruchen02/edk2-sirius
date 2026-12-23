/** @file
  A Graphics Output Protocol over the display pipeline the bootloader left
  running.

  Why this exists: the firmware's own console (MsmPanelTextOutDxe) only ever
  needed to *print*, so it draws text straight into the live MDP5 buffer and
  publishes a SimpleTextOut. An OS boot loader needs more than that - it wants
  EFI_GRAPHICS_OUTPUT_PROTOCOL to draw its boot menu, and a platform without one
  is what Windows' bootmgfw stalls on. This publishes that protocol over the same
  buffer.

  Like the panel console, it does not touch the hardware: LK brought MDSS/MDP5
  and the DSI panel up for the splash and keeps scanning it, and both drivers
  only *read* the pipe's registers to find out what is being scanned out. That
  is deliberate - this firmware has no DSI/MDP5 bring-up of its own, and the
  pipeline that is already running is the one thing guaranteed to work.

  The mode is described honestly, from the pipe's own registers: whatever the
  bootloader programmed (24 bpp packed BGR on this device, described as a pixel
  bit mask, or 32 bpp as blue/green/red/reserved). If an OS wants a different
  pixel format, the MDP5 pipe has to be reprogrammed, which is a separate job.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Platform/iomap.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>

/* MDP5 (MDSS) registers, from CAF's mdss_mdp_hwio.h. */
#define MDP5_SSPP_SRC_SIZE      0x000
#define MDP5_SSPP_SRC_YSTRIDE0  0x024
#define MDP5_SSPP_SRC_FORMAT    0x030
#define MDP5_SSPP_CURRENT_SRC0  0x0A4

/* MDSS_MDP_SSPP_VIG0..2, RGB0..2, DMA0..1 (this device's pipe offsets). */
typedef struct {
  CONST CHAR8  *Name;
  UINT32        Offset;
} MDP5_PIPE;

STATIC CONST MDP5_PIPE  mPipes[] = {
  { "VIG0", 0x1200 }, { "VIG1", 0x1600 }, { "VIG2", 0x1A00 },
  { "RGB0", 0x1E00 }, { "RGB1", 0x2200 }, { "RGB2", 0x2600 },
  { "DMA0", 0x2A00 }, { "DMA1", 0x2E00 },
};

typedef struct {
  UINTN                                 Signature;
  EFI_HANDLE                            Handle;
  EFI_GRAPHICS_OUTPUT_PROTOCOL          Gop;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE     Mode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  Info;
} MSM_GOP_PRIVATE;

#define MSM_GOP_SIGNATURE  SIGNATURE_32 ('M', 'S', 'G', 'O')

/*
 * bootmgfw's ConsoleEfiGraphicalOpenProtocol() only accepts GOP handles that
 * also carry a device path (it calls HandleProtocol(DevicePath) on every GOP
 * handle and skips the ones without it). A minimal Vendor -> End path is
 * enough, the same one MsmPanelTextOutDxe uses for its console handle.
 */
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} MSM_GOP_DEVICE_PATH;

STATIC CONST MSM_GOP_DEVICE_PATH  mGopDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) }
    },
    { 0x9c1d5b35, 0x2f4a, 0x4e77, { 0x8b, 0x31, 0x6d, 0x2c, 0x7a, 0x9e, 0x54, 0x11 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

/* The live framebuffer, as the pipe describes it. */
STATIC UINT8   *mFrameBuffer;
STATIC UINT32   mWidth;
STATIC UINT32   mHeight;
STATIC UINT32   mStride;   /* bytes per row */
STATIC UINT32   mBpp;      /* bytes per pixel */

/*
 * Call counters. Not decoration: an OS boot loader that reaches this protocol
 * is a boot loader that has got past its own initialisation, and when one is
 * suspected of stalling the difference between "queried the modes", "set the
 * mode", "is blitting" and "never called us" is the whole diagnosis.
 */
STATIC UINT32  mQueryModeCalls;
STATIC UINT32  mSetModeCalls;
STATIC UINT32  mBltCalls;

/**
  Find the framebuffer the running MDP5 pipeline is scanning out. The same
  read-only probe MsmPanelTextOutDxe does, and it gives up unless the geometry
  is sane.
**/
STATIC
BOOLEAN
MsmGopFindLivePipe (
  VOID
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

    mFrameBuffer = (UINT8 *)(UINTN)Cur0;
    mWidth       = SrcSize & 0xFFFF;
    mHeight      = SrcSize >> 16;
    mStride      = MmioRead32 (PipeBase + MDP5_SSPP_SRC_YSTRIDE0);
    mBpp         = 0;

    if ((mWidth != 0) && ((mStride % mWidth) == 0)) {
      mBpp = mStride / mWidth;
    }

    DEBUG ((
      DEBUG_ERROR,
      "[gop] live pipe %a: base=0x%08x %ux%u stride=%u (%u bytes/px) fmt=0x%08x\n",
      mPipes[Index].Name,
      Cur0,
      mWidth,
      mHeight,
      mStride,
      mBpp,
      MmioRead32 (PipeBase + MDP5_SSPP_SRC_FORMAT)
      ));

    if ((mBpp == 2) || (mBpp == 3) || (mBpp == 4)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
MsmGopWritePixel (
  IN UINT32                          X,
  IN UINT32                          Y,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Pixel
  )
{
  UINT8  *Address;

  Address = mFrameBuffer + (UINTN)Y * mStride + (UINTN)X * mBpp;

  switch (mBpp) {
    case 2:
      *(volatile UINT16 *)Address = (UINT16)(
                                      (((UINT32)Pixel->Red & 0xF8) << 8) |
                                      (((UINT32)Pixel->Green & 0xFC) << 3) |
                                      ((UINT32)Pixel->Blue >> 3)
                                      );
      break;

    case 3:
      Address[0] = Pixel->Blue;
      Address[1] = Pixel->Green;
      Address[2] = Pixel->Red;
      break;

    default:
      *(volatile UINT32 *)Address = ((UINT32)Pixel->Reserved << 24) |
                                    ((UINT32)Pixel->Red << 16) |
                                    ((UINT32)Pixel->Green << 8) |
                                    (UINT32)Pixel->Blue;
      break;
  }
}

STATIC
VOID
MsmGopReadPixel (
  IN  UINT32                          X,
  IN  UINT32                          Y,
  OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Pixel
  )
{
  UINT8   *Address;
  UINT16  Value16;
  UINT32  Value32;

  Address = mFrameBuffer + (UINTN)Y * mStride + (UINTN)X * mBpp;

  switch (mBpp) {
    case 2:
      Value16         = *(volatile UINT16 *)Address;
      Pixel->Red      = (UINT8)(((Value16 >> 11) & 0x1F) << 3);
      Pixel->Green    = (UINT8)(((Value16 >> 5) & 0x3F) << 2);
      Pixel->Blue     = (UINT8)((Value16 & 0x1F) << 3);
      Pixel->Reserved = 0;
      break;

    case 3:
      Pixel->Blue     = Address[0];
      Pixel->Green    = Address[1];
      Pixel->Red      = Address[2];
      Pixel->Reserved = 0;
      break;

    default:
      Value32         = *(volatile UINT32 *)Address;
      Pixel->Blue     = (UINT8)Value32;
      Pixel->Green    = (UINT8)(Value32 >> 8);
      Pixel->Red      = (UINT8)(Value32 >> 16);
      Pixel->Reserved = (UINT8)(Value32 >> 24);
      break;
  }
}

STATIC
EFI_STATUS
EFIAPI
MsmGopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  MSM_GOP_PRIVATE  *Private;

  Private = CR (This, MSM_GOP_PRIVATE, Gop, MSM_GOP_SIGNATURE);

  if (ModeNumber >= This->Mode->MaxMode) {
    return EFI_INVALID_PARAMETER;
  }

  *Info = AllocateCopyPool (sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION), &Private->Info);
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *SizeOfInfo = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  mQueryModeCalls++;
  if (mQueryModeCalls <= 4) {
    DEBUG ((DEBUG_ERROR, "[gop] QueryMode(%u) #%u\n", ModeNumber, mQueryModeCalls));
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MsmGopSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black;
  UINT32                         X;
  UINT32                         Y;

  if (ModeNumber >= This->Mode->MaxMode) {
    return EFI_UNSUPPORTED;
  }

  /*
   * There is one mode and the pipeline is already scanning it, so the only
   * thing to do is start from a clean screen: the bootloader's splash and the
   * firmware's own console messages should not be left behind under an OS boot
   * menu.
   */
  mSetModeCalls++;
  DEBUG ((DEBUG_ERROR, "[gop] SetMode(%u) #%u: clearing the screen\n", ModeNumber, mSetModeCalls));

  Black.Blue = Black.Green = Black.Red = Black.Reserved = 0;
  for (Y = 0; Y < mHeight; Y++) {
    for (X = 0; X < mWidth; X++) {
      MsmGopWritePixel (X, Y, &Black);
    }
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MsmGopBlt (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer, OPTIONAL
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN UINTN                              SourceX,
  IN UINTN                              SourceY,
  IN UINTN                              DestinationX,
  IN UINTN                              DestinationY,
  IN UINTN                              Width,
  IN UINTN                              Height,
  IN UINTN                              Delta OPTIONAL
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Pixel;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buffer;
  UINT8                          *Row;
  UINTN                          BufferStride;
  UINTN                          X;
  UINTN                          Y;

  if ((Width == 0) || (Height == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  mBltCalls++;
  if (mBltCalls <= 8) {
    DEBUG ((
      DEBUG_ERROR,
      "[gop] Blt #%u op=%u (%u,%u)->(%u,%u) %ux%u delta=%u\n",
      mBltCalls,
      BltOperation,
      SourceX,
      SourceY,
      DestinationX,
      DestinationY,
      Width,
      Height,
      Delta
      ));
  }

  switch (BltOperation) {
    case EfiBltVideoFill:
      if (BltBuffer == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      if ((DestinationX + Width > mWidth) || (DestinationY + Height > mHeight)) {
        return EFI_INVALID_PARAMETER;
      }

      for (Y = 0; Y < Height; Y++) {
        for (X = 0; X < Width; X++) {
          MsmGopWritePixel ((UINT32)(DestinationX + X), (UINT32)(DestinationY + Y), BltBuffer);
        }
      }

      return EFI_SUCCESS;

    case EfiBltVideoToBltBuffer:
      if (BltBuffer == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      if ((SourceX + Width > mWidth) || (SourceY + Height > mHeight)) {
        return EFI_INVALID_PARAMETER;
      }

      BufferStride = (Delta != 0) ? Delta : Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
      Row          = (UINT8 *)BltBuffer
                   + DestinationY * BufferStride
                   + DestinationX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);

      for (Y = 0; Y < Height; Y++) {
        Buffer = (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)Row;
        for (X = 0; X < Width; X++) {
          MsmGopReadPixel ((UINT32)(SourceX + X), (UINT32)(SourceY + Y), &Buffer[X]);
        }

        Row += BufferStride;
      }

      return EFI_SUCCESS;

    case EfiBltBufferToVideo:
      if (BltBuffer == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      if ((DestinationX + Width > mWidth) || (DestinationY + Height > mHeight)) {
        return EFI_INVALID_PARAMETER;
      }

      BufferStride = (Delta != 0) ? Delta : Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
      Row          = (UINT8 *)BltBuffer
                   + SourceY * BufferStride
                   + SourceX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);

      for (Y = 0; Y < Height; Y++) {
        Buffer = (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)Row;
        for (X = 0; X < Width; X++) {
          MsmGopWritePixel ((UINT32)(DestinationX + X), (UINT32)(DestinationY + Y), &Buffer[X]);
        }

        Row += BufferStride;
      }

      return EFI_SUCCESS;

    case EfiBltVideoToVideo:
      if ((SourceX + Width > mWidth) || (SourceY + Height > mHeight) ||
          (DestinationX + Width > mWidth) || (DestinationY + Height > mHeight))
      {
        return EFI_INVALID_PARAMETER;
      }

      /*
       * Both sides are the same buffer, so the rows are walked in whichever
       * direction does not overwrite source pixels that are still to be read.
       */
      if ((DestinationY > SourceY) || ((DestinationY == SourceY) && (DestinationX > SourceX))) {
        for (Y = Height; Y > 0; Y--) {
          for (X = Width; X > 0; X--) {
            MsmGopReadPixel ((UINT32)(SourceX + X - 1), (UINT32)(SourceY + Y - 1), &Pixel);
            MsmGopWritePixel ((UINT32)(DestinationX + X - 1), (UINT32)(DestinationY + Y - 1), &Pixel);
          }
        }
      } else {
        for (Y = 0; Y < Height; Y++) {
          for (X = 0; X < Width; X++) {
            MsmGopReadPixel ((UINT32)(SourceX + X), (UINT32)(SourceY + Y), &Pixel);
            MsmGopWritePixel ((UINT32)(DestinationX + X), (UINT32)(DestinationY + Y), &Pixel);
          }
        }
      }

      return EFI_SUCCESS;

    default:
      return EFI_INVALID_PARAMETER;
  }
}

EFI_STATUS
EFIAPI
MsmGopEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  MSM_GOP_PRIVATE  *Private;
  EFI_STATUS       Status;

  if (!MsmGopFindLivePipe ()) {
    DEBUG ((DEBUG_ERROR, "[gop] no live MDP5 pipe: no graphics for the OS\n"));
    return EFI_SUCCESS;
  }

  Private = AllocateZeroPool (sizeof (MSM_GOP_PRIVATE));
  if (Private == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Private->Signature     = MSM_GOP_SIGNATURE;
  Private->Gop.QueryMode = MsmGopQueryMode;
  Private->Gop.SetMode   = MsmGopSetMode;
  Private->Gop.Blt       = MsmGopBlt;

  Private->Info.Version              = 0;
  Private->Info.HorizontalResolution = mWidth;
  Private->Info.VerticalResolution   = mHeight;
  Private->Info.PixelsPerScanLine    = mStride / mBpp;

  if (mBpp == 4) {
    /* Byte order in memory is B, G, R, X - the format LK programs. */
    Private->Info.PixelFormat = PixelBlueGreenRedReserved8BitPerColor;
  } else {
    /*
     * 24 bpp packed (and 16 bpp RGB565) have no named format in the
     * specification, so they are described with a bit mask. BitsPerPixel stays
     * 24 (or 16): the pixel is three (or two) bytes, not a word with a
     * reserved byte, and that is also what the Blt above writes.
     */
    Private->Info.PixelFormat = PixelBitMask;
    if (mBpp == 3) {
      Private->Info.PixelInformation.RedMask   = 0x00FF0000;
      Private->Info.PixelInformation.GreenMask = 0x0000FF00;
      Private->Info.PixelInformation.BlueMask  = 0x000000FF;
    } else {
      Private->Info.PixelInformation.RedMask   = 0x0000F800;
      Private->Info.PixelInformation.GreenMask = 0x000007E0;
      Private->Info.PixelInformation.BlueMask  = 0x0000001F;
    }

    Private->Info.PixelInformation.ReservedMask = 0;
  }

  Private->Mode.MaxMode         = 1;
  Private->Mode.Mode            = 0;
  Private->Mode.Info            = &Private->Info;
  Private->Mode.SizeOfInfo      = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  Private->Mode.FrameBufferBase = (EFI_PHYSICAL_ADDRESS)(UINTN)mFrameBuffer;
  Private->Mode.FrameBufferSize = mStride * mHeight;
  Private->Gop.Mode             = &Private->Mode;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Private->Handle,
                  &gEfiDevicePathProtocolGuid,
                  (VOID *)&mGopDevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &Private->Gop,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    FreePool (Private);
    return Status;
  }

  DEBUG ((
    DEBUG_ERROR,
    "[gop] published %ux%u, %u bytes/px, pixel format %u, framebuffer 0x%08x (%u bytes)\n",
    mWidth,
    mHeight,
    mBpp,
    Private->Info.PixelFormat,
    (UINT32)(UINTN)mFrameBuffer,
    Private->Mode.FrameBufferSize
    ));

  return EFI_SUCCESS;
}
