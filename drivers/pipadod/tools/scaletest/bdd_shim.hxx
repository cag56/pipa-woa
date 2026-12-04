// Native (Linux aarch64) shim so that pipa_scale.cxx compiles unchanged for tools/scaletest.
#pragma once
#include <stdint.h>
#include <string.h>
#include <algorithm>
typedef uint8_t BYTE; typedef uint32_t UINT32; typedef unsigned int UINT; typedef int32_t LONG; typedef int NTSTATUS;
typedef void VOID; typedef unsigned char BOOLEAN; typedef size_t SIZE_T;
#define TRUE 1
#define FALSE 0
#define CONST const
#define FORCEINLINE inline __attribute__((always_inline))
#define UNALIGNED
#define PAGED_CODE()
#define NT_SUCCESS(s) ((s) >= 0)
#define _In_
#define _Out_
#define _In_reads_(x)
#define _Out_writes_(x)
#define RtlCopyMemory memcpy
template <class A, class B> static inline auto max(A a, B b) -> decltype(a + b) { return (a > b) ? a : b; }
template <class A, class B> static inline auto min(A a, B b) -> decltype(a + b) { return (a < b) ? a : b; }
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
enum D3DKMDT_VIDPN_PRESENT_PATH_ROTATION { D3DKMDT_VPPR_IDENTITY = 1, D3DKMDT_VPPR_ROTATE90 = 2, D3DKMDT_VPPR_ROTATE180 = 3, D3DKMDT_VPPR_ROTATE270 = 4 };
#define BITS_PER_BYTE 8
typedef struct { void* pBits; UINT Pitch; UINT BitsPerPel; POINT Offset; D3DKMDT_VIDPN_PRESENT_PATH_ROTATION Rotation; UINT Width; UINT Height; } BLT_INFO;
typedef struct { int dummy; } KFLOATING_SAVE;
static inline NTSTATUS KeSaveFloatingPointState(KFLOATING_SAVE*) { return 0; }
static inline void KeRestoreFloatingPointState(KFLOATING_SAVE*) {}
#define PIPA_SHIM 1
