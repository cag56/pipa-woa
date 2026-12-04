/** @file
  PipaRtcTimeDxe - real wall-clock gRT->GetTime for Xiaomi Pad 6 (pipa, SM8250).

  GetTime = raw PM8150 RTC counter (seconds) + RTCInfo offset_gps + GPS epoch, UTC.

  * Raw counter: read ONCE (lazily, first boot-time GetTime or ReadyToBoot or
    ExitBootServices) from PM8150 RTC_RDATA (SID 0, 0x6048, 4 bytes) through the
    SPMI PMIC arbiter v5 observer channel of EE 0, exactly like Linux
    spmi-pmic-arb.c (v6.12) + rtc-pm8xxx:
      core   0x0C440000  VERSION(0x0) FEATURES(0x4) APID map 0x900+4n
      cnfg   0x0C40A000  APID owner 0x700+4n
      obsrvr 0x0E600000  channel = 0x10000*ee + 0x80*apid: CMD 0x0, STATUS 0x8, RDATA0 0x18
      cmd    = (EXT_READL=1 << 27) | ((addr & 0xff) << 4) | (bytes-1)
    Afterwards time advances with the ARM generic counter (CNTVCT_EL0/CNTFRQ_EL0).
  * Offset: UEFI variable RTCInfo (882f8c2b-...), set by PipaRtcInfoDxe; read only
    at boot time (TPL <= TPL_CALLBACK), cached for runtime.
  * Runtime (after ExitBootServices): pure arithmetic on cached values and the
    counter: no MMIO, no variable access, no boot services.
  * Anything missing or implausible -> the original GetTime (fallback).
  * SetTime and the alarm services are not touched.
  * MMIO is attempted only if GCD reports the SPMI ranges as MMIO/Reserved.

  Diagnostics: volatile variable "PipaRtcTimeStatus" (BS|RT), vendor GUID
  7b8a8f32-231d-4d66-9fcf-1c752ca3d089, layout PIPA_RTC_TIME_STATUS.

  Build with -DPIPA_RTC_FAKE_RAW=<n> only for the QEMU test (no MMIO, fixed raw).

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Guid/EventGroup.h>
#include "PipaTimeConv.h"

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
#define RTC_PPID            0x060      // SID 0, peripheral 0x60 (PM8150 RTC_RW @0x6000)
#define RTC_RDATA_LOW       0x48       // 0x6048..0x604B, LSB first

#define RTCINFO_SIZE        12
#define STATUS_ATTRIBUTES   (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#define YEAR_MIN            2024
#define YEAR_MAX            2099

typedef enum {
  StInit = 0, StOk = 1, StNoMmio = 2, StArbVersion = 3, StNoApid = 4,
  StTimeout = 5, StXferError = 6, StUnstable = 7, StNoOffset = 8, StImplausible = 9
} PIPA_STATE;

#pragma pack(1)
typedef struct {
  UINT32    Magic;          // SIGNATURE_32('P','R','T','T')
  UINT32    Version;        // 1
  UINT32    State;          // PIPA_STATE of the PMIC snapshot / offset
  UINT32    GcdType;        // GCD type of SPMI_CORE
  UINT32    ArbVersion;
  UINT32    Apid;           // 0xFFFFFFFF = not found
  UINT32    LastArbStatus;
  UINT32    Raw0;           // PM8150 seconds at snapshot
  UINT64    Cnt0;           // CNTVCT at snapshot
  UINT64    Freq;           // CNTFRQ
  UINT32    Offset;         // RTCInfo offset_gps in use
  UINT32    Calls;          // boot-time GetTime served by us
  UINT32    Fallbacks;      // boot-time GetTime passed to the original
  UINT32    Hooked;
  UINT64    Unix0;          // Raw0 + Offset + GPS epoch
} PIPA_RTC_TIME_STATUS;
#pragma pack()

STATIC EFI_GUID  mRtcInfoGuid = {
  0x882f8c2b, 0x9646, 0x435f, { 0x8d, 0xe5, 0xf2, 0x08, 0xff, 0x80, 0xc1, 0xbd }
};
STATIC EFI_GUID  mPipaStatusGuid = {
  0x7b8a8f32, 0x231d, 0x4d66, { 0x9f, 0xcf, 0x1c, 0x75, 0x2c, 0xa3, 0xd0, 0x89 }
};
STATIC CHAR16  mRtcInfoName[] = L"RTCInfo";
STATIC CHAR16  mStatusName[]  = L"PipaRtcTimeStatus";

STATIC EFI_GET_TIME          mOrigGetTime;
STATIC PIPA_RTC_TIME_STATUS  mSt;
STATIC BOOLEAN               mSnapValid;
STATIC BOOLEAN               mSnapTried;
STATIC BOOLEAN               mOffsetValid;
STATIC BOOLEAN               mAtRuntime;
STATIC EFI_EVENT             mEbsEvent;
STATIC EFI_EVENT             mVacEvent;
STATIC EFI_EVENT             mRtbEvent;

// ------------------------------------------------------------------ CPU
STATIC
UINT64
ReadCntvct (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("isb\n\tmrs %0, cntvct_el0" : "=r" (V) : : "memory");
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

// ------------------------------------------------------------------ boot-time only
STATIC
VOID
WriteStatus (
  VOID
  )
{
  if (!mAtRuntime) {
    gRT->SetVariable (mStatusName, &mPipaStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt), &mSt);
  }
}

#ifndef PIPA_RTC_FAKE_RAW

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
  IN  EFI_PHYSICAL_ADDRESS  Address,
  OUT UINT32                *Type OPTIONAL
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;

  ZeroMem (&Desc, sizeof (Desc));
  if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (Address, &Desc))) {
    if (Type != NULL) {
      *Type = 0xFFFFFFFF;
    }

    return FALSE;
  }

  if (Type != NULL) {
    *Type = (UINT32)Desc.GcdMemoryType;
  }

  return (BOOLEAN)((Desc.GcdMemoryType == EfiGcdMemoryTypeMemoryMappedIo) ||
                   (Desc.GcdMemoryType == EfiGcdMemoryTypeReserved));
}


STATIC
PIPA_STATE
SpmiReadRtc32 (
  IN  UINTN   Obs,
  OUT UINT32  *Value
  )
{
  UINT64  Deadline;
  UINT32  Status;

  Wr32 (Obs + ARB_CH_CMD, (ARB_OP_EXT_READL << 27) | ((UINT32)RTC_RDATA_LOW << 4) | 3U);
  Deadline = ReadCntvct () + (mSt.Freq / 1000) + 1;   // 1 ms
  for ( ; ;) {
    Status           = Rd32 (Obs + ARB_CH_STATUS);
    mSt.LastArbStatus = Status;
    if ((Status & ARB_ST_DONE) != 0) {
      if ((Status & ARB_ST_ERRORS) != 0) {
        return StXferError;
      }

      *Value = Rd32 (Obs + ARB_CH_RDATA0);
      return StOk;
    }

    if (ReadCntvct () > Deadline) {
      return StTimeout;
    }
  }
}

STATIC
PIPA_STATE
PmicReadRaw (
  OUT UINT32  *Raw
  )
{
  UINT32      Count;
  UINT32      N;
  UINT32      Reg;
  UINT32      Owner;
  INT32       Found;
  UINTN       Obs;
  UINT32      A;
  UINT32      B;
  PIPA_STATE  S;

  mSt.Apid = 0xFFFFFFFF;
  if (!IsDeviceRange (SPMI_CORE, &mSt.GcdType) || !IsDeviceRange (SPMI_CNFG, NULL) ||
      !IsDeviceRange (SPMI_OBSRVR, NULL))
  {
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
    if ((Reg == 0) || (((Reg >> 8) & 0xFFF) != RTC_PPID)) {
      continue;
    }

    Owner = Rd32 (SPMI_CNFG + ARB_APID_OWNER (N)) & 0x7;
    if ((Found < 0) || (Owner == 0)) {     // same choice as Linux: EE 0 mapping wins
      Found = (INT32)N;
    }
  }

  if (Found < 0) {
    return StNoApid;
  }

  mSt.Apid = (UINT32)Found;
  Obs      = SPMI_OBSRVR + 0x80UL * (UINTN)Found;    // EE 0
  if (!IsDeviceRange (Obs, NULL)) {
    return StNoMmio;
  }

  //
  // Rollover-safe: two consecutive reads must agree (or differ by +1 s).
  //
  S = SpmiReadRtc32 (Obs, &A);
  if (S != StOk) {
    return S;
  }

  for (N = 0; N < 3; N++) {
    S = SpmiReadRtc32 (Obs, &B);
    if (S != StOk) {
      return S;
    }

    if ((B == A) || (B == A + 1)) {
      *Raw = B;
      return StOk;
    }

    A = B;
  }

  return StUnstable;
}

#else

STATIC
PIPA_STATE
PmicReadRaw (
  OUT UINT32  *Raw
  )
{
  mSt.Apid = 0xFFFFFFFF;
  *Raw     = (UINT32)(PIPA_RTC_FAKE_RAW);
  return StOk;
}

#endif

STATIC
VOID
TakeSnapshot (
  VOID
  )
{
  EFI_TPL     OldTpl;
  UINT32      Raw;
  PIPA_STATE  S;

  if (mSnapValid || mSnapTried || mAtRuntime) {
    return;
  }

  mSnapTried = TRUE;
  mSt.Freq   = ReadCntfrq ();
  if (mSt.Freq == 0) {
    mSt.State = StImplausible;
    return;
  }

  Raw    = 0;
  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  S      = PmicReadRaw (&Raw);
  mSt.Cnt0 = ReadCntvct ();
  gBS->RestoreTPL (OldTpl);

  mSt.State = (UINT32)S;
  if (S == StOk) {
    mSt.Raw0   = Raw;
    mSnapValid = TRUE;
  }
}

STATIC
VOID
RefreshOffset (
  VOID
  )
{
  UINT8       Buf[RTCINFO_SIZE * 2];
  UINTN       Size;
  UINT32      Attr;
  EFI_STATUS  Status;
  UINT32      Off;
  UINTN       I;
  BOOLEAN     Ok;

  if (mAtRuntime) {
    return;
  }

  Size   = sizeof (Buf);
  Status = gRT->GetVariable (mRtcInfoName, &mRtcInfoGuid, &Attr, &Size, Buf);
  if (EFI_ERROR (Status) || (Size != RTCINFO_SIZE) || (Buf[6] != 1)) {
    return;
  }

  Ok = TRUE;
  for (I = 7; I < RTCINFO_SIZE; I++) {
    if (Buf[I] != 0) {
      Ok = FALSE;
    }
  }

  Off = ReadUnaligned32 ((CONST UINT32 *)Buf);
  if (!Ok || (Off == 0)) {
    return;
  }

  mSt.Offset   = Off;
  mOffsetValid = TRUE;
}

// ------------------------------------------------------------------ runtime-safe
STATIC
BOOLEAN
ComputeTime (
  OUT EFI_TIME  *Time
  )
{
  UINT64           Delta;
  UINT64           Secs;
  UINT64           Unix;
  UINT64           Frac;
  PIPA_CIVIL_TIME  C;

  if (!mSnapValid || !mOffsetValid || (mSt.Freq == 0)) {
    return FALSE;
  }

  Delta = ReadCntvct () - mSt.Cnt0;
  Secs  = Delta / mSt.Freq;
  Frac  = Delta % mSt.Freq;
  Unix  = (UINT64)mSt.Raw0 + (UINT64)mSt.Offset + PIPA_GPS_EPOCH_UNIX + Secs;

  PipaUnixToCivil (Unix, &C);
  if ((C.Year < YEAR_MIN) || (C.Year > YEAR_MAX)) {
    return FALSE;
  }

  Time->Year       = C.Year;
  Time->Month      = C.Month;
  Time->Day        = C.Day;
  Time->Hour       = C.Hour;
  Time->Minute     = C.Minute;
  Time->Second     = C.Second;
  Time->Pad1       = 0;
  Time->Nanosecond = (UINT32)((Frac * 1000000000ULL) / mSt.Freq);
  Time->TimeZone   = 0;          // UTC
  Time->Daylight   = 0;
  Time->Pad2       = 0;
  return TRUE;
}

STATIC
EFI_STATUS
EFIAPI
PipaGetTime (
  OUT EFI_TIME               *Time,
  OUT EFI_TIME_CAPABILITIES  *Capabilities OPTIONAL
  )
{
  EFI_TPL  OldTpl;
  BOOLEAN  Low;

  if (Time == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (!mAtRuntime) {
    OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
    gBS->RestoreTPL (OldTpl);
    Low = (BOOLEAN)(OldTpl <= TPL_CALLBACK);
    if (Low) {
      RefreshOffset ();
    }

    if (!mSnapTried) {
      TakeSnapshot ();
      if (Low) {
        WriteStatus ();
      }
    }
  }

  if (ComputeTime (Time)) {
    if (Capabilities != NULL) {
      Capabilities->Resolution = 1;
      Capabilities->Accuracy   = 50000000;    // 50 ppm, in ppm * 1e6
      Capabilities->SetsToZero = FALSE;
    }

    if (!mAtRuntime) {
      mSt.Calls++;
    }

    return EFI_SUCCESS;
  }

  if (!mAtRuntime) {
    mSt.Fallbacks++;
  }

  return mOrigGetTime (Time, Capabilities);
}

// ------------------------------------------------------------------ events
STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  RefreshOffset ();
  TakeSnapshot ();
  if (mSnapValid && !mOffsetValid) {
    mSt.State = StNoOffset;
  } else if (mSnapValid) {
    mSt.State = StOk;
  }

  mSt.Unix0 = (UINT64)mSt.Raw0 + mSt.Offset + PIPA_GPS_EPOCH_UNIX;
  WriteStatus ();
}

STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  TakeSnapshot ();       // MMIO only; no-op if already taken
  mAtRuntime = TRUE;
}

STATIC
VOID
EFIAPI
OnVirtualAddressChange (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gRT->ConvertPointer (0, (VOID **)&mOrigGetTime);
}

EFI_STATUS
EFIAPI
PipaRtcTimeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  ZeroMem (&mSt, sizeof (mSt));
  mSt.Magic   = SIGNATURE_32 ('P', 'R', 'T', 'T');
  mSt.Version = 1;
  mSt.Apid    = 0xFFFFFFFF;

  if ((gRT->GetTime == NULL) || (gRT->GetTime == PipaGetTime)) {
    WriteStatus ();
    return EFI_SUCCESS;
  }

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBootServices, NULL,
                               &gEfiEventExitBootServicesGuid, &mEbsEvent);
  if (EFI_ERROR (Status)) {
    WriteStatus ();
    return EFI_SUCCESS;
  }

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnVirtualAddressChange, NULL,
                               &gEfiEventVirtualAddressChangeGuid, &mVacEvent);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mEbsEvent);
    WriteStatus ();
    return EFI_SUCCESS;
  }

  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mRtbEvent);

  mOrigGetTime    = gRT->GetTime;
  gRT->GetTime    = PipaGetTime;
  gRT->Hdr.CRC32  = 0;
  gBS->CalculateCrc32 (&gRT->Hdr, gRT->Hdr.HeaderSize, &gRT->Hdr.CRC32);
  mSt.Hooked = 1;

  WriteStatus ();
  return EFI_SUCCESS;
}
