// SPDX-License-Identifier: MIT
/* the few KMDF calls of pipabl.c, one device, one lock */
#pragma once
typedef void *WDFDEVICE, *WDFWAITLOCK, *WDFKEY, *WDFCMRESLIST, *WDFQUEUE, *WDFREQUEST, *WDFDRIVER; typedef void *PWDFDEVICE_INIT;
typedef int WDF_POWER_DEVICE_STATE;
#define WdfPowerDeviceD3Final 9
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define WDF_NO_HANDLE NULL
#define PLUGPLAY_REGKEY_DEVICE 1
#define KEY_READ 1
#define KEY_SET_VALUE 2
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(T, N) static T g_ctx; static T *N(WDFDEVICE d) { (void)d; return &g_ctx; }
typedef NTSTATUS EVT_WDF_DRIVER_DEVICE_ADD(WDFDRIVER, PWDFDEVICE_INIT);
typedef NTSTATUS EVT_WDF_DEVICE_PREPARE_HARDWARE(WDFDEVICE, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_RELEASE_HARDWARE(WDFDEVICE, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT(WDFDEVICE);
typedef NTSTATUS EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND(WDFDEVICE); typedef NTSTATUS EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART(WDFDEVICE);
typedef NTSTATUS EVT_WDF_DEVICE_D0_ENTRY(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef VOID EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP(WDFDEVICE);
typedef VOID EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL(WDFQUEUE, WDFREQUEST, size_t, size_t, ULONG);
typedef struct { void *EvtDevicePrepareHardware, *EvtDeviceReleaseHardware, *EvtDeviceSelfManagedIoInit, *EvtDeviceD0Entry, *EvtDeviceSelfManagedIoCleanup, *EvtDeviceSelfManagedIoSuspend; EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART *EvtDeviceSelfManagedIoRestart; } WDF_PNPPOWER_EVENT_CALLBACKS;
typedef struct { int ExecutionLevel; void *ParentObject; } WDF_OBJECT_ATTRIBUTES;
typedef void *WDFTIMER; typedef VOID EVT_WDF_TIMER(WDFTIMER); typedef struct { EVT_WDF_TIMER *EvtTimerFunc; ULONG Period; BOOLEAN AutomaticSerialization; } WDF_TIMER_CONFIG;
#define WDF_TIMER_CONFIG_INIT(t, f) (memset(t, 0, sizeof(*(t))), (t)->EvtTimerFunc = (f), (t)->AutomaticSerialization = TRUE)
#define WDF_REL_TIMEOUT_IN_MS(ms) (-10000LL * (ms))
#define WdfTimerGetParentObject(t) ((void *)1)
typedef void *WDFWORKITEM; typedef VOID EVT_WDF_WORKITEM(WDFWORKITEM); typedef struct { EVT_WDF_WORKITEM *EvtWorkItemFunc; BOOLEAN AutomaticSerialization; } WDF_WORKITEM_CONFIG;
#define WDF_WORKITEM_CONFIG_INIT(w, f) (memset(w, 0, sizeof(*(w))), (w)->EvtWorkItemFunc = (f), (w)->AutomaticSerialization = TRUE)
#define WdfWorkItemGetParentObject(w) ((void *)1)
NTSTATUS WdfWorkItemCreate(WDF_WORKITEM_CONFIG *w, WDF_OBJECT_ATTRIBUTES *a, WDFWORKITEM *h); void WdfWorkItemEnqueue(WDFWORKITEM w); void WdfWorkItemFlush(WDFWORKITEM w);
typedef struct { void *EvtIoDeviceControl; int PowerManaged; } WDF_IO_QUEUE_CONFIG;
typedef struct { int x; } WDF_DRIVER_CONFIG;
#define WDF_PNPPOWER_EVENT_CALLBACKS_INIT(p) memset(p, 0, sizeof(*(p)))
static WDF_PNPPOWER_EVENT_CALLBACKS g_pnp;
#define WdfDeviceInitSetPnpPowerEventCallbacks(i, p) (g_pnp = *(p))
#define WdfDeviceInitSetDeviceType(i, t) (void)0
#define WDF_OBJECT_ATTRIBUTES_INIT(a) memset(a, 0, sizeof(*(a)))
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, T) memset(a, 0, sizeof(*(a)))
#define WdfExecutionLevelPassive 2
#define WdfFalse 0
#define WdfIoQueueDispatchSequential 1
#define WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(q, t) memset(q, 0, sizeof(*(q)))
#define WDF_DRIVER_CONFIG_INIT(c, a) (void)(a)
#define WdfDeviceCreate(i, a, d) (*(d) = (void *)1, 0)
#define WdfWaitLockCreate(a, l) (*(l) = (void *)2, 0)
#define WdfIoQueueCreate(d, c, a, q) 0
#define WdfDeviceCreateSymbolicLink(d, l) 0
#define WdfDeviceCreateDeviceInterface(d, g, r) 0
#define WdfDriverCreate(d, r, a, c, h) 0
#define WdfIoQueueGetDevice(q) ((void *)1)
#define WdfDeviceWdmGetDeviceObject(d) ((void *)3)
NTSTATUS WdfTimerCreate(WDF_TIMER_CONFIG *t, WDF_OBJECT_ATTRIBUTES *a, WDFTIMER *h); BOOLEAN WdfTimerStart(WDFTIMER t, LONGLONG due); BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait);
void WdfWaitLockAcquire(WDFWAITLOCK l, void *t); void WdfWaitLockRelease(WDFWAITLOCK l);
NTSTATUS WdfDeviceOpenRegistryKey(WDFDEVICE d, ULONG w, ULONG a, void *at, WDFKEY *k); void WdfRegistryClose(WDFKEY k);
NTSTATUS WdfRegistryAssignULong(WDFKEY k, UNICODE_STRING *n, ULONG v); NTSTATUS WdfRegistryQueryULong(WDFKEY k, UNICODE_STRING *n, ULONG *v);
ULONG WdfCmResourceListGetCount(WDFCMRESLIST l); PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST l, ULONG i);
NTSTATUS WdfRequestRetrieveOutputBuffer(WDFREQUEST r, size_t n, PVOID *b, size_t *l); NTSTATUS WdfRequestRetrieveInputBuffer(WDFREQUEST r, size_t n, PVOID *b, size_t *l);
void WdfRequestCompleteWithInformation(WDFREQUEST r, NTSTATUS s, size_t i);
