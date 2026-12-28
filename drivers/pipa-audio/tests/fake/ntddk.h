/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ntddk.h -- host stand-in for the few kernel names of elish_sound.c / elish_adsp.c (Linux, clang -fshort-wchar).
 * Threads are coroutines on a virtual clock (sound_test.c), so every run is the same. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
typedef void VOID, *PVOID, *HANDLE; typedef unsigned char UCHAR, BOOLEAN, KIRQL; typedef unsigned short USHORT, WCHAR; typedef unsigned int ULONG, *PULONG, ACCESS_MASK;
typedef int LONG, NTSTATUS; typedef long long LONGLONG; typedef long long LONG64; typedef size_t SIZE_T; typedef unsigned long long ULONGLONG;
typedef union { struct { ULONG LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING; typedef const UNICODE_STRING *PCUNICODE_STRING;
typedef struct { HANDLE root; PUNICODE_STRING name; } OBJECT_ATTRIBUTES;
typedef struct { ULONG TitleIndex, Type, DataLength; UCHAR Data[1]; } KEY_VALUE_PARTIAL_INFORMATION;
typedef int KEY_INFORMATION_CLASS;
#define TRUE 1
#define FALSE 0
#define NTAPI
#define NTSYSAPI
#define __inline inline
#define DECLSPEC_ALIGN(n) __attribute__((aligned(n)))
#define FIELD_OFFSET(t, f) ((LONG)offsetof(t, f))
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 0x102
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001)
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034)
#define STATUS_OBJECT_PATH_NOT_FOUND ((NTSTATUS)0xC000003A)
#define STATUS_OBJECT_TYPE_MISMATCH ((NTSTATUS)0xC0000024)
#define KeyValuePartialInformation 2
#define REG_DWORD 4
#define REG_OPTION_VOLATILE 1
#define REG_OPTION_NON_VOLATILE 0
#define REG_CREATED_NEW_KEY 1
#define OBJ_KERNEL_HANDLE 0x200
#define OBJ_CASE_INSENSITIVE 0x40
#define KEY_READ 1
#define KEY_QUERY_VALUE 1
#define KEY_SET_VALUE 2
#define KEY_CREATE_SUB_KEY 4
#define DELETE 0x10000
#define THREAD_ALL_ACCESS 0x1fffff
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
#define LOW_REALTIME_PRIORITY 16
#define IO_NO_INCREMENT 0
#define POOL_FLAG_NON_PAGED 0x40ULL
#define _ARM64_BARRIER_SY 15
enum { Executive }; enum { KernelMode }; enum { NotificationEvent, SynchronizationEvent }; enum { MmNonCached, MmCached, MmWriteCombined };
#define RtlZeroMemory(d, n) memset((d), 0, (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
static inline SIZE_T RtlCompareMemory(const void *a, const void *b, SIZE_T n) { SIZE_T i = 0; while (i < n && ((const char *)a)[i] == ((const char *)b)[i]) i++; return i; }
/* objects: kind first, so one wait serves all */
typedef struct { int kind, count; void *owner; } KMUTEX; typedef struct { int kind, set, autoreset; } KEVENT, *PKEVENT; typedef struct co CO, *PETHREAD;
typedef int KSPIN_LOCK; typedef struct { int held; } FAST_MUTEX;
extern void *PsThreadType_obj; typedef void *POBJECT_TYPE; extern POBJECT_TYPE *PsThreadType;
void KeInitializeMutex(KMUTEX *, ULONG); LONG KeReleaseMutex(KMUTEX *, BOOLEAN); void KeInitializeEvent(KEVENT *, int, BOOLEAN); LONG KeSetEvent(KEVENT *, int, BOOLEAN); void KeClearEvent(KEVENT *);
NTSTATUS KeWaitForSingleObject(void *, int, int, BOOLEAN, PLARGE_INTEGER); PKEVENT IoCreateSynchronizationEvent(PUNICODE_STRING, HANDLE *);
void KeInitializeSpinLock(KSPIN_LOCK *); void KeAcquireSpinLock(KSPIN_LOCK *, KIRQL *); void KeReleaseSpinLock(KSPIN_LOCK *, KIRQL);
void ExInitializeFastMutex(FAST_MUTEX *); void ExAcquireFastMutex(FAST_MUTEX *); BOOLEAN ExTryToAcquireFastMutex(FAST_MUTEX *); void ExReleaseFastMutex(FAST_MUTEX *);
NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, void *, HANDLE, void *, void (*)(PVOID), PVOID); NTSTATUS PsTerminateSystemThread(NTSTATUS); PETHREAD PsGetCurrentThread(void);
#define KeGetCurrentThread PsGetCurrentThread
LONG KeSetPriorityThread(PETHREAD, LONG); NTSTATUS ObReferenceObjectByHandle(HANDLE, ULONG, void *, int, PVOID *, void *); void ObDereferenceObject(void *);
void KeStallExecutionProcessor(ULONG); NTSTATUS KeDelayExecutionThread(int, BOOLEAN, PLARGE_INTEGER); ULONGLONG KeQueryInterruptTime(void); void KeQuerySystemTime(PLARGE_INTEGER); LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER);
static inline KIRQL KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
static inline void KeRaiseIrql(KIRQL n, KIRQL *o) { (void)n; *o = 0; }
static inline void KeLowerIrql(KIRQL n) { (void)n; }
static inline void __dsb(int x) { (void)x; }
ULONG READ_REGISTER_ULONG(volatile ULONG *); void WRITE_REGISTER_ULONG(volatile ULONG *, ULONG);
PVOID MmMapIoSpace(PHYSICAL_ADDRESS, SIZE_T, int); void MmUnmapIoSpace(PVOID, SIZE_T);
PVOID MmAllocateContiguousMemorySpecifyCache(SIZE_T, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, int); void MmFreeContiguousMemorySpecifyCache(PVOID, SIZE_T, int); PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID);
PVOID ExAllocatePool2(ULONGLONG, SIZE_T, ULONG); void ExFreePoolWithTag(PVOID, ULONG);
/* full barrier versions, one thread at a time */
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (LONG)(v), __ATOMIC_SEQ_CST)
#define InterlockedOr(p, v) __atomic_fetch_or((p), (LONG)(v), __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define InterlockedExchange64(p, v) __atomic_exchange_n((p), (LONG64)(v), __ATOMIC_SEQ_CST)
#define InterlockedExchangeAdd64(p, v) __atomic_fetch_add((p), (LONG64)(v), __ATOMIC_SEQ_CST)
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { __atomic_compare_exchange_n(p, &c, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return c; }
static inline LONG64 InterlockedCompareExchange64(volatile LONG64 *p, LONG64 v, LONG64 c) { __atomic_compare_exchange_n(p, &c, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return c; }
/* registry: values by name only */
static inline void RtlInitUnicodeString(PUNICODE_STRING u, const WCHAR *s) { SIZE_T n = 0; while (s && s[n]) n++; u->Buffer = (WCHAR *)s; u->Length = (USHORT)(2 * n); u->MaximumLength = (USHORT)(2 * n + 2); }
static inline void RtlCopyUnicodeString(PUNICODE_STRING d, PCUNICODE_STRING s) { memcpy(d->Buffer, s->Buffer, s->Length); d->Length = s->Length; }
#define InitializeObjectAttributes(o, n, a, r, s) ((o)->root = (r), (o)->name = (n))
NTSTATUS ZwOpenKey(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *); NTSTATUS ZwCreateKey(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, ULONG, PUNICODE_STRING, ULONG, PULONG);
NTSTATUS ZwQueryValueKey(HANDLE, PUNICODE_STRING, int, PVOID, ULONG, PULONG); NTSTATUS ZwSetValueKey(HANDLE, PUNICODE_STRING, ULONG, ULONG, PVOID, ULONG); NTSTATUS ZwQueryKey(HANDLE, int, PVOID, ULONG, PULONG);
NTSTATUS ZwDeleteKey(HANDLE); NTSTATUS ZwClose(HANDLE);
typedef struct { ULONGLONG x[2]; } IO_STATUS_BLOCK;
#define FILE_READ_ATTRIBUTES 0x80
#define SYNCHRONIZE 0x100000
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define FILE_SYNCHRONOUS_IO_NONALERT 0x20
#define FILE_NON_DIRECTORY_FILE 0x40
NTSTATUS ZwOpenFile(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, ULONG, ULONG);
