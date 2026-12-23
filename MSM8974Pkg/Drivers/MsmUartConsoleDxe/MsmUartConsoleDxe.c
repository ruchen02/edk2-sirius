/** @file
  UART console for MSM8974: Simple Text Out and Simple Text In over the same
  serial port the firmware debug output uses.

  Why not TerminalDxe: on this platform EDK2's TerminalDxe binds to the serial
  device and reports a usable 80x25 mode, but its OutputString prints nothing -
  not even when called directly on the device, while
  EFI_SERIAL_IO_PROTOCOL.Write on the same handle works (the boot manager's
  probe prints "[BmMinimal] via EFI_SERIAL_IO_PROTOCOL" on the wire next to a
  silently successful TerminalDxe write). The MSM8905 port hit the same wall
  ("TerminalDxe hangs while loading on this platform") and replaced it with its
  own console driver, which is what this is.

  Output is forwarded to SerialPortLib as-is (escape sequences included), so the
  shell can use them and a normal terminal renders them. Input maps the bytes a
  shell needs: carriage return, backspace/delete, tab and the common CSI arrow
  keys.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#define CONSOLE_COLS  80
#define CONSOLE_ROWS  25

STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE  mMode = {
  1, 0, 0x07, 0, 0, TRUE
};

/*
 * RX test mode (PcdUartRxTest): a periodic timer drains the UART and prints
 * every byte it receives, and the normal console input path is disabled so it
 * cannot steal bytes from the detector.
 */
STATIC BOOLEAN    mRxDetectorActive = FALSE;
STATIC EFI_EVENT  mRxTimer;

#define RX_DETECTOR_POLL_100NS  (10U * 1000U * 10U) /* 10 ms */

/**
  Write a string to the UART, expanding LF to CRLF so a bare line feed still
  returns the cursor to column 0 on a plain terminal.
**/
STATIC
VOID
UartWrite (
  IN CONST CHAR16  *String
  )
{
  UINT8  Buffer[128];
  UINTN  Count;

  while ((String != NULL) && (*String != 0)) {
    Count = 0;
    while ((*String != 0) && (Count < sizeof (Buffer) - 2)) {
      if (*String == L'\n') {
        Buffer[Count++] = '\r';
      }

      Buffer[Count++] = (UINT8)(*String & 0xFF);
      String++;
    }

    SerialPortWrite (Buffer, Count);
  }
}

STATIC
VOID
UartRxDetectorLogByte (
  IN UINT8  Byte
  )
{
  STATIC CONST CHAR8  HexDigits[] = "0123456789ABCDEF";
  CHAR8               Line[24];
  UINTN               Count;

  Count = 0;
  Line[Count++] = '[';
  Line[Count++] = 'r';
  Line[Count++] = 'x';
  Line[Count++] = ']';
  Line[Count++] = ' ';
  Line[Count++] = '0';
  Line[Count++] = 'x';
  Line[Count++] = HexDigits[(Byte >> 4) & 0x0F];
  Line[Count++] = HexDigits[Byte & 0x0F];
  if ((Byte >= 0x20) && (Byte < 0x7F)) {
    Line[Count++] = ' ';
    Line[Count++] = '\'';
    Line[Count++] = (CHAR8)Byte;
    Line[Count++] = '\'';
  }

  Line[Count++] = '\r';
  Line[Count++] = '\n';
  SerialPortWrite ((UINT8 *)Line, Count);
}

STATIC
VOID
EFIAPI
UartRxDetectorTick (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8  Byte;
  UINTN  Drained;

  Drained = 0;
  while ((Drained < 64) && SerialPortPoll ()) {
    if (SerialPortRead (&Byte, 1) != 1) {
      break;
    }

    UartRxDetectorLogByte (Byte);
    Drained++;
  }
}

STATIC
EFI_STATUS
EFIAPI
UartReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  UartWrite (String);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartQueryMode (
  IN  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN  UINTN                            ModeNumber,
  OUT UINTN                            *Columns,
  OUT UINTN                            *Rows
  )
{
  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }

  *Columns = CONSOLE_COLS;
  *Rows    = CONSOLE_ROWS;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  return (ModeNumber == 0) ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
UartSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  mMode.Attribute = (INT32)(Attribute & 0x7F);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  /* ANSI: clear screen, cursor home. */
  UartWrite (L"\x1b[2J\x1b[H");
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  CHAR16  Escape[32];
  UINTN   Index;
  UINTN   Row1;
  UINTN   Col1;

  if ((Column >= CONSOLE_COLS) || (Row >= CONSOLE_ROWS)) {
    return EFI_UNSUPPORTED;
  }

  mMode.CursorColumn = (INT32)Column;
  mMode.CursorRow    = (INT32)Row;

  /* "\x1b[<row+1>;<col+1>H" */
  Row1 = Row + 1;
  Col1 = Column + 1;

  Index = 0;
  Escape[Index++] = L'\x1b';
  Escape[Index++] = L'[';
  if (Row1 >= 10) {
    Escape[Index++] = (CHAR16)(L'0' + (Row1 / 10) % 10);
  }

  Escape[Index++] = (CHAR16)(L'0' + Row1 % 10);
  Escape[Index++] = L';';
  if (Col1 >= 10) {
    Escape[Index++] = (CHAR16)(L'0' + (Col1 / 10) % 10);
  }

  Escape[Index++] = (CHAR16)(L'0' + Col1 % 10);
  Escape[Index++] = L'H';
  Escape[Index]   = 0;

  UartWrite (Escape);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  mMode.CursorVisible = Visible;
  return EFI_SUCCESS;
}

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mTextOut = {
  UartReset,
  UartOutputString,
  UartTestString,
  UartQueryMode,
  UartSetMode,
  UartSetAttribute,
  UartClearScreen,
  UartSetCursorPosition,
  UartEnableCursor,
  &mMode
};

/*
 * Input
 */

/*
 * Key notifications.
 *
 * The Shell installs its Ctrl-C/Ctrl-S handlers through RegisterKeyNotify and
 * treats a failure as fatal for its interactive loop: InernalEfiShellStartMonitor()
 * returns that status, and UefiMain then skips the prompt loop and exits with
 * it - which is exactly the "Image at ... start failed: Unsupported" this port
 * showed while the Shell's banner and map output looked perfectly fine. So a
 * functional Simple Text Input Ex is not optional for a console the Shell runs
 * on.
 */
#define MAX_KEY_NOTIFICATIONS  16

typedef struct {
  EFI_KEY_DATA              KeyData;
  EFI_KEY_NOTIFY_FUNCTION   Function;
  BOOLEAN                   InUse;
} KEY_NOTIFICATION;

STATIC KEY_NOTIFICATION  mKeyNotifications[MAX_KEY_NOTIFICATIONS];

/**
  Two registrations are the same key when the key *and* its shift state match:
  the Shell registers Ctrl-C for the left and for the right control key
  separately, and answering the second one with EFI_ALREADY_STARTED makes it
  abandon its interactive loop.
**/
STATIC
BOOLEAN
SameKey (
  IN EFI_KEY_DATA  *A,
  IN EFI_KEY_DATA  *B
  )
{
  return (BOOLEAN)((A->Key.UnicodeChar == B->Key.UnicodeChar) &&
                   (A->Key.ScanCode == B->Key.ScanCode) &&
                   (A->KeyState.KeyShiftState == B->KeyState.KeyShiftState));
}

/**
  Call the notify functions registered for a key, if any.
**/
STATIC
VOID
DispatchKeyNotifications (
  IN EFI_KEY_DATA  *KeyData
  )
{
  UINTN  Index;

  for (Index = 0; Index < MAX_KEY_NOTIFICATIONS; Index++) {
    if (mKeyNotifications[Index].InUse && SameKey (&mKeyNotifications[Index].KeyData, KeyData)) {
      mKeyNotifications[Index].Function (KeyData);
    }
  }
}

STATIC
EFI_STATUS
EFIAPI
UartExRegisterKeyNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  UINTN  Index;

  if ((KeyData == NULL) || (KeyNotificationFunction == NULL) || (NotifyHandle == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  /* Only the "no toggle" state is supported (no caps/num/scroll lock here). */
  if ((KeyData->KeyState.KeyToggleState & ~EFI_KEY_STATE_EXPOSED) != 0) {
    return EFI_INVALID_PARAMETER;
  }

  for (Index = 0; Index < MAX_KEY_NOTIFICATIONS; Index++) {
    if (mKeyNotifications[Index].InUse && SameKey (&mKeyNotifications[Index].KeyData, KeyData)) {
      return EFI_ALREADY_STARTED;
    }
  }

  for (Index = 0; Index < MAX_KEY_NOTIFICATIONS; Index++) {
    if (!mKeyNotifications[Index].InUse) {
      mKeyNotifications[Index].InUse    = TRUE;
      mKeyNotifications[Index].KeyData  = *KeyData;
      mKeyNotifications[Index].Function = KeyNotificationFunction;
      *NotifyHandle                     = &mKeyNotifications[Index];

      DEBUG ((
        EFI_D_INFO | EFI_D_LOAD,
        "[uart] key notify registered for U+%04x scan 0x%x\n",
        KeyData->Key.UnicodeChar,
        KeyData->Key.ScanCode
        ));

      return EFI_SUCCESS;
    }
  }

  return EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
EFIAPI
UartExUnregisterKeyNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  KEY_NOTIFICATION  *Notification;

  if (NotificationHandle == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Notification = (KEY_NOTIFICATION *)NotificationHandle;
  if (!Notification->InUse) {
    return EFI_INVALID_PARAMETER;
  }

  Notification->InUse = FALSE;
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
ReadByte (
  OUT UINT8  *Byte
  )
{
  if (mRxDetectorActive) {
    return FALSE;
  }

  if (!SerialPortPoll ()) {
    return FALSE;
  }

  return (SerialPortRead (Byte, 1) == 1);
}

/**
  Wait briefly for the next byte of an escape sequence.
**/
STATIC
BOOLEAN
ReadByteSoon (
  OUT UINT8  *Byte
  )
{
  UINT32  Spin;

  for (Spin = 0; Spin < 2000; Spin++) {
    if (SerialPortPoll ()) {
      break;
    }

    gBS->Stall (10);
  }

  return ReadByte (Byte);
}

/**
  Map a byte to a key. CR/LF and backspace are what the shell needs most;
  ESC [ A/B/C/D give the arrow keys.

  Control bytes (0x01..0x1A) are reported the way EDK2's TerminalDxe reports
  them: as the corresponding letter with the "left control" shift state set.
  That is what makes the Shell's Ctrl-C break work, and - just as important -
  it is what makes its *registration* of those handlers meaningful, since the
  Shell registers Ctrl-C for both the left and the right control key and treats
  a duplicate registration as fatal.
**/
STATIC
BOOLEAN
ReadKey (
  OUT EFI_KEY_DATA  *KeyData
  )
{
  UINT8  Byte;
  UINT8  Next;

  KeyData->Key.UnicodeChar         = 0;
  KeyData->Key.ScanCode            = SCAN_NULL;
  KeyData->KeyState.KeyShiftState  = 0;
  KeyData->KeyState.KeyToggleState = 0;

  if (!ReadByte (&Byte)) {
    return FALSE;
  }

  if ((Byte == 0x0D) || (Byte == 0x0A)) {
    KeyData->Key.UnicodeChar = CHAR_CARRIAGE_RETURN;
    return TRUE;
  }

  if ((Byte == 0x7F) || (Byte == 0x08)) {
    KeyData->Key.UnicodeChar = CHAR_BACKSPACE;
    return TRUE;
  }

  if (Byte == 0x09) {
    KeyData->Key.UnicodeChar = CHAR_TAB;
    return TRUE;
  }

  if (Byte == 0x1B) {
    /* Possibly a CSI sequence: ESC [ <letter>. */
    if (!ReadByteSoon (&Next) || ((Next != '[') && (Next != 'O'))) {
      KeyData->Key.ScanCode = SCAN_ESC;
      return TRUE;
    }

    if (!ReadByteSoon (&Next)) {
      KeyData->Key.ScanCode = SCAN_ESC;
      return TRUE;
    }

    switch (Next) {
      case 'A':
        KeyData->Key.ScanCode = SCAN_UP;
        break;
      case 'B':
        KeyData->Key.ScanCode = SCAN_DOWN;
        break;
      case 'C':
        KeyData->Key.ScanCode = SCAN_RIGHT;
        break;
      case 'D':
        KeyData->Key.ScanCode = SCAN_LEFT;
        break;
      case 'H':
        KeyData->Key.ScanCode = SCAN_HOME;
        break;
      case 'F':
        KeyData->Key.ScanCode = SCAN_END;
        break;
      default:
        KeyData->Key.ScanCode = SCAN_ESC;
        break;
    }

    return TRUE;
  }

  if ((Byte >= 0x20) && (Byte < 0x7F)) {
    KeyData->Key.UnicodeChar = (CHAR16)Byte;
    return TRUE;
  }

  if ((Byte >= 0x01) && (Byte <= 0x1A) && (Byte != 0x09)) {
    /* 0x01 = Ctrl-A .. 0x1A = Ctrl-Z. */
    KeyData->Key.UnicodeChar        = (CHAR16)(L'a' + Byte - 1);
    KeyData->KeyState.KeyShiftState = EFI_SHIFT_STATE_VALID | EFI_LEFT_CONTROL_PRESSED;
    return TRUE;
  }

  return FALSE;
}

STATIC
EFI_STATUS
EFIAPI
UartInReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  EFI_KEY_DATA  KeyData;

  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (!ReadKey (&KeyData)) {
    return EFI_NOT_READY;
  }

  *Key = KeyData.Key;
  return EFI_SUCCESS;
}

/**
  Polling callback for WaitForKey/WaitForKeyEx: EDK2's console model signals the
  wait event when input is available, and this driver has no interrupts to hang
  that off, so the event polls the UART instead.
**/
STATIC EFI_EVENT  mWaitForKey;

STATIC
VOID
EFIAPI
UartPollForInput (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  /*
   * A wait event cannot be signalled from an interrupt handler here (this is a
   * polled UART), so it is created as EVT_NOTIFY_WAIT and signals itself once
   * data is available. In RX test mode the detector timer owns the receiver.
   */
  if (mRxDetectorActive) {
    return;
  }

  if (SerialPortPoll ()) {
    gBS->SignalEvent (mWaitForKey);
  }
}

/*
 * Simple Text Input Ex: the shell prefers it for line editing, so only the
 * pieces needed to type a command are implemented.
 */

STATIC
EFI_STATUS
EFIAPI
UartExReset (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartExReadKeyStrokeEx (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (!ReadKey (KeyData)) {
    return EFI_NOT_READY;
  }

  /* The Shell's Ctrl-C/Ctrl-S handlers arrive through here. */
  DispatchKeyNotifications (KeyData);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UartExSetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  return EFI_SUCCESS;
}

/*
 * Key notifications.
 *
 * The Shell installs Ctrl-C/Ctrl-S handlers through RegisterKeyNotify and
 * treats a failure as fatal for its interactive loop: its
 * InernalEfiShellStartMonitor() returns that status, and UefiMain then skips
 * the prompt loop and exits with it - which is exactly the
 * "Image at ... start failed: Unsupported" this port used to show while the
 * Shell's banner and map output looked perfectly fine. So this is not optional
 * for a console the Shell is meant to run on.
 */

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL  mTextIn = {
  UartInReset,
  UartReadKeyStroke,
  NULL /* WaitForKey, an event created in the entry point */
};

STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  mTextInEx = {
  UartExReset,
  UartExReadKeyStrokeEx,
  NULL, /* WaitForKeyEx, set from the event created in the entry point */
  UartExSetState,
  UartExRegisterKeyNotify,
  UartExUnregisterKeyNotify
};

typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} UART_CONSOLE_DEVICE_PATH;

STATIC CONST UART_CONSOLE_DEVICE_PATH  mDevicePath = {
  {
    {
      MESSAGING_DEVICE_PATH,
      MSG_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) }
    },
    { 0x2d6a1f83, 0x5b47, 0x4c0e, { 0x9a, 0x22, 0x71, 0x4d, 0x3e, 0x88, 0x1c, 0x52 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

EFI_STATUS
EFIAPI
MsmUartConsoleEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;

  DEBUG ((EFI_D_INFO | EFI_D_LOAD, "\n[uart] console driver\n"));

  /* Reuse the input event DxeCore already created for the console. */
  mTextIn.WaitForKey = gST->ConIn->WaitForKey;

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_NOTIFY,
                  UartPollForInput,
                  NULL,
                  &mWaitForKey
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "[uart] could not create the input event: %r\n", Status));
    return Status;
  }

  mTextIn.WaitForKey     = mWaitForKey;
  mTextInEx.WaitForKeyEx = mWaitForKey;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mDevicePath,
                  &gEfiSimpleTextOutProtocolGuid,
                  &mTextOut,
                  &gEfiSimpleTextInProtocolGuid,
                  &mTextIn,
                  &gEfiSimpleTextInputExProtocolGuid,
                  &mTextInEx,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "[uart] could not install the console: %r\n", Status));
    return Status;
  }

  UartOutputString (&mTextOut, L"[uart] console ready\r\n");

  if (PcdGetBool (PcdUartRxTest)) {
    mRxDetectorActive = TRUE;
    UartOutputString (&mTextOut, L"[rx] detector active on UART2 (115200 8N1) - type on the PC\r\n");
    Status = gBS->CreateEvent (
                    EVT_TIMER | EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    UartRxDetectorTick,
                    NULL,
                    &mRxTimer
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "[rx] could not create the detector timer: %r\n", Status));
    } else {
      Status = gBS->SetTimer (mRxTimer, TimerPeriodic, RX_DETECTOR_POLL_100NS);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR, "[rx] could not arm the detector timer: %r\n", Status));
      }
    }
  }

  DEBUG ((EFI_D_INFO | EFI_D_LOAD, "[uart] Simple Text In/Out installed\n"));

  return EFI_SUCCESS;
}
