/** @file
  Minimal SMD client + RPM request path for the MSM8974.

  The PMIC LDOs are owned by the RPM firmware: PMIC-arbiter writes from the
  application processor to the regulator peripherals are denied. The USB PHY
  supplies (PM8941 LDO6 @ 1.8 V, LDO24 @ 3.075 V and the PM8841 S2 VDDCX
  corner vote) therefore have to be requested from the RPM over SMD, using
  the same request format Linux' qcom_smd_rpm and the LK RPM-SMD code use.
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "RpmSmd.h"

/* SMEM layout on MSM8974: proc_comm[4] (64 B), version_info[32] (128 B),
   heap_info at 192, alloc_info[] at 208 (16 bytes per item). */
#define SMEM_BASE_ADDR             0x0FA00000
#define SMEM_HEAP_ADDR             (SMEM_BASE_ADDR + 192)
#define SMEM_ALLOC_ADDR(type)      (SMEM_BASE_ADDR + 208 + (UINTN)(type) * 16)

#define SMEM_ITEM_CHANNEL_ALLOC_TBL 13
#define SMEM_ITEM_SMD_BASE_ID       14
#define SMEM_ITEM_SMD_FIFO_BASE_ID  338
#define SMEM_NUM_SMD_CHANNELS       64
#define SMD_CHANNEL_ALLOC_SIZE      2048

/* APCS_ALIAS0 IPC interrupt: mailbox channel 0 (RPM), base 0xF9011000 + 8. */
#define APCS_ALIAS0_IPC_INTERRUPT  0xF9011008

#define SMD_APPS_RPM               0x0F

#define SMD_SS_CLOSED              0
#define SMD_SS_OPENING             1
#define SMD_SS_OPENED              2
#define SMD_SS_FLUSHING            3

typedef struct {
  UINT32  StreamState;
  UINT32  DtrDsr;
  UINT32  CtsRts;
  UINT32  Cd;
  UINT32  Ri;
  UINT32  DataWritten;
  UINT32  DataRead;
  UINT32  StateUpdated;
  UINT32  MaskRecvIntr;
  UINT32  ReadIndex;
  UINT32  WriteIndex;
} SMD_STREAM;

typedef struct {
  SMD_STREAM  Ch0;
  SMD_STREAM  Ch1;
} SMD_PORT;

typedef struct {
  UINT32  PktSize;
  UINT32  AppField;
  UINT32  AppPtr;
  UINT32  Kind;
  UINT32  Priority;
} SMD_PKT_HDR;

typedef struct {
  UINTN   PortAddr;
  UINTN   SendBuf;
  UINTN   RecvBuf;
  UINT32  FifoSize;
  UINT32  Cid;
  UINT32  CurrentState;
} RPM_SMD_CHANNEL;

#define RPM_SERVICE_REQUEST  0x00716572 /* "req\0" */
#define RPM_MSG_TYPE_ERR     0x00727265 /* "err\0" */
#define RPM_MSG_TYPE_MSG_ID  0x2367736d /* "msg#" */

#define RPM_ACTIVE_STATE     0
#define RPM_LDOA             0x616f646c /* "ldoa" */
#define RPM_SMPB             0x62706d73 /* "smpb" */
#define RPM_VSA              0x00617376 /* "vsa\0" */
#define RPM_KEY_SWEN         0x6e657773 /* "swen" */
#define RPM_KEY_UV           0x00007675 /* "uv"  */
#define RPM_KEY_CORN         0x6e726f63 /* "corn" */

static UINT32  mRpmMsgId = 1;

static UINT32
SmemRead32 (
  UINTN Address
  )
{
  return MmioRead32 (Address);
}

static VOID
SmemWrite32 (
  UINTN  Address,
  UINT32 Value
  )
{
  MmioWrite32 (Address, Value);
}

/* Returns 1 and fills Addr/Size if the SMEM item is allocated. */
static UINT32
SmemGetEntry (
  UINT32  Type,
  UINTN   *Addr,
  UINT32  *Size
  )
{
  UINTN  Ai = SMEM_ALLOC_ADDR (Type);

  if (SmemRead32 (Ai) == 0) {
    return 0;
  }

  if (Size != NULL) {
    *Size = SmemRead32 (Ai + 8);
  }

  UINT32  BaseExt = SmemRead32 (Ai + 12);
  UINT32  Offset  = SmemRead32 (Ai + 4);
  if (Addr != NULL) {
    *Addr = (UINTN)(BaseExt != 0 ? (UINTN)BaseExt : (UINTN)SMEM_BASE_ADDR) + Offset;
  }

  return 1;
}

static VOID
RpmNotify (
  VOID
  )
{
  MmioWrite32 (APCS_ALIAS0_IPC_INTERRUPT, 1);
  ArmDataSynchronizationBarrier ();
}

static volatile SMD_PORT *
SmdPort (
  RPM_SMD_CHANNEL  *Ch
  )
{
  return (volatile SMD_PORT *)Ch->PortAddr;
}

static VOID
SmdSetState (
  RPM_SMD_CHANNEL  *Ch,
  UINT32           State,
  UINT32           Flag
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);

  if (State == SMD_SS_OPENED) {
    Port->Ch0.DtrDsr = 1;
    Port->Ch0.CtsRts = 1;
    Port->Ch0.Cd     = 1;
  } else {
    Port->Ch0.DtrDsr = 0;
    Port->Ch0.CtsRts = 0;
    Port->Ch0.Cd     = 0;
  }

  Port->Ch0.StreamState = State;

  if (State == SMD_SS_OPENING) {
    Port->Ch1.ReadIndex     = 0;
    Port->Ch0.WriteIndex    = 0;
    Port->Ch0.MaskRecvIntr  = 0;
  }

  Ch->CurrentState = State;
  Port->Ch0.StateUpdated = Flag;
  ArmDataSynchronizationBarrier ();
}

static BOOLEAN
SmdOpen (
  RPM_SMD_CHANNEL  *Ch
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  UINT32             i;

  Ch->CurrentState = SMD_SS_CLOSED;
  SmdSetState (Ch, SMD_SS_OPENING, 1);
  RpmNotify ();

  for (i = 0; i < 20000; i++) {
    UINT32  PeerState = Port->Ch1.StreamState;

    if (PeerState != Ch->CurrentState) {
      if (Port->Ch1.StateUpdated != 0) {
        Port->Ch1.StateUpdated = 0;
      }

      SmdSetState (Ch, PeerState, 0);
      if (Ch->CurrentState == SMD_SS_OPENED) {
        return TRUE;
      }
    }

    gBS->Stall (100);
  }

  return (Ch->CurrentState == SMD_SS_OPENED);
}

static VOID
SmdFifoWrite (
  RPM_SMD_CHANNEL  *Ch,
  CONST UINT32     *Src,
  UINT32           LenBytes
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  UINT32             Index = Port->Ch0.WriteIndex;
  UINT32             Off;

  for (Off = 0; Off < LenBytes; Off += 4) {
    SmemWrite32 (Ch->SendBuf + Index, Src[Off >> 2]);
    Index += 4;
    if (Index >= Ch->FifoSize) {
      Index = 0;
    }
  }

  Port->Ch0.WriteIndex = Index;
  ArmDataSynchronizationBarrier ();
}

static VOID
SmdFifoRead (
  RPM_SMD_CHANNEL  *Ch,
  UINT32           *Dst,
  UINT32           LenBytes
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  UINT32             Index = Port->Ch1.ReadIndex;
  UINT32             Off;

  for (Off = 0; Off < LenBytes; Off += 4) {
    Dst[Off >> 2] = SmemRead32 (Ch->RecvBuf + Index);
    Index += 4;
    if (Index >= Ch->FifoSize) {
      Index = 0;
    }
  }

  Port->Ch1.ReadIndex = Index;
  ArmDataSynchronizationBarrier ();
}

static VOID
SmdFifoDiscard (
  RPM_SMD_CHANNEL  *Ch,
  UINT32           LenBytes
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  UINT32             Index = Port->Ch1.ReadIndex;

  Index = (Index + LenBytes) % Ch->FifoSize;
  Port->Ch1.ReadIndex = Index;
  ArmDataSynchronizationBarrier ();
}

static BOOLEAN
SmdWritePacket (
  RPM_SMD_CHANNEL  *Ch,
  CONST UINT32     *Packet,
  UINT32           LenBytes
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  SMD_PKT_HDR        Hdr[2];

  if (Port->Ch0.StreamState != SMD_SS_OPENED ||
      (Port->Ch1.StreamState != SMD_SS_OPENED &&
       Port->Ch1.StreamState != SMD_SS_FLUSHING)) {
    return FALSE;
  }

  if (Port->Ch0.DtrDsr == 0) {
    return FALSE;
  }

  if (LenBytes + sizeof (SMD_PKT_HDR) > Ch->FifoSize) {
    return FALSE;
  }

  Port->Ch1.DataRead = 0;

  ZeroMem (Hdr, sizeof (Hdr));
  Hdr[0].PktSize = LenBytes;

  SmdFifoWrite (Ch, (CONST UINT32 *)Hdr, sizeof (SMD_PKT_HDR));
  SmdFifoWrite (Ch, Packet, LenBytes);

  Port->Ch0.DataWritten  = 1;
  Port->Ch0.MaskRecvIntr = 0;
  ArmDataSynchronizationBarrier ();
  RpmNotify ();

  return TRUE;
}

/* Returns TRUE and fills Response/ResponseLen (capped at MaxBytes). */
static BOOLEAN
SmdReadPacket (
  RPM_SMD_CHANNEL  *Ch,
  UINT32           *Response,
  UINT32           MaxBytes,
  UINT32           *ResponseLen
  )
{
  volatile SMD_PORT  *Port = SmdPort (Ch);
  SMD_PKT_HDR        Hdr[2];
  UINT32             i;
  UINT32             PktSize;
  UINT32             CopyBytes;

  ZeroMem (Hdr, sizeof (Hdr));

  for (i = 0; i < 20000; i++) {
    if ((Port->Ch1.WriteIndex - Port->Ch1.ReadIndex) >= sizeof (SMD_PKT_HDR)) {
      break;
    }

    gBS->Stall (100);
  }

  if (i == 20000) {
    return FALSE;
  }

  SmdFifoRead (Ch, (UINT32 *)Hdr, sizeof (SMD_PKT_HDR));
  PktSize = Hdr[0].PktSize;

  for (i = 0; i < 20000; i++) {
    if ((Port->Ch1.WriteIndex - Port->Ch1.ReadIndex) >= PktSize) {
      break;
    }

    gBS->Stall (100);
  }

  if (i == 20000) {
    PktSize = (Port->Ch1.WriteIndex - Port->Ch1.ReadIndex) & ~3U;
  }

  CopyBytes = PktSize;
  if (CopyBytes > MaxBytes) {
    CopyBytes = MaxBytes;
  }

  if (CopyBytes != 0) {
    ZeroMem (Response, CopyBytes);
    SmdFifoRead (Ch, Response, CopyBytes);
  }

  if (PktSize > CopyBytes) {
    SmdFifoDiscard (Ch, PktSize - CopyBytes);
  }

  Port->Ch1.DataWritten  = 0;
  Port->Ch0.DataRead     = 1;
  Port->Ch0.MaskRecvIntr = 1;
  ArmDataSynchronizationBarrier ();
  RpmNotify ();

  *ResponseLen = PktSize;
  return TRUE;
}

static BOOLEAN
RpmRequest (
  RPM_SMD_CHANNEL  *Ch,
  UINT32           ResourceType,
  UINT32           ResourceId,
  CONST UINT32     *Payload,
  UINT32           PayloadBytes
  )
{
  struct {
    UINT32  Service;
    UINT32  Length;
    UINT32  MsgId;
    UINT32  Flags;
    UINT32  Type;
    UINT32  Id;
    UINT32  DataLen;
    UINT32  Payload[16];
  } Pkt;
  UINT32  Response[16];
  UINT32  ResponseLen = 0;
  UINT32  Off;

  ZeroMem (&Pkt, sizeof (Pkt));
  Pkt.Service = RPM_SERVICE_REQUEST;
  Pkt.Length  = 20 + PayloadBytes;
  Pkt.MsgId   = mRpmMsgId++;
  Pkt.Flags   = RPM_ACTIVE_STATE;
  Pkt.Type    = ResourceType;
  Pkt.Id      = ResourceId;
  Pkt.DataLen = PayloadBytes;
  CopyMem (Pkt.Payload, Payload, PayloadBytes);

  if (!SmdWritePacket (Ch, (CONST UINT32 *)&Pkt, 28 + PayloadBytes)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: write failed\n"));
    return FALSE;
  }

  ZeroMem (Response, sizeof (Response));
  if (!SmdReadPacket (Ch, Response, sizeof (Response), &ResponseLen)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: no response\n"));
    return FALSE;
  }

  if (Response[0] != RPM_SERVICE_REQUEST || ResponseLen < 12) {
    return FALSE;
  }

  Off = 8;
  while (Off + 8 <= (ResponseLen < sizeof (Response) ? ResponseLen : sizeof (Response))) {
    UINT32  MsgType  = Response[Off >> 2];
    UINT32  MsgLen   = Response[(Off >> 2) + 1];

    if (MsgType == RPM_MSG_TYPE_MSG_ID) {
      return TRUE;
    }

    if (MsgType == RPM_MSG_TYPE_ERR) {
      return FALSE;
    }

    Off += 8 + ((MsgLen + 3) & ~3U);
  }

  return FALSE;
}

EFI_STATUS
RpmSmdEnableUsbRails (
  VOID
  )
{
  RPM_SMD_CHANNEL  Ch;
  UINTN            AllocTblAddr;
  UINT32           AllocTblSize;
  UINT32           i;
  UINT32           Cid = 0xFFFFFFFF;
  UINT32           Found = 0;
  UINT32           FifoSize = 0;
  UINTN            PortAddr;
  UINTN            FifoAddr;
  UINT32           Kvp[8];

  ZeroMem (&Ch, sizeof (Ch));

  if (!SmemGetEntry (SMEM_ITEM_CHANNEL_ALLOC_TBL, &AllocTblAddr, &AllocTblSize)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: no alloc table\n"));
    return EFI_NOT_FOUND;
  }

  for (i = 0; i < SMEM_NUM_SMD_CHANNELS; i++) {
    UINTN   Entry = AllocTblAddr + i * 32;
    UINT32  EntryCid  = SmemRead32 (Entry + 20);
    UINT32  EntryType = SmemRead32 (Entry + 24);

    if ((EntryType & 0xFF) == SMD_APPS_RPM) {
      Cid = EntryCid;
      Found = 1;
      break;
    }
  }

  if (!Found) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: no RPM channel\n"));
    return EFI_NOT_FOUND;
  }

  if (!SmemGetEntry (SMEM_ITEM_SMD_BASE_ID + Cid, &PortAddr, NULL) ||
      !SmemGetEntry (SMEM_ITEM_SMD_FIFO_BASE_ID + Cid, &FifoAddr, &FifoSize)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: no port/fifo\n"));
    return EFI_NOT_FOUND;
  }

  Ch.PortAddr = PortAddr;
  Ch.SendBuf  = FifoAddr;
  Ch.FifoSize = FifoSize / 2;
  Ch.RecvBuf  = FifoAddr + Ch.FifoSize;
  Ch.Cid      = Cid;

  if (!SmdOpen (&Ch)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: open timeout\n"));
    return EFI_TIMEOUT;
  }

  /* PM8841 S2 corner: enable + TURBO corner (VDDCX high). */
  Kvp[0] = RPM_KEY_SWEN; Kvp[1] = 4; Kvp[2] = 1;
  Kvp[3] = RPM_KEY_CORN; Kvp[4] = 4; Kvp[5] = 6;
  if (!RpmRequest (&Ch, RPM_SMPB, 2, Kvp, 24)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: SMPB2 corner failed\n"));
  }

  /* PM8941 LDO6: 1.8 V HS PHY supply. */
  Kvp[0] = RPM_KEY_SWEN; Kvp[1] = 4; Kvp[2] = 1;
  Kvp[3] = RPM_KEY_UV;   Kvp[4] = 4; Kvp[5] = 1800000;
  if (!RpmRequest (&Ch, RPM_LDOA, 6, Kvp, 24)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: LDO6 failed\n"));
  }

  /* PM8941 LDO24: 3.075 V HS PHY supply. */
  Kvp[0] = RPM_KEY_SWEN; Kvp[1] = 4; Kvp[2] = 1;
  Kvp[3] = RPM_KEY_UV;   Kvp[4] = 4; Kvp[5] = 3075000;
  if (!RpmRequest (&Ch, RPM_LDOA, 24, Kvp, 24)) {
    DEBUG ((DEBUG_ERROR, "RpmSmd: LDO24 failed\n"));
  }

  return EFI_SUCCESS;
}
