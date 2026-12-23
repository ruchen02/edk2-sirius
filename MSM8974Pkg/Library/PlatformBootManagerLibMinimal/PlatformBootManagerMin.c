/** @file
  Minimal platform boot manager hooks for the MSM8974 port.

  The stock platform boot manager connects USB hubs/keyboards and touches
  hardware that is not ready yet, which blocks the boot before BDS reports
  anything. This instance does the bare minimum: it binds the consoles,
  connects storage, publishes a device tree if the boot medium carries one,
  tries the boot image on the volumes and finally starts the internal UEFI
  Shell.

  Copyright (c) 2026, the MSM8974 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/LKEnvLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Guid/ConsoleOutDevice.h>
#include <Guid/FileInfo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/Shell.h>
#include <Guid/Fdt.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>

/*
 * Minimal device path (VenHw + End) handed to LoadImage. Without a device path
 * the Shell cannot resolve its own image path and asserts during init.
 */
STATIC CONST UINT8  mShellDevicePath[] = {
  0x01, 0x04, 0x14, 0x00,                                   /* VenHw, len 20 */
  0x14, 0x9C, 0x2B, 0x5F, 0x3E, 0x7D, 0x61, 0x4A,
  0x9B, 0x8E, 0x2C, 0x4D, 0x5E, 0x6F, 0x7A, 0x81,
  0x7F, 0xFF, 0x04, 0x00                                    /* End */
};

/* Serial console instance, remembered so it can be bound explicitly. */
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mSerialTextOut;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL   *mSerialTextIn;

STATIC
VOID
BmPuts (
  IN CONST CHAR8  *Text
  )
{
  UINTN  Length;

  Length = 0;
  while (Text[Length] != 0) {
    Length++;
  }

  SerialPortWrite ((UINT8 *)Text, Length);
}

STATIC
VOID
BmHex (
  IN UINT64  Value
  )
{
  STATIC CONST CHAR8  Hex[] = "0123456789ABCDEF";
  CHAR8               Out[19];
  UINTN               Index;

  Out[0] = '0';
  Out[1] = 'x';
  for (Index = 0; Index < 16; Index++) {
    Out[2 + Index] = Hex[(Value >> ((15 - Index) * 4)) & 0xF];
  }
  Out[18] = 0;
  BmPuts (Out);
}

STATIC
EFI_STATUS
BmAttachShellDevicePath (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                 Status;
  EFI_HANDLE                 DeviceHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;

  DeviceHandle = NULL;
  Status       = gBS->InstallProtocolInterface (
                        &DeviceHandle,
                        &gEfiDevicePathProtocolGuid,
                        EFI_NATIVE_INTERFACE,
                        (VOID *)mShellDevicePath
                        );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->HandleProtocol (
                  ImageHandle,
                  &gEfiLoadedImageProtocolGuid,
                  (VOID **)&LoadedImage
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  LoadedImage->DeviceHandle = DeviceHandle;
  LoadedImage->FilePath     = (EFI_DEVICE_PATH_PROTOCOL *)mShellDevicePath;

  return EFI_SUCCESS;
}

/**
  Load an executable image straight out of the firmware volume and start it.

  Used for the internal UEFI Shell, which is a plain FFS file rather than a
  boot option, so EfiBootManagerRefreshAllBootOption never produces an entry
  for it.

  @retval EFI_SUCCESS  The image was located and started.
  @retval Others       The image could not be started.
**/
STATIC
EFI_STATUS
BmStartShellFromFv (
  VOID
  )
{
  VOID        *FileBuffer;
  UINTN       FileSize;
  EFI_HANDLE  ImageHandle;
  EFI_STATUS  Status;

  FileBuffer = NULL;
  FileSize   = 0;

  Status = GetSectionFromAnyFv (
             &gUefiShellFileGuid,
             EFI_SECTION_PE32,
             0,
             &FileBuffer,
             &FileSize
             );
  if (EFI_ERROR (Status)) {
    BmPuts ("[BmMinimal] Shell PE32 not found in FV\r\n");
    return Status;
  }

  BmPuts ("[BmMinimal] Shell image found, loading\r\n");

  ImageHandle = NULL;
  Status      = gBS->LoadImage (
                       FALSE,
                       gImageHandle,
                       NULL,
                       FileBuffer,
                       FileSize,
                       &ImageHandle
                       );
  if (EFI_ERROR (Status)) {
    BmPuts ("[BmMinimal] LoadImage failed\r\n");
    return Status;
  }

  BmAttachShellDevicePath (ImageHandle);

  BmPuts ("[BmMinimal] starting Shell\r\n");

  /*
   * Point ConOut/ConIn straight at the UART console driver.
   *
   * ConSplitterDxe aggregates the console devices behind gST->ConOut, but when
   * the internal Shell prints through that aggregate it produces no output.
   * MSM8974Pkg/Drivers/MsmUartConsoleDxe publishes a vendor device path, so it
   * can be picked out here and installed as the console directly.
   */
  {
    EFI_HANDLE  *OutHandles;
    UINTN       OutCount;
    UINTN       OutIndex;
    EFI_GUID    UartConsoleGuid = {
      0x2d6a1f83, 0x5b47, 0x4c0e, { 0x9a, 0x22, 0x71, 0x4d, 0x3e, 0x88, 0x1c, 0x52 }
    };

    OutHandles = NULL;
    OutCount   = 0;
    Status     = gBS->LocateHandleBuffer (
                        ByProtocol,
                        &gEfiSimpleTextOutProtocolGuid,
                        NULL,
                        &OutCount,
                        &OutHandles
                        );
    if (!EFI_ERROR (Status)) {
      for (OutIndex = 0; OutIndex < OutCount; OutIndex++) {
        EFI_DEVICE_PATH_PROTOCOL        *DevicePath;
        EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *TextOut;
        VENDOR_DEVICE_PATH              *Vendor;

        DevicePath = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (OutHandles[OutIndex], &gEfiDevicePathProtocolGuid, (VOID **)&DevicePath)) ||
            (DevicePath == NULL))
        {
          continue;
        }

        Vendor = (VENDOR_DEVICE_PATH *)DevicePath;
        if ((Vendor->Header.Type == MESSAGING_DEVICE_PATH) &&
            (Vendor->Header.SubType == MSG_VENDOR_DP) &&
            CompareGuid (&Vendor->Guid, &UartConsoleGuid))
        {
          TextOut = NULL;
          if (!EFI_ERROR (gBS->HandleProtocol (OutHandles[OutIndex], &gEfiSimpleTextOutProtocolGuid, (VOID **)&TextOut)) &&
              (TextOut != NULL))
          {
            gST->ConOut = TextOut;

            /* The same driver also provides Simple Text In. */
            if (!EFI_ERROR (gBS->HandleProtocol (OutHandles[OutIndex], &gEfiSimpleTextInProtocolGuid, (VOID **)&mSerialTextIn)) &&
                (mSerialTextIn != NULL))
            {
              gST->ConIn = mSerialTextIn;
            }

            /* The handle the Shell sees as the console input. */
            gST->ConsoleInHandle = OutHandles[OutIndex];
            break;
          }
        }
      }

      gBS->FreePool (OutHandles);
    }
  }

  Status = gBS->StartImage (ImageHandle, NULL, NULL);
  BmPuts ("[BmMinimal] Shell exited\r\n");

  return Status;
}

/**
  Remember the serial Simple Text Out instance without installing it as ConOut.

  gST->ConOut belongs to the driver's SPI panel TextOut; ConSplitterDxe steals
  it once it binds and the SPI driver takes it back from its auto-flush timer.
**/
STATIC
VOID
BmBindSerialConsole (
  VOID
  )
{
  EFI_HANDLE                      *Handles;
  UINTN                           Count;
  UINTN                           Index;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *TextOut;

  Handles = NULL;
  Count   = 0;

  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiConsoleOutDeviceGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    TextOut = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (
                          Handles[Index],
                          &gEfiSimpleTextOutProtocolGuid,
                          (VOID **)&TextOut
                          )) && (TextOut != NULL))
    {
      mSerialTextOut = TextOut;

      /* Grab the matching keyboard as well, so ConIn can be bound here once
       * instead of relying on a driver timer that may stop firing. */
      gBS->HandleProtocol (
             Handles[Index],
             &gEfiSimpleTextInProtocolGuid,
             (VOID **)&mSerialTextIn
             );
      break;
    }
  }

  if (Handles != NULL) {
    gBS->FreePool (Handles);
  }
}

/*
 * Pick up a device tree from the boot medium, if there is one.
 *
 * A mainline kernel needs a device tree matching its bindings, while the one
 * the bootloader staged is the vendor tree. Dropping the matching DTB next to
 * the kernel (as "\dtb" or "\EFI\BOOT\dtb") avoids reflashing the firmware
 * every time the tree changes.
 */
STATIC CONST CHAR16  *mDtbCandidates[] = {
  L"\\dtb",
  L"\\DTB",
  L"\\EFI\\BOOT\\dtb",
  L"\\EFI\\BOOT\\DTB",
  L"\\EFI\\BOOT\\BOOTARM.DTB",
  NULL
};

#define BM_FDT_MAGIC  0xD00DFEEDU

/**
  Validate a device tree and make a copy of it the UEFI FDT configuration table.

  The rules match FdtDxe's helper (kept local because a library cannot compile
  another driver's .c in): magic, a sane declared size, big-endian header.
**/
STATIC
BOOLEAN
BmPublishDtb (
  IN VOID   *Buffer,
  IN UINTN   Size
  )
{
  UINT32  Magic;
  UINT32  TotalSize;
  VOID    *Copy;

  if ((Buffer == NULL) || (Size < 8)) {
    return FALSE;
  }

  Magic     = SwapBytes32 (*(UINT32 *)Buffer);
  TotalSize = SwapBytes32 (*(UINT32 *)((UINT8 *)Buffer + 4));
  if ((Magic != BM_FDT_MAGIC) || (TotalSize < 0x100) || ((UINTN)TotalSize > Size)) {
    return FALSE;
  }

  Copy = AllocateCopyPool (TotalSize, Buffer);
  if (Copy == NULL) {
    return FALSE;
  }

  /* Installing the same GUID again replaces the FDT table FdtDxe published. */
  if (EFI_ERROR (gBS->InstallConfigurationTable (&gFdtTableGuid, Copy))) {
    FreePool (Copy);
    return FALSE;
  }

  return TRUE;
}

/**
  Look for a device tree on any file system volume and publish it.

  @retval TRUE   A device tree from the boot medium is now the FDT table.
  @retval FALSE  None was found (FdtDxe's copy stays in place).
**/
STATIC
BOOLEAN
BmInstallDtbFromAnyVolume (
  VOID
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  UINTN                            Candidate;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINTN                            Size;
  VOID                             *Buffer;
  EFI_STATUS                       Status;
  BOOLEAN                          Installed;

  Installed = FALSE;
  Handles   = NULL;
  Count     = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiSimpleFileSystemProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return FALSE;
  }

  for (Index = 0; (Index < Count) && !Installed; Index++) {
    Root = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (
                         Handles[Index],
                         &gEfiSimpleFileSystemProtocolGuid,
                         (VOID **)&FileSystem
                         )) ||
        EFI_ERROR (FileSystem->OpenVolume (FileSystem, &Root)))
    {
      continue;
    }

    for (Candidate = 0; mDtbCandidates[Candidate] != NULL; Candidate++) {
      File = NULL;
      if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)mDtbCandidates[Candidate],
                                 EFI_FILE_MODE_READ, 0)))
      {
        continue;
      }

      /* Device trees in use are well under 1 MB; the header's size has the
       * final say. */
      Size   = 0x00100000;
      Buffer = AllocatePool (Size);
      if (Buffer == NULL) {
        File->Close (File);
        break;
      }

      Status = File->Read (File, &Size, Buffer);
      File->Close (File);

      if (!EFI_ERROR (Status) && BmPublishDtb (Buffer, Size)) {
        BmPuts ("[BmMinimal] device tree from volume ");
        BmHex (Index);
        BmPuts (" (");
        BmHex (Size);
        BmPuts (" bytes)\r\n");
        Installed = TRUE;
      }

      FreePool (Buffer);
      if (Installed) {
        break;
      }
    }

    Root->Close (Root);
  }

  gBS->FreePool (Handles);
  return Installed;
}

STATIC
VOID
BmConnectBlockDevices (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;
  EFI_STATUS  Status;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiBlockIoProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    Status = gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    if (EFI_ERROR (Status)) {
      BmPuts ("[BmMinimal] connect status ");
      BmHex (Status);
      BmPuts ("\r\n");
    }
  }

  gBS->FreePool (Handles);
}

/*
 * Load an EFI application from an open file.
 *
 * The image is read into memory and loaded without a device path: loading it
 * straight from the file path makes DxeCore run the image-authentication path
 * check, which rejects anything on the SD card with EFI_SECURITY_VIOLATION.
 * The real file device path is attached to the loaded image afterwards so the
 * application can still locate its own configuration next to itself.
 */
STATIC
EFI_STATUS
BmLoadImageFromFile (
  IN  EFI_HANDLE         VolumeHandle,
  IN  EFI_FILE_PROTOCOL  *File,
  IN  CHAR16             *FilePath,
  OUT EFI_HANDLE         *ImageHandle
  )
{
  EFI_STATUS                 Status;
  UINTN                      InfoSize;
  UINTN                      FileSize;
  EFI_FILE_INFO              *Info;
  VOID                       *Buffer;
  EFI_DEVICE_PATH_PROTOCOL   *DevicePath;
  EFI_HANDLE                 DeviceHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;

  *ImageHandle = NULL;

  InfoSize = 0;
  Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return EFI_LOAD_ERROR;
  }

  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) {
    FreePool (Info);
    return Status;
  }

  FileSize = (UINTN)Info->FileSize;
  FreePool (Info);

  if ((FileSize == 0) || (FileSize > (16 * 1024 * 1024))) {
    return EFI_LOAD_ERROR;
  }

  Buffer = AllocatePool (FileSize);
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->Read (File, &FileSize, Buffer);
  if (EFI_ERROR (Status)) {
    FreePool (Buffer);
    return Status;
  }

  Status = gBS->LoadImage (FALSE, gImageHandle, NULL, Buffer, FileSize, ImageHandle);
  FreePool (Buffer);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DevicePath = FileDevicePath (VolumeHandle, FilePath);
  if (DevicePath != NULL) {
    DeviceHandle = NULL;
    if (!EFI_ERROR (gBS->InstallProtocolInterface (
                           &DeviceHandle,
                           &gEfiDevicePathProtocolGuid,
                           EFI_NATIVE_INTERFACE,
                           DevicePath
                           )))
    {
      if (!EFI_ERROR (gBS->HandleProtocol (
                             *ImageHandle,
                             &gEfiLoadedImageProtocolGuid,
                             (VOID **)&LoadedImage
                             )))
      {
        LoadedImage->DeviceHandle = DeviceHandle;
        LoadedImage->FilePath     = DevicePath;
      }
    } else {
      FreePool (DevicePath);
    }
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
BmBootFileFromAnyVolume (
  IN CHAR16  *FilePath
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  UINTN                            Candidate;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_HANDLE                       ImageHandle;
  EFI_STATUS                       Status;

  /*
   * The file may not be exactly where the spec puts it: people copy a whole
   * folder, or drop the loader at the root. Try the common spellings.
   */
  STATIC CONST CHAR16  *Candidates[] = {
    L"\\EFI\\BOOT\\BOOTARM.EFI",
    L"\\efi\\boot\\bootarm.efi",
    L"\\grubarm.efi",
    L"\\BOOTARM.EFI",
    L"\\tfcard\\EFI\\BOOT\\BOOTARM.EFI",
    NULL
  };

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiSimpleFileSystemProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    BmPuts ("[BmMinimal] no file systems for autoboot\r\n");
    return EFI_NOT_FOUND;
  }

  Status = EFI_NOT_FOUND;

  for (Index = 0; Index < Count; Index++) {
    Root = NULL;

    if (EFI_ERROR (gBS->HandleProtocol (
                         Handles[Index],
                         &gEfiSimpleFileSystemProtocolGuid,
                         (VOID **)&FileSystem
                         )))
    {
      continue;
    }

    if (EFI_ERROR (FileSystem->OpenVolume (FileSystem, &Root))) {
      BmPuts ("[BmMinimal] volume ");
      BmHex (Index);
      BmPuts (": OpenVolume failed\r\n");
      continue;
    }

    for (Candidate = 0; Candidates[Candidate] != NULL; Candidate++) {
      File = NULL;
      if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Candidates[Candidate],
                                 EFI_FILE_MODE_READ, 0)))
      {
        continue;
      }

      BmPuts ("[BmMinimal] found autoboot image on volume ");
      BmHex (Index);
      BmPuts ("\r\n");

      Status = BmLoadImageFromFile (
                 Handles[Index],
                 File,
                 (CHAR16 *)Candidates[Candidate],
                 &ImageHandle
                 );
      File->Close (File);

      if (EFI_ERROR (Status)) {
        BmPuts ("[BmMinimal] autoboot LoadImage failed ");
        BmHex (Status);
        BmPuts ("\r\n");
        continue;
      }

      Root->Close (Root);
      BmPuts ("[BmMinimal] starting autoboot image\r\n");
      Status = gBS->StartImage (ImageHandle, NULL, NULL);
      BmPuts ("[BmMinimal] autoboot image returned ");
      BmHex (Status);
      BmPuts ("\r\n");
      gBS->FreePool (Handles);
      return Status;
    }

    BmPuts ("[BmMinimal] volume ");
    BmHex (Index);
    BmPuts (": no BOOTARM.EFI (tried \\EFI\\BOOT, \\grubarm.efi, \\tfcard\\EFI\\BOOT)\r\n");
    Root->Close (Root);
  }

  gBS->FreePool (Handles);
  return Status;
}

STATIC
VOID
BmLaunchShell (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  EFI_BOOT_MANAGER_LOAD_OPTION  *Choice;
  UINTN                         Count;
  UINTN                         Index;

  /*
   * BDS would normally drive the boot order, but the default flow never gets to
   * launch anything on this platform, so look for an explicit Shell boot option
   * and otherwise start the Shell straight from the firmware volume.
   */
  EfiBootManagerRefreshAllBootOption ();

  Count   = 0;
  Options = NULL;
  Choice  = NULL;
  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);

  for (Index = 0; Index < Count; Index++) {
    if ((Options[Index].Description != NULL) &&
        (StrStr (Options[Index].Description, L"Shell") != NULL))
    {
      Choice = &Options[Index];
      break;
    }
  }

  if (Choice != NULL) {
    BmPuts ("[BmMinimal] booting Shell from boot option\r\n");
    EfiBootManagerBoot (Choice);
    BmPuts ("[BmMinimal] boot option returned\r\n");
  } else {
    BmPuts ("[BmMinimal] no boot option; loading Shell from FV\r\n");
    BmStartShellFromFv ();
  }

  EfiBootManagerFreeLoadOptions (Options, Count);
}

/**
  Do platform specific init before the console is connected.
**/
VOID
EFIAPI
PlatformBootManagerBeforeConsole (
  VOID
  )
{
  BmPuts ("[BmMinimal] BeforeConsole\r\n");

  /*
   * Make sure nothing can arm a firmware/hardware watchdog.
   */
  if (!EFI_ERROR (gBS->SetWatchdogTimer (0, 0, 0, NULL))) {
    BmPuts ("[BmMinimal] watchdog disabled\r\n");
  }
}

/**
  Do platform specific init after the console is connected.
**/
VOID
EFIAPI
PlatformBootManagerAfterConsole (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;
  UINTN       Pass;

  BmPuts ("[BmMinimal] AfterConsole\r\n");

  /*
   * Console devices whose drivers were dispatched after ConPlatformDxe and
   * ConSplitterDxe ran are not bound automatically, and the two bind in
   * sequence rather than in one go:
   *
   *   - ConPlatformDxe binds first (device path + SimpleTextOut), adds the
   *     device path to the ConOut variable and installs
   *     gEfiConsoleOutDeviceGuid on the handle;
   *   - ConSplitterDxe only binds when that GUID is present, and a single
   *     ConnectController() stops at the first driver that succeeds.
   *
   * So each handle gets a few passes.
   */
  for (Pass = 0; Pass < 3; Pass++) {
    Handles = NULL;
    Count   = 0;
    Status  = gBS->LocateHandleBuffer (
                     ByProtocol,
                     &gEfiSimpleTextOutProtocolGuid,
                     NULL,
                     &Count,
                     &Handles
                     );
    if (EFI_ERROR (Status)) {
      break;
    }

    for (Index = 0; Index < Count; Index++) {
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    }

    gBS->FreePool (Handles);
  }

  Handles = NULL;
  Count   = 0;
  Status  = gBS->LocateHandleBuffer (
                   ByProtocol,
                   &gEfiSimpleTextInProtocolGuid,
                   NULL,
                   &Count,
                   &Handles
                   );
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    }

    gBS->FreePool (Handles);
  }

  BmBindSerialConsole ();

  /*
   * ConSplitterDxe may have replaced gST->ConOut after every driver installed
   * its own instance. When the SPI panel console is disabled the UART copy is
   * the only one that can render, so bind it explicitly instead of leaving
   * ConOut pointing at whatever the splitter happened to produce.
   */
  if (!FixedPcdGetBool (PcdSpiPanelTextOut) && (mSerialTextOut != NULL)) {
    gST->ConOut = mSerialTextOut;
    gST->StdErr = mSerialTextOut;
    if (mSerialTextIn != NULL) {
      gST->ConIn = mSerialTextIn;
    }
  }

  BmConnectBlockDevices ();
  BmPuts ("[BmMinimal] storage connected\r\n");

  /*
   * Device tree first: a Linux EFI stub picks it up from the UEFI configuration
   * table, and one dropped on the boot medium (paired with a mainline kernel)
   * takes precedence over the vendor tree the bootloader staged.
   */
  if (BmInstallDtbFromAnyVolume ()) {
    BmPuts ("[BmMinimal] FDT taken from the boot volume\r\n");
  }

  /* Prefer the TF card's /EFI/BOOT/BOOTARM.EFI over the Shell. */
  if (FixedPcdGetBool (PcdAutobootGrub)) {
    BmPuts ("[BmMinimal] looking for a boot image on the volumes\r\n");
    BmBootFileFromAnyVolume (L"\\EFI\\BOOT\\BOOTARM.EFI");
  } else {
    BmPuts ("[BmMinimal] autoboot disabled by PCD\r\n");
  }

  BmPuts ("[BmMinimal] launching Shell\r\n");
  BmLaunchShell ();
}

/**
  Callback that is invoked when a boot option times out.

  @param  TimeoutRemain  Remaining timeout in seconds.
**/
VOID
EFIAPI
PlatformBootManagerWaitCallback (
  IN UINT16  TimeoutRemain
  )
{
}

/**
  Called when no boot option could be booted.
**/
VOID
EFIAPI
PlatformBootManagerUnableToBoot (
  VOID
  )
{
  BmPuts ("[BmMinimal] UnableToBoot\r\n");
  BmLaunchShell ();
  CpuDeadLoop ();
}