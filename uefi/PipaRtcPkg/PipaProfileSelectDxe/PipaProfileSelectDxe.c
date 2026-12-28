/** @file
  PipaProfileSelectDxe - choose which extra ACPI SSDTs this one image presents to the OS.

  Reads \EFI\pipa\profile.txt on the ESP (GPT partition GUID e8d1224a-8c92-48b2-98ee-1cd22c4dc192),
  READ-ONLY, once at ReadyToBoot, and installs the SSDTs of the chosen profile through
  EFI_ACPI_TABLE_PROTOCOL.InstallAcpiTable. The SSDT blobs are RAW sections of this driver's own FFS
  (instance 0 = PIPADSP0 / \_SB.DSPC, instance 1 = PIPAAUD0 / \_SB.AMPS).

  Profiles (v1, option (a): PipaVreg stays as in D2, PipaPcie is not part of this image):
    d2      (default)  no SSDT installed -> ACPI identical to image D2
    audio              + PIPADSP0                         (ACPI of r13a)
    pipaaw             + PIPADSP0 + PIPAAUD0              (ACPI of r13b)

  Rules:
    - Never writes anything: no file, no UEFI variable, no hardware register. No MMIO at all.
    - Any problem reading the choice (no ESP, no file, bad file) -> profile d2 (nothing installed), boot continues.
      Bad embedded AML -> that SSDT is skipped. For pipaaw, if the second table (PIPAAUD0) fails to install,
      the first one (PIPADSP0) stays installed, i.e. the result is equivalent to profile audio, not d2.
    - v2: if the ESP filesystem is not mounted yet at ReadyToBoot, ConnectController() is called on the BlockIo
      handle(s) of the ESP (GPT GUID match) ONLY (never ConnectAll) and the read is retried once.
    - Entry point always returns EFI_SUCCESS.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/AcpiTable.h>
#include <IndustryStandard/Acpi.h>

#include "PipaProfileParse.h"

#define PIPA_NSSDT  2

STATIC EFI_GUID  mEspGuid = {
  0xe8d1224a, 0x8c92, 0x48b2, { 0x98, 0xee, 0x1c, 0xd2, 0x2c, 0x4d, 0xc1, 0x92 }
};

STATIC CHAR16  mFilePath[] = L"\\EFI\\pipa\\profile.txt";

//
// Expected OEM Table IDs of the two embedded SSDTs.
//
STATIC CONST CHAR8  *mOemId[PIPA_NSSDT] = { "PIPADSP0", "PIPAAUD0" };

STATIC VOID     *mSsdt[PIPA_NSSDT];
STATIC UINTN    mSsdtSize[PIPA_NSSDT];
STATIC EFI_EVENT mReadyToBootEvent;
STATIC BOOLEAN  mDone = FALSE;

STATIC
BOOLEAN
IsGoodSsdt (
  IN CONST UINT8  *T,
  IN UINTN        Size,
  IN CONST CHAR8  *Oem
  )
{
  UINT8  Sum;
  UINTN  I;

  if ((T == NULL) || (Size < sizeof (EFI_ACPI_DESCRIPTION_HEADER)) || (Size > 0x1000)) {
    return FALSE;
  }

  if (*(CONST UINT32 *)T != EFI_ACPI_6_3_SECONDARY_SYSTEM_DESCRIPTION_TABLE_SIGNATURE) {
    return FALSE;
  }

  if (*(CONST UINT32 *)(T + 4) != (UINT32)Size) {
    return FALSE;
  }

  if (CompareMem (T + 16, Oem, 8) != 0) {
    return FALSE;
  }

  Sum = 0;
  for (I = 0; I < Size; I++) {
    Sum = (UINT8)(Sum + T[I]);
  }

  return Sum == 0;
}

STATIC
VOID
LoadOwnSsdts (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                     Status;
  EFI_LOADED_IMAGE_PROTOCOL      *LoadedImage;
  EFI_FIRMWARE_VOLUME2_PROTOCOL  *Fv;
  VOID                           *Raw;
  UINTN                          RawSize;
  UINT32                         AuthStatus;
  UINTN                          I;

  LoadedImage = NULL;
  Status      = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status) || (LoadedImage == NULL) || (LoadedImage->DeviceHandle == NULL)) {
    return;
  }

  Fv     = NULL;
  Status = gBS->HandleProtocol (LoadedImage->DeviceHandle, &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv);
  if (EFI_ERROR (Status) || (Fv == NULL)) {
    return;
  }

  for (I = 0; I < PIPA_NSSDT; I++) {
    Raw        = NULL;
    RawSize    = 0;
    AuthStatus = 0;
    Status     = Fv->ReadSection (Fv, &gEfiCallerIdGuid, EFI_SECTION_RAW, I, &Raw, &RawSize, &AuthStatus);
    if (EFI_ERROR (Status) || (Raw == NULL)) {
      continue;
    }

    if (IsGoodSsdt (Raw, RawSize, mOemId[I])) {
      mSsdt[I]     = Raw;
      mSsdtSize[I] = RawSize;
    } else {
      FreePool (Raw);
    }
  }
}

STATIC
BOOLEAN
HandleIsEsp (
  IN EFI_HANDLE  Handle
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  HARDDRIVE_DEVICE_PATH     *Hd;

  Dp = NULL;
  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) || (Dp == NULL)) {
    return FALSE;
  }

  while (!IsDevicePathEnd (Dp)) {
    if ((DevicePathType (Dp) == MEDIA_DEVICE_PATH) && (DevicePathSubType (Dp) == MEDIA_HARDDRIVE_DP) &&
        (DevicePathNodeLength (Dp) >= sizeof (HARDDRIVE_DEVICE_PATH)))
    {
      Hd = (HARDDRIVE_DEVICE_PATH *)Dp;
      if ((Hd->MBRType == MBR_TYPE_EFI_PARTITION_TABLE_HEADER) && (Hd->SignatureType == SIGNATURE_TYPE_GUID) &&
          (CompareMem (Hd->Signature, &mEspGuid, sizeof (EFI_GUID)) == 0))
      {
        return TRUE;
      }
    }

    Dp = NextDevicePathNode (Dp);
  }

  return FALSE;
}

//
// Reads profile.txt (READ mode only). Returns the parsed profile, PIPA_PROFILE_INVALID if the file
// is missing/unreadable/doubtful.
//
STATIC
INTN
ReadProfile (
  OUT BOOLEAN  *EspSeen
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINT8                            Buf[PIPA_PROFILE_MAX_FILE + 1];
  UINTN                            Size;
  INTN                             Result;

  Result   = PIPA_PROFILE_INVALID;
  *EspSeen = FALSE;
  Handles  = NULL;
  Count   = 0;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return Result;
  }

  for (I = 0; I < Count; I++) {
    if (!HandleIsEsp (Handles[I])) {
      continue;
    }

    Sfs = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) || (Sfs == NULL)) {
      continue;
    }

    *EspSeen = TRUE;

    Root = NULL;
    if (EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)) || (Root == NULL)) {
      continue;
    }

    File   = NULL;
    Status = Root->Open (Root, &File, mFilePath, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status) && (File != NULL)) {
      ZeroMem (Buf, sizeof (Buf));
      Size   = sizeof (Buf);
      Status = File->Read (File, &Size, Buf);
      File->Close (File);
      if (!EFI_ERROR (Status)) {
        Result = PipaProfileParse (Buf, Size);
      }
    }

    Root->Close (Root);
    break;     // one ESP only
  }

  FreePool (Handles);
  return Result;
}

//
// v2: the ESP filesystem may not be mounted yet at ReadyToBoot. Connect the drivers to the ESP BlockIo
// handle(s) only (device path has the HD node with the ESP GPT GUID). Never ConnectAll. Read-only.
//
STATIC
VOID
ConnectEsp (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       I;
  VOID        *Sfs;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles)) || (Handles == NULL)) {
    return;
  }

  for (I = 0; I < Count; I++) {
    if (!HandleIsEsp (Handles[I])) {
      continue;
    }

    Sfs = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, &Sfs))) {
      continue;     // already mounted
    }

    gBS->ConnectController (Handles[I], NULL, NULL, TRUE);
  }

  FreePool (Handles);
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS               Status;
  EFI_ACPI_TABLE_PROTOCOL  *Acpi;
  INTN                     Profile;
  UINTN                    Key;
  UINTN                    I;
  UINTN                    Want;
  BOOLEAN                  EspSeen;

  if (mDone) {
    return;
  }

  mDone = TRUE;

  EspSeen = FALSE;
  Profile = ReadProfile (&EspSeen);
  if (!EspSeen) {
    ConnectEsp ();
    Profile = ReadProfile (&EspSeen);      // retry once
  }

  if ((Profile == PIPA_PROFILE_INVALID) || (Profile == PIPA_PROFILE_D2)) {
    return;                 // d2: install nothing
  }

  Acpi   = NULL;
  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR (Status) || (Acpi == NULL)) {
    return;
  }

  Want = (Profile == PIPA_PROFILE_PIPAAW) ? 2 : 1;      // number of leading SSDTs
  for (I = 0; I < Want; I++) {
    if (mSsdt[I] == NULL) {
      break;
    }

    Key    = 0;
    Status = Acpi->InstallAcpiTable (Acpi, mSsdt[I], mSsdtSize[I], &Key);
    if (EFI_ERROR (Status)) {
      break;
    }
  }
}

EFI_STATUS
EFIAPI
PipaProfileSelectDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  LoadOwnSsdts (ImageHandle);
  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mReadyToBootEvent);
  return EFI_SUCCESS;
}
