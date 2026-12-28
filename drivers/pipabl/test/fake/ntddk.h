// SPDX-License-Identifier: MIT
/* just enough of the kernel for pipabl.c on a PC (test_dispoff.c); registers go to the model in test_dispoff.c */
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
typedef uint32_t ULONG; typedef int32_t LONG; typedef unsigned char UCHAR, *PUCHAR; typedef unsigned char BOOLEAN;
typedef void VOID, *PVOID; typedef uint64_t ULONGLONG; typedef int64_t LONGLONG; typedef LONG NTSTATUS; typedef size_t SIZE_T; typedef uintptr_t ULONG_PTR;
typedef const wchar_t *PCWSTR; typedef struct { int32_t a; int16_t b, c; UCHAR d[8]; } GUID; typedef const GUID *LPCGUID;
typedef struct { PCWSTR s; } UNICODE_STRING, *PUNICODE_STRING;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { int Type; union { struct { PHYSICAL_ADDRESS Start; ULONG Length; } Memory; } u; } CM_PARTIAL_RESOURCE_DESCRIPTOR, *PCM_PARTIAL_RESOURCE_DESCRIPTOR;
typedef struct { int x; } DRIVER_OBJECT, *PDRIVER_OBJECT;
#define __forceinline static inline
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022)
#define STATUS_IO_DEVICE_ERROR ((NTSTATUS)0xC0000185)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define PAGE_SIZE 0x1000
#define PAGE_READWRITE 4
#define PAGE_NOCACHE 0x200
#define KernelMode 0
#define CmResourceTypeMemory 3
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlInitUnicodeString(u, n) ((u)->s = (n))
#define DECLARE_CONST_UNICODE_STRING(v, t) const UNICODE_STRING v = { t }
typedef NTSTATUS DRIVER_INITIALIZE(PDRIVER_OBJECT, PUNICODE_STRING);
typedef NTSTATUS POWER_SETTING_CALLBACK(LPCGUID, PVOID, ULONG, PVOID);
ULONG READ_REGISTER_ULONG(volatile ULONG *p); void WRITE_REGISTER_ULONG(volatile ULONG *p, ULONG v);
PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS p, SIZE_T n, ULONG prot); void MmUnmapIoSpace(PVOID p, SIZE_T n);
void KeStallExecutionProcessor(ULONG us); void KeDelayExecutionThread(int m, BOOLEAN a, LARGE_INTEGER *d);
ULONGLONG KeQueryInterruptTime(void);
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define OBJ_CASE_INSENSITIVE 0x40
#define OBJ_PERMANENT 0x10
typedef struct { PUNICODE_STRING Name; ULONG Attributes; } OBJECT_ATTRIBUTES;
#define InitializeObjectAttributes(o, n, a, r, s) ((o)->Name = (n), (o)->Attributes = (a))
typedef struct CALLBACK_OBJECT_ *PCALLBACK_OBJECT; typedef VOID CALLBACK_FUNCTION(PVOID, PVOID, PVOID);
NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *o, OBJECT_ATTRIBUTES *a, BOOLEAN create, BOOLEAN multiple);
PVOID ExRegisterCallback(PCALLBACK_OBJECT o, CALLBACK_FUNCTION *f, PVOID ctx); void ExUnregisterCallback(PVOID h); void ObDereferenceObject(PVOID o);
static inline LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static inline LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
NTSTATUS PoRegisterPowerSettingCallback(PVOID dev, LPCGUID g, POWER_SETTING_CALLBACK *cb, PVOID ctx, PVOID *h);
NTSTATUS PoUnregisterPowerSettingCallback(PVOID h);
