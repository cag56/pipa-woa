/* fk_dxgk.c - the part of dxgkrnl that this driver talks to: DxgkInitialize, the callbacks, one VidPn with one path 0 -> 0 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include "fk.h"

DRIVER_INITIALIZATION_DATA g_FkDdi; ULONG g_FkInits, g_FkVsyncs, g_FkCompleted, g_FkPinnedHz = 120, g_FkRates[32], g_FkRateCount;
DXGK_DISPLAY_INFORMATION g_FkPost;
static D3DKMDT_VIDPN_TARGET_MODE g_Target; static D3DKMDT_VIDPN_SOURCE_MODE g_Source; static D3DKMDT_MONITOR_SOURCE_MODE g_Mode; static D3DKMDT_VIDPN_PRESENT_PATH g_Path;

NTSTATUS DxgkInitialize(PDRIVER_OBJECT d, PUNICODE_STRING r, PDRIVER_INITIALIZATION_DATA i) { UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(r); g_FkDdi = *i; g_FkInits++; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY Sync(HANDLE h, PKSYNCHRONIZE_ROUTINE f, PVOID c, ULONG m, PBOOLEAN ret)
{
    KIRQL old;
    UNREFERENCED_PARAMETER(h); UNREFERENCED_PARAMETER(m);
    if (KeGetCurrentIrql() > DISPATCH_LEVEL) FAIL("DxgkCbSynchronizeExecution at IRQL %u", KeGetCurrentIrql());
    if (g_FkSyncFails) return STATUS_UNSUCCESSFUL;
    KeRaiseIrql(11, &old); *ret = f(c); KeLowerIrql(old); return STATUS_SUCCESS;
}
static BOOLEAN g_DpcWanted; static KDPC g_DxgkDpc;
static KDEFERRED_ROUTINE DxgkDpc;
static VOID DxgkDpc(PKDPC d, PVOID c, PVOID a, PVOID b) { UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(b); g_DpcWanted = FALSE; }
static BOOLEAN APIENTRY QueueDpc(HANDLE h) { UNREFERENCED_PARAMETER(h); if (g_DpcWanted) return FALSE; g_DpcWanted = TRUE; if (g_DxgkDpc.DeferredRoutine == NULL) KeInitializeDpc(&g_DxgkDpc, DxgkDpc, NULL); return KeInsertQueueDpc(&g_DxgkDpc, NULL, NULL); }
static VOID APIENTRY Notify(HANDLE h, DXGKARGCB_NOTIFY_INTERRUPT_DATA *d)
{
    UNREFERENCED_PARAMETER(h);
    if (KeGetCurrentIrql() < DISPATCH_LEVEL) FAIL("DxgkCbNotifyInterrupt at IRQL %u", KeGetCurrentIrql());
    if (d->InterruptType == DXGK_INTERRUPT_CRTC_VSYNC || d->InterruptType == DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY || d->InterruptType == DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2) g_FkVsyncs++;
    if (d->InterruptType == DXGK_INTERRUPT_DMA_COMPLETED) g_FkCompleted++;
}
static VOID APIENTRY NotifyDpc(HANDLE h) { UNREFERENCED_PARAMETER(h); }
static NTSTATUS APIENTRY DeviceInfo(HANDLE h, PDXGK_DEVICE_INFO i) { UNREFERENCED_PARAMETER(h); RtlZeroMemory(i, sizeof(*i)); i->SystemMemorySize.QuadPart = 0x180000000ll; i->HighestPhysicalAddress.QuadPart = 0x27FFFFFFFll; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY Child(HANDLE h, PDXGK_CHILD_STATUS s) { UNREFERENCED_PARAMETER(h); UNREFERENCED_PARAMETER(s); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY Post(HANDLE h, PDXGK_DISPLAY_INFORMATION d) { UNREFERENCED_PARAMETER(h); *d = g_FkPost; return STATUS_SUCCESS; }
static VOID APIENTRY FState(HANDLE h, UINT c) { UNREFERENCED_PARAMETER(h); UNREFERENCED_PARAMETER(c); }
static PVOID APIENTRY HandleData(const DXGKARGCB_GETHANDLEDATA *g) { return (PVOID)(ULONG_PTR)g->hObject; }
static PVOID APIENTRY HandleTake(const DXGKARGCB_GETHANDLEDATA *g, PDXGKARG_RELEASE_HANDLE r) { *r = (PVOID)1; return (PVOID)(ULONG_PTR)g->hObject; }
static VOID APIENTRY HandleGive(DXGKARGCB_RELEASEHANDLEDATA d) { UNREFERENCED_PARAMETER(d); }

/* the VidPn */
static VOID Rate(const D3DKMDT_VIDEO_SIGNAL_INFO *v) { if (g_FkRateCount == RTL_NUMBER_OF(g_FkRates)) FAIL("too many modes"); g_FkRates[g_FkRateCount++] = v->VSyncFreq.Numerator / v->VSyncFreq.Denominator; }
static NTSTATUS APIENTRY TNew(const D3DKMDT_HVIDPNTARGETMODESET s, D3DKMDT_VIDPN_TARGET_MODE **m) { UNREFERENCED_PARAMETER(s); RtlZeroMemory(&g_Target, sizeof(g_Target)); *m = &g_Target; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY TAdd(D3DKMDT_HVIDPNTARGETMODESET s, D3DKMDT_VIDPN_TARGET_MODE *const m) { UNREFERENCED_PARAMETER(s); Rate(&m->VideoSignalInfo); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY TPinned(const D3DKMDT_HVIDPNTARGETMODESET s, const D3DKMDT_VIDPN_TARGET_MODE **m)
{
    UNREFERENCED_PARAMETER(s); *m = NULL;
    if (g_FkPinnedHz == 0) return STATUS_GRAPHICS_MODE_NOT_PINNED;
    RtlZeroMemory(&g_Target, sizeof(g_Target)); g_Target.VideoSignalInfo.VSyncFreq.Numerator = g_FkPinnedHz; g_Target.VideoSignalInfo.VSyncFreq.Denominator = 1;
    g_Target.VideoSignalInfo.ActiveSize.cx = 1800; g_Target.VideoSignalInfo.ActiveSize.cy = 2880; *m = &g_Target; return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY TGive(const D3DKMDT_HVIDPNTARGETMODESET s, const D3DKMDT_VIDPN_TARGET_MODE *const m) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(m); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY TPin(D3DKMDT_HVIDPNTARGETMODESET s, const D3DKMDT_VIDEO_PRESENT_TARGET_MODE_ID i) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(i); return STATUS_SUCCESS; }
static const DXGK_VIDPNTARGETMODESET_INTERFACE kTarget = { .pfnAcquirePinnedModeInfo = TPinned, .pfnReleaseModeInfo = TGive, .pfnCreateNewModeInfo = TNew, .pfnAddMode = TAdd, .pfnPinMode = TPin };
static NTSTATUS APIENTRY SNew(const D3DKMDT_HVIDPNSOURCEMODESET s, D3DKMDT_VIDPN_SOURCE_MODE **m) { UNREFERENCED_PARAMETER(s); RtlZeroMemory(&g_Source, sizeof(g_Source)); *m = &g_Source; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY SAdd(D3DKMDT_HVIDPNSOURCEMODESET s, D3DKMDT_VIDPN_SOURCE_MODE *const m) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(m); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY SPinned(const D3DKMDT_HVIDPNSOURCEMODESET s, const D3DKMDT_VIDPN_SOURCE_MODE **m)
{
    UNREFERENCED_PARAMETER(s); RtlZeroMemory(&g_Source, sizeof(g_Source)); g_Source.Type = D3DKMDT_RMT_GRAPHICS;
    g_Source.Format.Graphics.PrimSurfSize.cx = 1800; g_Source.Format.Graphics.PrimSurfSize.cy = 2880; *m = &g_Source; return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY SGive(const D3DKMDT_HVIDPNSOURCEMODESET s, const D3DKMDT_VIDPN_SOURCE_MODE *const m) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(m); return STATUS_SUCCESS; }
static const DXGK_VIDPNSOURCEMODESET_INTERFACE kSource = { .pfnAcquirePinnedModeInfo = SPinned, .pfnReleaseModeInfo = SGive, .pfnCreateNewModeInfo = SNew, .pfnAddMode = SAdd };
static NTSTATUS APIENTRY PFirst(const D3DKMDT_HVIDPNTOPOLOGY t, const D3DKMDT_VIDPN_PRESENT_PATH **p)
{
    UNREFERENCED_PARAMETER(t); RtlZeroMemory(&g_Path, sizeof(g_Path)); g_Path.ContentTransformation.Rotation = D3DKMDT_VPPR_IDENTITY; g_Path.ContentTransformation.Scaling = D3DKMDT_VPPS_IDENTITY;
    g_Path.GammaRamp.Type = D3DDDI_GAMMARAMP_UNINITIALIZED; *p = &g_Path; return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY PNext(const D3DKMDT_HVIDPNTOPOLOGY t, const D3DKMDT_VIDPN_PRESENT_PATH *const a, const D3DKMDT_VIDPN_PRESENT_PATH **p) { UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(a); *p = NULL; return STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET; }
static NTSTATUS APIENTRY PGive(const D3DKMDT_HVIDPNTOPOLOGY t, const D3DKMDT_VIDPN_PRESENT_PATH *const p) { UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(p); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY PUpdate(D3DKMDT_HVIDPNTOPOLOGY t, const D3DKMDT_VIDPN_PRESENT_PATH *const p) { UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(p); return STATUS_SUCCESS; }
static const DXGK_VIDPNTOPOLOGY_INTERFACE kTopology = { .pfnAcquireFirstPathInfo = PFirst, .pfnAcquireNextPathInfo = PNext, .pfnReleasePathInfo = PGive, .pfnUpdatePathSupportInfo = PUpdate };
static NTSTATUS APIENTRY VTopology(const D3DKMDT_HVIDPN v, D3DKMDT_HVIDPNTOPOLOGY *t, const DXGK_VIDPNTOPOLOGY_INTERFACE **i) { UNREFERENCED_PARAMETER(v); *t = (D3DKMDT_HVIDPNTOPOLOGY)&g_Path; *i = &kTopology; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VTarget(const D3DKMDT_HVIDPN v, const D3DDDI_VIDEO_PRESENT_TARGET_ID n, D3DKMDT_HVIDPNTARGETMODESET *s, const DXGK_VIDPNTARGETMODESET_INTERFACE **i) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); *s = (D3DKMDT_HVIDPNTARGETMODESET)&g_Target; *i = &kTarget; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VTargetGive(const D3DKMDT_HVIDPN v, const D3DKMDT_HVIDPNTARGETMODESET s) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(s); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VTargetSet(D3DKMDT_HVIDPN v, const D3DDDI_VIDEO_PRESENT_TARGET_ID n, const D3DKMDT_HVIDPNTARGETMODESET s) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(s); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VSource(const D3DKMDT_HVIDPN v, const D3DDDI_VIDEO_PRESENT_SOURCE_ID n, D3DKMDT_HVIDPNSOURCEMODESET *s, const DXGK_VIDPNSOURCEMODESET_INTERFACE **i) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); *s = (D3DKMDT_HVIDPNSOURCEMODESET)&g_Source; *i = &kSource; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VSourceGive(const D3DKMDT_HVIDPN v, const D3DKMDT_HVIDPNSOURCEMODESET s) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(s); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY VSourceSet(D3DKMDT_HVIDPN v, const D3DDDI_VIDEO_PRESENT_SOURCE_ID n, const D3DKMDT_HVIDPNSOURCEMODESET s) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(s); return STATUS_SUCCESS; }
static const DXGK_VIDPN_INTERFACE kVidPn = { .Version = DXGK_VIDPN_INTERFACE_VERSION_V1, .pfnGetTopology = VTopology,
    .pfnAcquireSourceModeSet = VSource, .pfnReleaseSourceModeSet = VSourceGive, .pfnCreateNewSourceModeSet = VSource, .pfnAssignSourceModeSet = VSourceSet,
    .pfnAcquireTargetModeSet = VTarget, .pfnReleaseTargetModeSet = VTargetGive, .pfnCreateNewTargetModeSet = VTarget, .pfnAssignTargetModeSet = VTargetSet };
static NTSTATUS APIENTRY VidPn(const D3DKMDT_HVIDPN v, const DXGK_VIDPN_INTERFACE_VERSION n, const DXGK_VIDPN_INTERFACE **i) { UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); *i = &kVidPn; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY MNew(const D3DKMDT_HMONITORSOURCEMODESET s, D3DKMDT_MONITOR_SOURCE_MODE **m) { UNREFERENCED_PARAMETER(s); RtlZeroMemory(&g_Mode, sizeof(g_Mode)); *m = &g_Mode; return STATUS_SUCCESS; }
static NTSTATUS APIENTRY MAdd(const D3DKMDT_HMONITORSOURCEMODESET s, D3DKMDT_MONITOR_SOURCE_MODE *const m) { UNREFERENCED_PARAMETER(s); Rate(&m->VideoSignalInfo); return STATUS_SUCCESS; }
static NTSTATUS APIENTRY MGive(const D3DKMDT_HMONITORSOURCEMODESET s, const D3DKMDT_MONITOR_SOURCE_MODE *const m) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(m); return STATUS_SUCCESS; }
const DXGK_MONITORSOURCEMODESET_INTERFACE g_FkMonitor = { .pfnCreateNewModeInfo = MNew, .pfnAddMode = MAdd, .pfnReleaseModeInfo = MGive };

DXGKRNL_INTERFACE g_FkDxgk = { .Size = sizeof(DXGKRNL_INTERFACE), .Version = DXGKDDI_INTERFACE_VERSION, .DeviceHandle = (HANDLE)0x1234,
    .DxgkCbGetDeviceInformation = DeviceInfo, .DxgkCbIndicateChildStatus = Child, .DxgkCbQueueDpc = QueueDpc, .DxgkCbSynchronizeExecution = Sync, .DxgkCbGetHandleData = HandleData,
    .DxgkCbNotifyInterrupt = Notify, .DxgkCbNotifyDpc = NotifyDpc, .DxgkCbQueryVidPnInterface = VidPn, .DxgkCbAcquirePostDisplayOwnership = Post,
    .DxgkCbCompleteFStateTransition = FState, .DxgkCbAcquireHandleData = HandleTake, .DxgkCbReleaseHandleData = HandleGive };
