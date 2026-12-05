/*
 * pipadsp_pepif.h -- CONTRACT (not implemented yet in either pipapep or pipadsp): how pipadsp asks pipapep for the LCX/LMX votes and
 * the AOP QMP load_state (the "single owner" decision, variant A). The owner of TCS0 APPS DRV2 (0x18220000) and of the QMP MSGRAM
 * (0x0C300000) is pipapep alone; pipadsp never maps these addresses.
 *
 * Obtaining it: IRP_MN_QUERY_INTERFACE to the pipapep PDO (like {a0e1dd36} in pipapep_qc.h:227-282), the GUID below, exact Size/Version.
 * No interface (an old pipapep build, or RpmhMode/AopMode do not allow writing) => the PIL gates give DSP_W_PEPIF, no start.
 *
 * pipapep semantics (aggregation -- DspVoteSet/DspVoteDrop from dspcore.h, verified by a host test):
 *   Vote(client, lcx, lmx): RPMh levels (cmd-db lcx.lvl/lmx.lvl), ceiling DSP_VOTE_MAX; pipapep writes to the TCS only if the maximum
 *       over the clients changed; returns STATUS_SUCCESS only after "done" from the RSC (readback), otherwise an error and holds nothing.
 *   Drop(client): the same with 0; pipapep itself drops all clients on D0Exit/shutdown/FailSafe.
 *   LoadState(client, on): QMP "{class: image, res: load_state, name: adsp|slpi, val: on|off}" -- only when the channel is free
 *       (QMP design notes, kept outside this repository), 1 s timeout, no retries.
 *   All functions -- PASSIVE_LEVEL only; above it -- STATUS_ACCESS_DENIED (like the pipapep_qc.h:204 stubs).
 * IPCC: the AOP doorbell (SEND_ID 0x0040800C <- 0) is rung by pipapep; the receive side of IPCC (ENABLE/CLEAR/RECV_ID, INTID 261) is
 * pipadsp's alone. Writing SEND_ID without reading state from two drivers is safe [judgement: a write-only register, no RMW].
 */
#ifndef PIPADSP_PEPIF_H
#define PIPADSP_PEPIF_H

/* {5ceceab2-bfcb-4dd7-9005-4cd61c200693} */
#define PIPADSP_PEPIF_GUID_INIT { 0x5ceceab2, 0xbfcb, 0x4dd7, { 0x90, 0x05, 0x4c, 0xd6, 0x1c, 0x20, 0x06, 0x93 } }
#define PIPADSP_PEPIF_VERSION 1

#define PIPADSP_CLIENT_ADSP 0
#define PIPADSP_CLIENT_SLPI 1

typedef NTSTATUS (*PIPADSP_PEP_VOTE)(PVOID Ctx, ULONG Client, ULONG Lcx, ULONG Lmx);
typedef NTSTATUS (*PIPADSP_PEP_DROP)(PVOID Ctx, ULONG Client);
typedef NTSTATUS (*PIPADSP_PEP_LOADSTATE)(PVOID Ctx, ULONG Client, BOOLEAN On);

typedef struct _PIPADSP_PEPIF {
    USHORT Size;                       /* sizeof(PIPADSP_PEPIF) */
    USHORT Version;                    /* PIPADSP_PEPIF_VERSION */
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PIPADSP_PEP_VOTE Vote;
    PIPADSP_PEP_DROP Drop;
    PIPADSP_PEP_LOADSTATE LoadState;
} PIPADSP_PEPIF;

#endif /* PIPADSP_PEPIF_H */
