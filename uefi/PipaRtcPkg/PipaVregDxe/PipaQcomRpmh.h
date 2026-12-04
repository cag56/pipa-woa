/** @file
  Minimal interop definitions for the Qualcomm RPMh and Command DB DXE protocols that are
  already present (as binaries RpmhDxe / CmdDbDxe) in the randomux69 pipa UEFI image.

  Only what PipaVregDxe calls is typed; the other slots are opaque pointers.
  Layout checked against the binaries in pipa_uefi-C (see README / uefi-d plan):
    RpmhDxe  .data 0xe0d8: Revision 0x10001 + exactly 24 function pointers
             slot 5  (0x16bc) create_handle(drv_id, name, *handle)
             slot 10 (0x1784) churn_all(handle, req_id)       - polling barrier
             slot 14 (0x17e4) issue_command_set(handle, *set, *req_id)
             slots 17/22/23 (read, barrier_all/single) return EFI_UNSUPPORTED
             command set = 0xCC bytes: set, num_commands (<= 16), reserved, 16 x {addr, data, completion}
    CmdDbDxe .data 0x6078: Revision 0x10000 + 8 function pointers
             slot 1 (0x1444) QueryAddr(This, res_id, *addr) - EFI_SUCCESS with *addr = 0 if unknown

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#ifndef PIPA_QCOM_RPMH_H_
#define PIPA_QCOM_RPMH_H_

#include <Uefi.h>
#include <Base.h>

#define PIPA_RPMH_PROTOCOL_GUID \
  { 0xe1d0b573, 0xf29f, 0x495d, { 0x93, 0x52, 0xca, 0x0d, 0xd4, 0x2a, 0x0a, 0x74 } }
#define PIPA_CMD_DB_PROTOCOL_GUID \
  { 0x1c34f691, 0xd33d, 0x4e14, { 0xb8, 0xf8, 0x32, 0xc6, 0xc0, 0x29, 0xe9, 0x5b } }

#define PIPA_RPMH_REVISION    0x0000000000010001ULL
#define PIPA_CMD_DB_REVISION  0x0000000000010000ULL

#define PIPA_RPMH_SET_ACTIVE  0
#define PIPA_RSC_DRV_HLOS     2      // APPS RSC DRV2, the same DRV Linux uses; UEFI RpmhDxe is configured for it
#define PIPA_RPMH_MAX_CMDS    16

typedef struct {
  UINT32    Address;
  UINT32    Data;
  UINT8     Completion;     // Qualcomm "boolean" (uint8)
  UINT8     Pad[3];
} PIPA_RPMH_COMMAND;

typedef struct {
  UINT32               Set;
  UINT32               NumCommands;
  UINT32               Reserved;
  PIPA_RPMH_COMMAND    Commands[PIPA_RPMH_MAX_CMDS];
} PIPA_RPMH_COMMAND_SET;

STATIC_ASSERT (sizeof (PIPA_RPMH_COMMAND) == 12, "rpmh_command_t is 12 bytes");
STATIC_ASSERT (OFFSET_OF (PIPA_RPMH_COMMAND_SET, Commands) == 0x0C, "commands at +0xC (RpmhDxe 0x3048)");
STATIC_ASSERT (sizeof (PIPA_RPMH_COMMAND_SET) == 0xCC, "rpmh_command_set_t is 0xCC bytes (RpmhDxe 0x30f4)");

typedef VOID *PIPA_RPMH_HANDLE;

typedef EFI_STATUS (EFIAPI *PIPA_RPMH_CREATE_HANDLE)(UINT32 DrvId, CONST CHAR8 *Name, PIPA_RPMH_HANDLE *Handle);
typedef EFI_STATUS (EFIAPI *PIPA_RPMH_CHURN_ALL)(PIPA_RPMH_HANDLE Handle, UINT32 ReqId);
typedef EFI_STATUS (EFIAPI *PIPA_RPMH_ISSUE_COMMAND_SET)(PIPA_RPMH_HANDLE Handle, PIPA_RPMH_COMMAND_SET *Set, UINT32 *ReqId);

typedef struct {
  UINT64                         Revision;
  VOID                           *Init;                     // 0
  VOID                           *IsDrvIdValid;             // 1
  VOID                           *TcsNumCmds;               // 2
  VOID                           *CreateHandleInternal;     // 3
  VOID                           *CreateHandleExplicit;     // 4
  PIPA_RPMH_CREATE_HANDLE        CreateHandle;              // 5
  VOID                           *InvalidateExplicitCmds;   // 6
  VOID                           *RegisterCompletionCb;     // 7
  VOID                           *DeleteHandle;             // 8
  VOID                           *FindResourceCommand;      // 9
  PIPA_RPMH_CHURN_ALL            ChurnAll;                  // 10
  VOID                           *ChurnSingle;              // 11
  VOID                           *FinishAmc;                // 12
  VOID                           *FinishSleepWakeAmc;       // 13
  PIPA_RPMH_ISSUE_COMMAND_SET    IssueCommandSet;           // 14
  VOID                           *InvalidateSleepCommand;   // 15
  VOID                           *InvalidateWakeCommand;    // 16
  VOID                           *IssueReadCommand;         // 17 (EFI_UNSUPPORTED in this build)
  VOID                           *IssueCommand;             // 18
  VOID                           *EnterSleep;               // 19
  VOID                           *ExitSleep;                // 20
  VOID                           *DeInit;                   // 21
  VOID                           *BarrierAll;               // 22 (EFI_UNSUPPORTED in this build)
  VOID                           *BarrierSingle;            // 23 (EFI_UNSUPPORTED in this build)
} PIPA_RPMH_PROTOCOL;

STATIC_ASSERT (OFFSET_OF (PIPA_RPMH_PROTOCOL, CreateHandle) == 8 + 5 * 8, "slot 5");
STATIC_ASSERT (OFFSET_OF (PIPA_RPMH_PROTOCOL, ChurnAll) == 8 + 10 * 8, "slot 10");
STATIC_ASSERT (OFFSET_OF (PIPA_RPMH_PROTOCOL, IssueCommandSet) == 8 + 14 * 8, "slot 14");
STATIC_ASSERT (sizeof (PIPA_RPMH_PROTOCOL) == 8 + 24 * 8, "24 slots");

typedef struct _PIPA_CMD_DB_PROTOCOL PIPA_CMD_DB_PROTOCOL;
typedef EFI_STATUS (EFIAPI *PIPA_CMD_DB_QUERY_ADDR)(PIPA_CMD_DB_PROTOCOL *This, CONST CHAR8 *ResId, UINT32 *Addr);

struct _PIPA_CMD_DB_PROTOCOL {
  UINT64                    Revision;
  VOID                      *Query;               // 0
  PIPA_CMD_DB_QUERY_ADDR    QueryAddr;            // 1
  VOID                      *QueryPriority;       // 2
  VOID                      *QueryPriorityResId;  // 3
  VOID                      *QueryVersion;        // 4
  VOID                      *QueryLen;            // 5
  VOID                      *QueryAuxData;        // 6
  VOID                      *QuerySlvId;          // 7
};

STATIC_ASSERT (OFFSET_OF (PIPA_CMD_DB_PROTOCOL, QueryAddr) == 16, "QueryAddr slot 1");

// cmd-db address: bits 19:16 = slave id (Linux cmd-db.h: ARC 3, VRM 4, BCM 5)
#define PIPA_CMD_DB_SLAVE_ID(a)  (((a) >> 16) & 0x7)
#define PIPA_CMD_DB_HW_VRM       4

// VRM register offsets and values (Linux drivers/regulator/qcom-rpmh-regulator.c)
#define PIPA_VRM_VOLTAGE   0x0      // millivolts
#define PIPA_VRM_ENABLE    0x4      // bit 0
#define PIPA_VRM_MODE      0x8
#define PIPA_PMIC5_LDO_MODE_HPM  7

#endif
