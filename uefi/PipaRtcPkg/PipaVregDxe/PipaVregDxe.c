/** @file
  PipaVregDxe - UEFI-D2 for Xiaomi Pad 6 (pipa, SM8250): one RPMh vote for PM8150 L16A
  (vreg_l16a_3p0, QCA6390 vddasd) from the APPS HLOS DRV, the same request Linux sends:
    ldoa16 + 0x0 = 3024 (mV), + 0x8 = 7 (PMIC5 LDO HPM), + 0x4 = 1 (enable), ACTIVE set.
  Nobody in Windows talks to RPMh (no qcpep), so the vote stays after ExitBootServices
  (RpmhDxe clears its TCSes at EBS; that does not revoke a vote already acked by the VRM).

  Runs once at ReadyToBoot (file systems are connected by then):
    1. kill switch: \EFI\pipa\vreg-off on any FAT volume -> diagnostics only, no vote;
       build -D PIPA_VREG_DRY=1 -> never votes (image "D2-dry").
    2. read-only diagnostics: GICD_TYPER/IIDR (for the MSI Frame SPI range),
       cmd-db addresses of ldoa16 smpa4 smpa5 smpa6 smpc8,
       PM8150 L16A registers (SID 1, 0x4F04/05/08/40/41/45/46) through the SPMI arbiter v5
       observer channel (READ only, same code path as PipaRtcTimeDxe).
    3. vote (unless 1.), wait with churn_all (polling), read L16A registers again.
  Diagnostics: volatile variable "PipaVregStatus" (BS|RT), GUID below. Never writes SPMI.

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/SimpleFileSystem.h>
#include "PipaQcomRpmh.h"

#ifndef PIPA_VREG_DRY
#define PIPA_VREG_DRY  0
#endif

#define GICD_BASE           0x17A00000UL
#define SPMI_CORE           0x0C440000UL
#define SPMI_CORE_SIZE      0x1100UL
#define SPMI_CNFG           0x0C40A000UL
#define SPMI_OBSRVR         0x0E600000UL
#define ARB_VERSION         0x0000
#define ARB_FEATURES        0x0004
#define ARB_APID_MAP(n)     (0x900UL + 4UL * (n))
#define ARB_APID_OWNER(n)   (0x700UL + 4UL * (n))
#define ARB_CH_CMD          0x00
#define ARB_CH_STATUS       0x08
#define ARB_CH_RDATA0       0x18
#define ARB_ST_DONE         BIT0
#define ARB_ST_ERRORS       (BIT1 | BIT2 | BIT3)
#define ARB_OP_EXT_READL    1U
#define L16A_PPID           0x14F      // PM8150 SID 1, peripheral 0x4F (LDO16 @ 0x4F00)
#define STATUS_ATTRIBUTES   (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)

#define L16A_MV             3024

typedef enum {
  StNotRun = 0,
  StOk,
  StNoMmio,
  StArbVersion,
  StNoApid,
  StTimeout,
  StXferError
} PIPA_SPMI_STATE;

// Stage (last step reached)
#define STAGE_ENTRY        1
#define STAGE_RTB          2
#define STAGE_DIAG         3
#define STAGE_LOOKUP       4
#define STAGE_HANDLE       5
#define STAGE_ISSUED       6
#define STAGE_DONE         7

// Flags
#define FL_KILL_FILE       BIT0
#define FL_DRY_BUILD       BIT1
#define FL_VOTE_SENT       BIT2
#define FL_REDUNDANT       BIT3   // issue returned req_id 0 (already voted / short-circuited)
#define FL_BAD_SLAVE       BIT4   // ldoa16 not a VRM address
#define FL_BAD_REV         BIT5   // protocol revision mismatch
#define FL_PMIC_NOT_LDO    BIT6   // TYPE register at 0x4F04 != 0x04

#pragma pack(1)
typedef struct {
  UINT32    Version;              // 1
  UINT32    Stage;
  UINT32    Flags;
  UINT32    ReadyToBootSeen;
  UINT64    RpmhRevision;
  UINT64    CmdDbRevision;
  UINT32    Addr[5];              // ldoa16 smpa4 smpa5 smpa6 smpc8
  UINT64    StHandle;
  UINT64    StIssue;
  UINT64    StChurn;
  UINT32    ReqId;
  UINT32    GicdTyper;            // 0xFFFFFFFF = not read
  UINT32    GicdIidr;
  UINT32    ArbVersion;
  UINT32    Apid;
  UINT32    SpmiStateBefore;
  UINT32    SpmiStateAfter;
  UINT8     L16aBefore[8];        // 0x04 TYPE, 0x05 SUBTYPE, 0x08 STATUS1, 0x40 VSET_LB, 0x41 VSET_UB, 0x45 MODE, 0x46 EN_CTL, 0
  UINT8     L16aAfter[8];
} PIPA_VREG_STATUS;
#pragma pack()

STATIC EFI_GUID  mStatusGuid = {
  0x5d2f7c41, 0x8a6b, 0x4c3e, { 0x9f, 0x1d, 0x2b, 0x7e, 0x60, 0x4a, 0xc1, 0x93 }
};
STATIC EFI_GUID  mRpmhGuid  = PIPA_RPMH_PROTOCOL_GUID;
STATIC EFI_GUID  mCmdDbGuid = PIPA_CMD_DB_PROTOCOL_GUID;
STATIC CHAR16    mStatusName[] = L"PipaVregStatus";
STATIC CHAR16    mKillPath[]   = L"\\EFI\\pipa\\vreg-off";
STATIC CONST CHAR8  *mRes[5]   = { "ldoa16", "smpa4", "smpa5", "smpa6", "smpc8" };
STATIC CONST UINT8  mRegs[7]   = { 0x04, 0x05, 0x08, 0x40, 0x41, 0x45, 0x46 };

STATIC PIPA_VREG_STATUS  mSt;
STATIC EFI_EVENT         mRtbEvent;
STATIC BOOLEAN           mDone;

STATIC
VOID
WriteStatus (
  VOID
  )
{
  gRT->SetVariable (mStatusName, &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt), &mSt);
}

STATIC
UINT64
ReadCntvct (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("isb; mrs %0, cntvct_el0" : "=r" (V));
  return V;
}

STATIC
UINT64
ReadCntfrq (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("mrs %0, cntfrq_el0" : "=r" (V));
  return V;
}

STATIC
UINT32
Rd32 (
  IN UINTN  Address
  )
{
  UINT32  V;

  V = *(volatile UINT32 *)Address;
  __asm__ __volatile__ ("dmb sy" : : : "memory");
  return V;
}

STATIC
VOID
Wr32 (
  IN UINTN   Address,
  IN UINT32  Value
  )
{
  __asm__ __volatile__ ("dmb sy" : : : "memory");
  *(volatile UINT32 *)Address = Value;
  __asm__ __volatile__ ("dsb sy" : : : "memory");
}

STATIC
BOOLEAN
IsDeviceRange (
  IN EFI_PHYSICAL_ADDRESS  Address
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;

  ZeroMem (&Desc, sizeof (Desc));
  if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (Address, &Desc))) {
    return FALSE;
  }

  return (BOOLEAN)((Desc.GcdMemoryType == EfiGcdMemoryTypeMemoryMappedIo) ||
                   (Desc.GcdMemoryType == EfiGcdMemoryTypeReserved));
}

STATIC
VOID
ReadGicd (
  VOID
  )
{
  mSt.GicdTyper = 0xFFFFFFFF;
  mSt.GicdIidr  = 0xFFFFFFFF;
  if (IsDeviceRange (GICD_BASE)) {
    mSt.GicdTyper = Rd32 (GICD_BASE + 0x0004);    // ITLinesNumber = bits 4:0 -> max INTID 32*(N+1)-1
    mSt.GicdIidr  = Rd32 (GICD_BASE + 0x0008);
  }
}

STATIC
PIPA_SPMI_STATE
SpmiRead8 (
  IN  UINTN  Obs,
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  UINT64  Deadline;
  UINT32  Status;

  Wr32 (Obs + ARB_CH_CMD, (ARB_OP_EXT_READL << 27) | ((UINT32)Reg << 4) | 0U);   // 1 byte
  Deadline = ReadCntvct () + (ReadCntfrq () / 1000) + 1;                          // 1 ms
  for ( ; ;) {
    Status = Rd32 (Obs + ARB_CH_STATUS);
    if ((Status & ARB_ST_DONE) != 0) {
      if ((Status & ARB_ST_ERRORS) != 0) {
        return StXferError;
      }

      *Value = (UINT8)Rd32 (Obs + ARB_CH_RDATA0);
      return StOk;
    }

    if (ReadCntvct () > Deadline) {
      return StTimeout;
    }
  }
}

STATIC
PIPA_SPMI_STATE
ReadL16a (
  OUT UINT8  Out[8]
  )
{
  UINT32           Count;
  UINT32           N;
  UINT32           Reg;
  UINT32           Owner;
  INT32            Found;
  UINTN            Obs;
  PIPA_SPMI_STATE  S;
  EFI_TPL          OldTpl;

  SetMem (Out, 8, 0xFF);
  if (!IsDeviceRange (SPMI_CORE) || !IsDeviceRange (SPMI_CNFG) || !IsDeviceRange (SPMI_OBSRVR)) {
    return StNoMmio;
  }

  mSt.ArbVersion = Rd32 (SPMI_CORE + ARB_VERSION);
  if ((mSt.ArbVersion < 0x50000000) || (mSt.ArbVersion >= 0x70000000)) {
    return StArbVersion;
  }

  Count = Rd32 (SPMI_CORE + ARB_FEATURES) & 0x7FF;
  Found = -1;
  for (N = 0; (N < Count) && (N < 512) && (ARB_APID_MAP (N) < SPMI_CORE_SIZE); N++) {
    Reg = Rd32 (SPMI_CORE + ARB_APID_MAP (N));
    if ((Reg == 0) || (((Reg >> 8) & 0xFFF) != L16A_PPID)) {
      continue;
    }

    Owner = Rd32 (SPMI_CNFG + ARB_APID_OWNER (N)) & 0x7;
    if ((Found < 0) || (Owner == 0)) {
      Found = (INT32)N;
    }
  }

  if (Found < 0) {
    return StNoApid;
  }

  mSt.Apid = (UINT32)Found;
  Obs      = SPMI_OBSRVR + 0x80UL * (UINTN)Found;     // EE 0 observer channel (read-only)
  if (!IsDeviceRange (Obs)) {
    return StNoMmio;
  }

  // Same as PipaRtcTimeDxe: no other SPMI user may interleave on the channel.
  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  S      = StOk;
  for (N = 0; (N < ARRAY_SIZE (mRegs)) && (S == StOk); N++) {
    S = SpmiRead8 (Obs, mRegs[N], &Out[N]);
  }

  gBS->RestoreTPL (OldTpl);
  return S;
}

STATIC
BOOLEAN
KillFilePresent (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  BOOLEAN                          Found;

  Found   = FALSE;
  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  for (I = 0; (I < Count) && !Found; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs))) {
      continue;
    }

    if (EFI_ERROR (Sfs->OpenVolume (Sfs, &Root))) {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &File, mKillPath, EFI_FILE_MODE_READ, 0))) {
      Found = TRUE;
      File->Close (File);
    }

    Root->Close (Root);
  }

  gBS->FreePool (Handles);
  return Found;
}

STATIC
VOID
DoVote (
  IN PIPA_RPMH_PROTOCOL  *Rpmh,
  IN UINT32              Addr
  )
{
  PIPA_RPMH_HANDLE       Handle;
  PIPA_RPMH_COMMAND_SET  Set;
  UINT32                 ReqId;
  EFI_STATUS             Status;

  Handle = NULL;
  Status = Rpmh->CreateHandle (PIPA_RSC_DRV_HLOS, "pipa_vreg", &Handle);
  mSt.StHandle = Status;
  mSt.Stage    = STAGE_HANDLE;
  WriteStatus ();
  if (EFI_ERROR (Status) || (Handle == NULL)) {
    return;
  }

  ZeroMem (&Set, sizeof (Set));
  Set.Set         = PIPA_RPMH_SET_ACTIVE;
  Set.NumCommands = 3;
  // Same order as Linux rpmh_regulator_set_enable_state(): voltage first, then enable.
  Set.Commands[0].Address    = Addr + PIPA_VRM_VOLTAGE;
  Set.Commands[0].Data       = L16A_MV;
  Set.Commands[0].Completion = 1;
  Set.Commands[1].Address    = Addr + PIPA_VRM_MODE;
  Set.Commands[1].Data       = PIPA_PMIC5_LDO_MODE_HPM;
  Set.Commands[1].Completion = 1;
  Set.Commands[2].Address    = Addr + PIPA_VRM_ENABLE;
  Set.Commands[2].Data       = 1;
  Set.Commands[2].Completion = 1;

  ReqId       = 0;
  Status      = Rpmh->IssueCommandSet (Handle, &Set, &ReqId);
  mSt.StIssue = Status;
  mSt.ReqId   = ReqId;
  mSt.Stage   = STAGE_ISSUED;
  if (!EFI_ERROR (Status)) {
    mSt.Flags |= FL_VOTE_SENT;
  }

  WriteStatus ();
  if (EFI_ERROR (Status)) {
    return;
  }

  if (ReqId == 0) {
    mSt.Flags |= FL_REDUNDANT;
    return;
  }

  // Polling barrier: returns when the AMC with this request has completed (VRM ack).
  mSt.StChurn = Rpmh->ChurnAll (Handle, ReqId);
  // The handle is kept on purpose: deleting it is not needed and the vote must stay.
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  PIPA_RPMH_PROTOCOL    *Rpmh;
  PIPA_CMD_DB_PROTOCOL  *CmdDb;
  UINTN                 I;
  BOOLEAN               Vote;

  mSt.ReadyToBootSeen++;
  if (mDone) {
    WriteStatus ();
    return;
  }

  mDone     = TRUE;
  mSt.Stage = STAGE_RTB;
  WriteStatus ();

  Vote = (BOOLEAN)(PIPA_VREG_DRY == 0);
  if (!Vote) {
    mSt.Flags |= FL_DRY_BUILD;
  }

  if (KillFilePresent ()) {
    mSt.Flags |= FL_KILL_FILE;
    Vote       = FALSE;
  }

  // Read-only diagnostics first.
  ReadGicd ();
  mSt.SpmiStateBefore = ReadL16a (mSt.L16aBefore);
  if ((mSt.SpmiStateBefore == StOk) && (mSt.L16aBefore[0] != 0x04)) {
    mSt.Flags |= FL_PMIC_NOT_LDO;
  }

  mSt.Stage = STAGE_DIAG;
  WriteStatus ();

  if (EFI_ERROR (gBS->LocateProtocol (&mRpmhGuid, NULL, (VOID **)&Rpmh)) ||
      EFI_ERROR (gBS->LocateProtocol (&mCmdDbGuid, NULL, (VOID **)&CmdDb)))
  {
    WriteStatus ();
    return;
  }

  mSt.RpmhRevision  = Rpmh->Revision;
  mSt.CmdDbRevision = CmdDb->Revision;
  if ((Rpmh->Revision != PIPA_RPMH_REVISION) || (CmdDb->Revision != PIPA_CMD_DB_REVISION)) {
    mSt.Flags |= FL_BAD_REV;
    WriteStatus ();
    return;
  }

  for (I = 0; I < ARRAY_SIZE (mRes); I++) {
    UINT32  A;

    A = 0;
    if (EFI_ERROR (CmdDb->QueryAddr (CmdDb, mRes[I], &A))) {
      A = 0;
    }

    mSt.Addr[I] = A;
  }

  mSt.Stage = STAGE_LOOKUP;
  WriteStatus ();

  if ((mSt.Addr[0] == 0) || (PIPA_CMD_DB_SLAVE_ID (mSt.Addr[0]) != PIPA_CMD_DB_HW_VRM)) {
    mSt.Flags |= FL_BAD_SLAVE;
    WriteStatus ();
    return;
  }

  if (Vote) {
    DoVote (Rpmh, mSt.Addr[0]);
    gBS->Stall (2000);
  }

  mSt.SpmiStateAfter = ReadL16a (mSt.L16aAfter);
  mSt.Stage          = STAGE_DONE;
  WriteStatus ();
}

EFI_STATUS
EFIAPI
PipaVregDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  ZeroMem (&mSt, sizeof (mSt));
  mSt.Version   = 1;
  mSt.Stage     = STAGE_ENTRY;
  mSt.GicdTyper = 0xFFFFFFFF;
  mSt.GicdIidr  = 0xFFFFFFFF;
  mSt.Apid      = 0xFFFFFFFF;
  WriteStatus ();
  return EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mRtbEvent);
}
