/** @file
  PipaRtcInfoDxe - publish the Qualcomm "RTCInfo" UEFI variable on Xiaomi Pad 6
  (pipa, SM8250) so that Windows' QcPmicApps8250 (_GRT of the ACPI000E TAD) can
  turn the raw PM8150 RTC counter into wall-clock time without a network.

  RTCInfo layout (12 bytes, vendor GUID 882f8c2b-9646-435f-8de5-f208ff80c1bd):
    [0:4] UINT32 LE  offset in seconds relative to the GPS epoch (1980-01-06)
    [4:6] INT16      informational, any value
    [6]   UINT8      valid flag, must be 1
    [7:12]           zero

  Sources, highest priority first:
    1. \EFI\pipa\RTCInfo.bin on any Simple File System volume:
       exactly 12 bytes, or 12 bytes followed by their CRC32 (UINT32 LE).
    2. EFI_SECTION_RAW of this driver's own FFS file (12 bytes), optional
       default baked into the firmware image at patch time.

  Rules:
    - Never touches PMIC/SPMI or any other hardware.
    - Never blocks boot: every failure is only recorded.
    - Entry point always returns EFI_SUCCESS (callbacks must stay resident).
    - Diagnostics: volatile variable "PipaRtcInfoStatus" (BS|RT),
      vendor GUID 7b8a8f32-231d-4d66-9fcf-1c752ca3d089, layout PIPA_RTC_STATUS.

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/SimpleFileSystem.h>

#define RTCINFO_SIZE        12
#define RTCINFO_ATTRIBUTES  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#define STATUS_ATTRIBUTES   (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)

#define PIPA_SRC_NONE       0
#define PIPA_SRC_DEFAULT    1
#define PIPA_SRC_FILE       2

STATIC EFI_GUID  mRtcInfoGuid = {
  0x882f8c2b, 0x9646, 0x435f, { 0x8d, 0xe5, 0xf2, 0x08, 0xff, 0x80, 0xc1, 0xbd }
};

STATIC EFI_GUID  mPipaStatusGuid = {
  0x7b8a8f32, 0x231d, 0x4d66, { 0x9f, 0xcf, 0x1c, 0x75, 0x2c, 0xa3, 0xd0, 0x89 }
};

STATIC CHAR16  mRtcInfoName[] = L"RTCInfo";
STATIC CHAR16  mStatusName[]  = L"PipaRtcInfoStatus";
STATIC CHAR16  mFilePath[]    = L"\\EFI\\pipa\\RTCInfo.bin";

#pragma pack(1)
typedef struct {
  UINT32    Magic;            // SIGNATURE_32('P','R','T','C')
  UINT32    Version;          // 1
  UINT32    Source;           // PIPA_SRC_*
  UINT32    DefaultRejected;  // 1 = RAW default present but invalid
  UINT32    FsSeen;           // volume inspections
  UINT32    FileFound;        // RTCInfo.bin files opened
  UINT32    FileRejected;     // files with bad size/content/CRC
  UINT32    ReadyToBootSeen;  // ReadyToBoot signals
  UINT64    LastSetStatus;    // EFI_STATUS of the last SetVariable(RTCInfo)
  UINT8     Applied[RTCINFO_SIZE];
} PIPA_RTC_STATUS;
#pragma pack()

STATIC PIPA_RTC_STATUS  mStatus;
STATIC BOOLEAN          mFileApplied = FALSE;
STATIC EFI_EVENT        mReadyToBootEvent;
STATIC EFI_EVENT        mFsEvent;
STATIC VOID             *mFsRegistration;

STATIC
VOID
WriteStatus (
  VOID
  )
{
  gRT->SetVariable (mStatusName, &mPipaStatusGuid, STATUS_ATTRIBUTES, sizeof (mStatus), &mStatus);
}

STATIC
BOOLEAN
IsValidRtcInfo (
  IN CONST UINT8  *Data,
  IN UINTN        Size
  )
{
  UINTN  Index;

  if ((Data == NULL) || (Size != RTCINFO_SIZE)) {
    return FALSE;
  }

  if (Data[6] != 1) {
    return FALSE;
  }

  for (Index = 7; Index < RTCINFO_SIZE; Index++) {
    if (Data[Index] != 0) {
      return FALSE;
    }
  }

  if (ReadUnaligned32 ((CONST UINT32 *)Data) == 0) {
    return FALSE;
  }

  return TRUE;
}

STATIC
EFI_STATUS
ApplyRtcInfo (
  IN CONST UINT8  *Data,
  IN UINT32       Source
  )
{
  EFI_STATUS  Status;
  UINT8       Current[RTCINFO_SIZE * 2];
  UINTN       Size;
  UINT32      Attributes;

  Size       = sizeof (Current);
  Attributes = 0;
  Status     = gRT->GetVariable (mRtcInfoName, &mRtcInfoGuid, &Attributes, &Size, Current);
  if (!EFI_ERROR (Status) && (Size == RTCINFO_SIZE) && (Attributes == RTCINFO_ATTRIBUTES) &&
      (CompareMem (Current, Data, RTCINFO_SIZE) == 0))
  {
    Status = EFI_SUCCESS;
  } else {
    if (Status != EFI_NOT_FOUND) {
      //
      // Exists with other content/size/attributes: delete first, otherwise
      // SetVariable fails on an attribute mismatch.
      //
      gRT->SetVariable (mRtcInfoName, &mRtcInfoGuid, 0, 0, NULL);
    }

    Status = gRT->SetVariable (mRtcInfoName, &mRtcInfoGuid, RTCINFO_ATTRIBUTES, RTCINFO_SIZE, (VOID *)Data);
  }

  mStatus.LastSetStatus = (UINT64)Status;
  if (!EFI_ERROR (Status)) {
    mStatus.Source = Source;
    CopyMem (mStatus.Applied, Data, RTCINFO_SIZE);
  }

  WriteStatus ();
  return Status;
}

STATIC
VOID
TryFileSystem (
  IN EFI_HANDLE  Handle
  )
{
  EFI_STATUS                       Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINT8                            Buffer[32];
  UINTN                            Size;
  UINT32                           Crc;

  if (mFileApplied) {
    return;
  }

  Status = gBS->HandleProtocol (Handle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
  if (EFI_ERROR (Status) || (Sfs == NULL)) {
    return;
  }

  Root   = NULL;
  Status = Sfs->OpenVolume (Sfs, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return;
  }

  mStatus.FsSeen++;

  File   = NULL;
  Status = Root->Open (Root, &File, mFilePath, EFI_FILE_MODE_READ, 0);
  if (!EFI_ERROR (Status) && (File != NULL)) {
    mStatus.FileFound++;
    ZeroMem (Buffer, sizeof (Buffer));
    Size   = sizeof (Buffer);
    Status = File->Read (File, &Size, Buffer);
    File->Close (File);

    if (!EFI_ERROR (Status) && (Size == RTCINFO_SIZE + sizeof (UINT32))) {
      Crc = 0;
      if (EFI_ERROR (gBS->CalculateCrc32 (Buffer, RTCINFO_SIZE, &Crc)) ||
          (Crc != ReadUnaligned32 ((CONST UINT32 *)(Buffer + RTCINFO_SIZE))))
      {
        Size = 0;
      } else {
        Size = RTCINFO_SIZE;
      }
    }

    if (!EFI_ERROR (Status) && IsValidRtcInfo (Buffer, Size)) {
      if (!EFI_ERROR (ApplyRtcInfo (Buffer, PIPA_SRC_FILE))) {
        mFileApplied = TRUE;
      }
    } else {
      mStatus.FileRejected++;
      WriteStatus ();
    }
  }

  Root->Close (Root);
}

STATIC
VOID
EFIAPI
OnFileSystem (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;
  UINTN       Size;

  for ( ; ;) {
    Size   = sizeof (Handle);
    Status = gBS->LocateHandle (ByRegisterNotify, NULL, mFsRegistration, &Size, &Handle);
    if (EFI_ERROR (Status)) {
      break;
    }

    TryFileSystem (Handle);
  }
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;

  mStatus.ReadyToBootSeen++;
  if (!mFileApplied) {
    Handles = NULL;
    Count   = 0;
    Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
    if (!EFI_ERROR (Status) && (Handles != NULL)) {
      for (Index = 0; (Index < Count) && !mFileApplied; Index++) {
        TryFileSystem (Handles[Index]);
      }

      FreePool (Handles);
    }
  }

  WriteStatus ();
}

EFI_STATUS
EFIAPI
PipaRtcInfoDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                     Status;
  EFI_LOADED_IMAGE_PROTOCOL      *LoadedImage;
  EFI_FIRMWARE_VOLUME2_PROTOCOL  *Fv;
  VOID                           *Raw;
  UINTN                          RawSize;
  UINT32                         AuthStatus;

  ZeroMem (&mStatus, sizeof (mStatus));
  mStatus.Magic         = SIGNATURE_32 ('P', 'R', 'T', 'C');
  mStatus.Version       = 1;
  mStatus.Source        = PIPA_SRC_NONE;
  mStatus.LastSetStatus = (UINT64)EFI_NOT_STARTED;

  //
  // 1. Optional default from the RAW section of our own FFS file.
  //
  LoadedImage = NULL;
  Status      = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (!EFI_ERROR (Status) && (LoadedImage != NULL) && (LoadedImage->DeviceHandle != NULL)) {
    Fv     = NULL;
    Status = gBS->HandleProtocol (LoadedImage->DeviceHandle, &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv);
    if (!EFI_ERROR (Status) && (Fv != NULL)) {
      Raw        = NULL;
      RawSize    = 0;
      AuthStatus = 0;
      Status     = Fv->ReadSection (Fv, &gEfiCallerIdGuid, EFI_SECTION_RAW, 0, &Raw, &RawSize, &AuthStatus);
      if (!EFI_ERROR (Status) && (Raw != NULL)) {
        if (IsValidRtcInfo (Raw, RawSize)) {
          ApplyRtcInfo (Raw, PIPA_SRC_DEFAULT);
        } else {
          mStatus.DefaultRejected = 1;
        }

        FreePool (Raw);
      }
    }
  }

  //
  // 2. File on a FAT volume: every new volume (protocol notify) and a full
  //    rescan at ReadyToBoot. Both run at TPL_CALLBACK, where EFI_FILE_PROTOCOL
  //    is allowed by the UEFI specification.
  //
  mFsEvent = EfiCreateProtocolNotifyEvent (
               &gEfiSimpleFileSystemProtocolGuid,
               TPL_CALLBACK,
               OnFileSystem,
               NULL,
               &mFsRegistration
               );

  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mReadyToBootEvent);

  WriteStatus ();
  return EFI_SUCCESS;
}
