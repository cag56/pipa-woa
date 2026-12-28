/* pipa_fake_kernel.h - as much of Windows as src/pipa.c needs, for test_pipa_gate_host.c and nothing else.
 *
 * The registry has two sides: memory (what the driver reads back) and disk (what is left after a power cut).  Only ZwFlushKey
 * copies memory to disk, as in Windows; a volatile key never gets there.  Every call of the kernel has a number: g_FailAt makes
 * that one call fail, g_CutAt cuts the power just before it (a file sector that is being written is then garbage).
 * To add a Zw call: a static function here that begins with FK_CALL("name"). */
#pragma once
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef void VOID, *PVOID, *HANDLE;
typedef char CHAR;
typedef const char *PCSTR;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN, *PBOOLEAN;
typedef uint16_t USHORT;
typedef int32_t LONG, NTSTATUS;
typedef uint32_t ULONG, *PULONG, ACCESS_MASK;
typedef long long LONGLONG;
typedef unsigned long long ULONGLONG;
typedef size_t SIZE_T;
typedef wchar_t WCHAR, *PWSTR;
typedef const wchar_t *PCWSTR;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { USHORT Length, MaximumLength; PCWSTR Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct { UNICODE_STRING *ObjectName; ULONG Attributes; HANDLE Root; } OBJECT_ATTRIBUTES;
typedef struct { NTSTATUS Status; SIZE_T Information; } IO_STATUS_BLOCK;
typedef struct { PHYSICAL_ADDRESS BaseAddress; LARGE_INTEGER NumberOfBytes; } PHYSICAL_MEMORY_RANGE, *PPHYSICAL_MEMORY_RANGE;
typedef struct { ULONG TitleIndex, Type, DataLength; UCHAR Data[1]; } KEY_VALUE_PARTIAL_INFORMATION;
_Static_assert(sizeof(WCHAR) == 2, "compile with -fshort-wchar");

#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005u)
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001u)
#define STATUS_END_OF_FILE ((NTSTATUS)0xC0000011u)
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022u)
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023u)
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034u)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009Au)
#define KEY_READ 0x20019u
#define KEY_WRITE 0x20006u
#define GENERIC_WRITE 0x40000000u
#define SYNCHRONIZE 0x100000u
#define FILE_READ_DATA 1u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_SHARE_READ 1u
#define FILE_OPEN 1u
#define FILE_OPEN_IF 3u
#define FILE_WRITE_THROUGH 2u
#define FILE_NO_INTERMEDIATE_BUFFERING 8u
#define FILE_SYNCHRONOUS_IO_NONALERT 0x20u
#define FILE_NON_DIRECTORY_FILE 0x40u
#define REG_SZ 1u
#define REG_EXPAND_SZ 2u
#define REG_DWORD 4u
#define REG_OPTION_VOLATILE 1u
#define REG_CREATED_NEW_KEY 1u
#define REG_OPENED_EXISTING_KEY 2u
#define OBJ_CASE_INSENSITIVE 0x40u
#define OBJ_KERNEL_HANDLE 0x200u
#define OBJ_PERMANENT 0x10u
typedef struct { int There, Permanent, Refs; ULONG Name; } *PCALLBACK_OBJECT;
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_NOCACHE 0x200u
#define PAGE_WRITECOMBINE 0x400u
#define POOL_FLAG_NON_PAGED 0x40ull
enum { KeyValuePartialInformation = 2 };
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define RtlFillMemory(p, n, c) memset((p), (c), (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
#define InterlockedCompareExchange(p, x, c) __sync_val_compare_and_swap((p), (c), (x))
#define InterlockedExchange(p, x) __atomic_exchange_n((p), (x), __ATOMIC_SEQ_CST)
#define InitializeObjectAttributes(oa, name, attr, root, sd) \
    ((oa)->ObjectName = (name), (oa)->Attributes = (attr), (oa)->Root = (root))

/* ---- the test's side ---- */
#define FK_FATAL(...) do { fflush(stdout); fprintf(stderr, "FAULT %s:%d %s: ", __FILE__, __LINE__, g_Case); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); exit(1); } while (0)
#define CHECK(...) do { if (!(__VA_ARGS__)) FK_FATAL("%s", #__VA_ARGS__); } while (0)
static char g_Case[200];

enum { FkKeys = 8, FkValues = 40, FkData = 600, FkFiles = 5, FkFileMax = 48000 };
typedef struct { WCHAR Name[40]; ULONG Type, Length; UCHAR Data[FkData]; } FK_VALUE;
typedef struct { WCHAR Path[200]; int There, Volatile; unsigned Count; FK_VALUE Value[FkValues]; } FK_KEY;
typedef struct { FK_KEY Key[FkKeys]; } FK_HIVE;
typedef struct { WCHAR Path[200]; int There; SIZE_T Size; UCHAR *Data; } FK_FILE;
static FK_HIVE g_Memory, g_Disk;
static FK_FILE g_File[FkFiles];

static unsigned g_Call, g_FailAt, g_CutAt;      /* numbers begin with 1; 0 = never */
static const char *g_CallName = "";
static jmp_buf g_Cut;
static int g_Handles, g_Pools, g_FlushFails;    /* g_FlushFails: every ZwFlushKey answers with an error and does nothing */
static const WCHAR *g_LieName;                  /* a write of this value says "done" and changes nothing */
static const WCHAR *g_NoWriteName;              /* a write of this value is refused */
static int g_Unflushed;                         /* a file was written and not flushed yet */
static int g_NoRam;                             /* MmGetPhysicalMemoryRanges gives NULL */
static ULONGLONG g_Now = 1000ull * 10000000ull; /* 100 ns since the boot */
static char g_LastLog[400];

typedef struct { ULONGLONG Pa, Size; ULONG Protect; } FK_MAP;
static FK_MAP g_Maps[4]; static unsigned g_MapCount;
static ULONGLONG g_Smc[1100][8]; static unsigned g_SmcCount, g_SmcInterrupts; static ULONGLONG g_SmcAnswer;
static PHYSICAL_MEMORY_RANGE g_Ram[4];

static int FkCall(const char *name)
{
    g_CallName = name;
    if (++g_Call == g_CutAt) {
        longjmp(g_Cut, 1);
    }
    return g_Call == g_FailAt;
}
#define FK_CALL(name) do { if (FkCall(name)) return STATUS_UNSUCCESSFUL; } while (0)

static WCHAR FkLow(WCHAR c) { return c >= L'A' && c <= L'Z' ? (WCHAR)(c + 32) : c; }
static SIZE_T FkLen(const WCHAR *s) { SIZE_T n = 0; while (s[n]) n++; return n; }
static int FkSame(const WCHAR *a, const WCHAR *b)
{
    while (*a && FkLow(*a) == FkLow(*b)) a++, b++;
    return *a == *b;
}
static void FkCopy(WCHAR *to, SIZE_T room, const WCHAR *from)
{
    CHECK(FkLen(from) < room);
    memcpy(to, from, (FkLen(from) + 1) * sizeof(WCHAR));
}

static FK_KEY *FkKey(FK_HIVE *h, const WCHAR *path)
{
    for (int i = 0; i < FkKeys; i++) if (h->Key[i].There && FkSame(h->Key[i].Path, path)) return &h->Key[i];
    return NULL;
}
static FK_KEY *FkNewKey(FK_HIVE *h, const WCHAR *path)
{
    for (int i = 0; i < FkKeys; i++) if (!h->Key[i].There) {
        memset(&h->Key[i], 0, sizeof(h->Key[i])); h->Key[i].There = 1; FkCopy(h->Key[i].Path, 200, path); return &h->Key[i];
    }
    FK_FATAL("no room for a key");
}
static FK_VALUE *FkValue(FK_KEY *k, const WCHAR *name)
{
    for (unsigned i = 0; k && i < k->Count; i++) if (FkSame(k->Value[i].Name, name)) return &k->Value[i];
    return NULL;
}
static void FkPut(FK_KEY *k, const WCHAR *name, ULONG type, const void *data, ULONG length)
{
    FK_VALUE *v = FkValue(k, name);
    CHECK(k != NULL && length <= FkData);
    if (v == NULL) { CHECK(k->Count < FkValues); v = &k->Value[k->Count++]; FkCopy(v->Name, 40, name); }
    v->Type = type; v->Length = length; memcpy(v->Data, data, length);
}
static void FkPutDword(FK_KEY *k, const WCHAR *name, ULONG v) { FkPut(k, name, REG_DWORD, &v, 4); }
#define FK_NONE 0xDEADBEEFu
static ULONG FkDword(FK_HIVE *h, const WCHAR *path, const WCHAR *name)
{
    FK_VALUE *v = FkValue(FkKey(h, path), name); ULONG x = FK_NONE;
    if (v && v->Type == REG_DWORD && v->Length == 4) memcpy(&x, v->Data, 4);
    return x;
}
static void FkFlush(void)
{
    memcpy(&g_Disk, &g_Memory, sizeof(g_Disk));
    for (int i = 0; i < FkKeys; i++) if (g_Disk.Key[i].Volatile) g_Disk.Key[i].There = 0;
}

static FK_FILE *FkFile(const WCHAR *path)
{
    for (int i = 0; i < FkFiles; i++) if (g_File[i].There && FkSame(g_File[i].Path, path)) return &g_File[i];
    return NULL;
}
static FK_FILE *FkNewFile(const WCHAR *path)
{
    for (int i = 0; i < FkFiles; i++) if (!g_File[i].There) {
        if (!g_File[i].Data) g_File[i].Data = malloc(FkFileMax);
        g_File[i].There = 1; g_File[i].Size = 0; FkCopy(g_File[i].Path, 200, path); return &g_File[i];
    }
    FK_FATAL("no room for a file");
}

/* ---- the driver's side ---- */
typedef struct { int Kind; void *What; ACCESS_MASK Access; ULONG Options; } FK_HANDLE;     /* 1 key, 2 file */

static HANDLE FkOpen(int kind, void *what, ACCESS_MASK access, ULONG options)
{
    FK_HANDLE *h = malloc(sizeof(*h));
    *h = (FK_HANDLE){ kind, what, access, options }; g_Handles++;
    return h;
}
static VOID LogPrint(PCSTR fmt, ...)
{
    va_list a; va_start(a, fmt); vsnprintf(g_LastLog, sizeof(g_LastLog), fmt, a); va_end(a);
}
static VOID RtlInitUnicodeString(UNICODE_STRING *u, PCWSTR s)
{
    u->Buffer = s; u->Length = (USHORT)(FkLen(s) * sizeof(WCHAR)); u->MaximumLength = (USHORT)(u->Length + sizeof(WCHAR));
}
static SIZE_T RtlCompareMemory(const void *a, const void *b, SIZE_T n)
{
    SIZE_T i = 0; while (i < n && ((const UCHAR *)a)[i] == ((const UCHAR *)b)[i]) i++; return i;
}
/* only %ws and plain characters; like the real one it cuts, ends with 0 and says so */
static NTSTATUS RtlStringCbPrintfW(PWSTR out, SIZE_T bytes, PCWSTR fmt, ...)
{
    SIZE_T room = bytes / sizeof(WCHAR), n = 0; int cut = 0; va_list a;
    va_start(a, fmt);
    for (; *fmt; fmt++) {
        WCHAR one[2] = { *fmt, 0 }; const WCHAR *s = one;
        if (*fmt == L'%') { CHECK(fmt[1] == L'w' && fmt[2] == L's'); s = va_arg(a, const WCHAR *); fmt += 2; }
        for (; *s; s++) { if (n + 1 < room) out[n++] = *s; else cut = 1; }
    }
    va_end(a); out[n] = 0;
    return cut ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
static NTSTATUS RtlStringCbCopyW(PWSTR out, SIZE_T bytes, PCWSTR s) { return RtlStringCbPrintfW(out, bytes, L"%ws", s); }
static NTSTATUS RtlStringCbPrintfA(CHAR *out, SIZE_T bytes, PCSTR fmt, ...)
{
    va_list a; int n; va_start(a, fmt); n = vsnprintf(out, bytes, fmt, a); va_end(a);
    return n < 0 || (SIZE_T)n >= bytes ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
static ULONGLONG KeQueryInterruptTime(VOID) { return g_Now; }
static PVOID ExAllocatePool2(ULONGLONG flags, SIZE_T n, ULONG tag)
{
    void *p; (void)flags; (void)tag;
    if (FkCall("ExAllocatePool2")) return NULL;
    p = calloc(1, n); g_Pools++; return p;
}
static VOID ExFreePool(PVOID p) { CHECK(p != NULL); g_Pools--; free(p); }

/* one named callback object; it goes with its last reference unless it is permanent */
static struct { int There, Permanent, Refs; ULONG Name; } g_Object;
static NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *o, OBJECT_ATTRIBUTES *oa, BOOLEAN create, BOOLEAN many)
{
    ULONG name = 0;
    FK_CALL("ExCreateCallback");
    CHECK((oa->Attributes & OBJ_CASE_INSENSITIVE) && many);
    for (unsigned i = 0; i < oa->ObjectName->Length / 2u; i++) name = name * 31 + oa->ObjectName->Buffer[i];
    *o = NULL;
    if (!g_Object.There) { if (!create) return (NTSTATUS)0xC0000034; g_Object.There = 1; g_Object.Permanent = (oa->Attributes & OBJ_PERMANENT) != 0; g_Object.Name = name; }
    CHECK(g_Object.Name == name); g_Object.Refs++; *o = (PCALLBACK_OBJECT)&g_Object; return STATUS_SUCCESS;
}
static void ObDereferenceObject(void *o) { CHECK(o == (void *)&g_Object && g_Object.Refs > 0); if (--g_Object.Refs == 0 && !g_Object.Permanent) g_Object.There = 0; }

static NTSTATUS ZwOpenKey(HANDLE *h, ACCESS_MASK access, OBJECT_ATTRIBUTES *oa)
{
    FK_KEY *k;
    FK_CALL("ZwOpenKey");
    CHECK((oa->Attributes & (OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE)) == (OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE) && oa->Root == NULL);
    k = FkKey(&g_Memory, oa->ObjectName->Buffer);
    if (k == NULL) return STATUS_OBJECT_NAME_NOT_FOUND;
    *h = FkOpen(1, k, access, 0);
    return STATUS_SUCCESS;
}
static NTSTATUS ZwCreateKey(HANDLE *h, ACCESS_MASK access, OBJECT_ATTRIBUTES *oa, ULONG title, UNICODE_STRING *cls, ULONG options, ULONG *how)
{
    WCHAR parent[200]; SIZE_T n; FK_KEY *k;
    (void)title; (void)cls;
    FK_CALL("ZwCreateKey");
    k = FkKey(&g_Memory, oa->ObjectName->Buffer);
    *how = k ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    if (k == NULL) {
        FkCopy(parent, 200, oa->ObjectName->Buffer);
        for (n = FkLen(parent); n && parent[n] != L'\\'; n--) ;
        parent[n] = 0;
        if (FkKey(&g_Memory, parent) == NULL) return STATUS_OBJECT_NAME_NOT_FOUND;
        k = FkNewKey(&g_Memory, oa->ObjectName->Buffer);
        k->Volatile = options == REG_OPTION_VOLATILE;
    }
    *h = FkOpen(1, k, access, 0);
    return STATUS_SUCCESS;
}
static FK_KEY *FkKeyOf(HANDLE h, ACCESS_MASK need)
{
    FK_HANDLE *x = h; CHECK(x != NULL && x->Kind == 1);
    return (x->Access & need) == need ? x->What : NULL;
}
static NTSTATUS ZwQueryValueKey(HANDLE h, UNICODE_STRING *name, int cls, PVOID info, ULONG room, ULONG *length)
{
    KEY_VALUE_PARTIAL_INFORMATION *p = info; FK_KEY *k = FkKeyOf(h, 1); FK_VALUE *v;
    FK_CALL("ZwQueryValueKey");
    CHECK(cls == KeyValuePartialInformation && ((uintptr_t)info & 3) == 0);
    if (k == NULL) return STATUS_ACCESS_DENIED;
    v = FkValue(k, name->Buffer);
    if (v == NULL) return STATUS_OBJECT_NAME_NOT_FOUND;
    *length = (ULONG)offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data) + v->Length;
    if (room < offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data)) return STATUS_BUFFER_TOO_SMALL;
    p->TitleIndex = 0; p->Type = v->Type; p->DataLength = v->Length;
    if (room < *length) { memcpy(p->Data, v->Data, room - offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data)); return STATUS_BUFFER_OVERFLOW; }
    memcpy(p->Data, v->Data, v->Length);
    return STATUS_SUCCESS;
}
static NTSTATUS ZwSetValueKey(HANDLE h, UNICODE_STRING *name, ULONG title, ULONG type, PVOID data, ULONG length)
{
    FK_KEY *k = FkKeyOf(h, 2); (void)title;
    FK_CALL("ZwSetValueKey");
    if (k == NULL || (g_NoWriteName && FkSame(g_NoWriteName, name->Buffer))) return STATUS_ACCESS_DENIED;
    if (!(g_LieName && FkSame(g_LieName, name->Buffer))) FkPut(k, name->Buffer, type, data, length);
    return STATUS_SUCCESS;
}
static NTSTATUS ZwFlushKey(HANDLE h)
{
    (void)FkKeyOf(h, 0);
    FK_CALL("ZwFlushKey");
    if (g_FlushFails) return STATUS_UNSUCCESSFUL;
    FkFlush();
    return STATUS_SUCCESS;
}
static NTSTATUS ZwClose(HANDLE h) { CHECK(h != NULL); g_Handles--; free(h); return STATUS_SUCCESS; }

static NTSTATUS ZwCreateFile(HANDLE *h, ACCESS_MASK access, OBJECT_ATTRIBUTES *oa, IO_STATUS_BLOCK *io, LARGE_INTEGER *size, ULONG attr,
                             ULONG share, ULONG disposition, ULONG options, PVOID ea, ULONG eaLength)
{
    FK_FILE *f; (void)size; (void)attr; (void)share; (void)ea; (void)eaLength;
    FK_CALL("ZwCreateFile");
    CHECK((oa->Attributes & OBJ_KERNEL_HANDLE) && (options & FILE_SYNCHRONOUS_IO_NONALERT) && (access & SYNCHRONIZE));
    f = FkFile(oa->ObjectName->Buffer);
    if (f == NULL && disposition != FILE_OPEN_IF) return io->Status = STATUS_OBJECT_NAME_NOT_FOUND;
    if (f == NULL) f = FkNewFile(oa->ObjectName->Buffer);
    *h = FkOpen(2, f, access, options);
    return io->Status = STATUS_SUCCESS;
}
static FK_FILE *FkFileOf(HANDLE h, LARGE_INTEGER *at, ULONG n, PVOID data)
{
    FK_HANDLE *x = h; CHECK(x != NULL && x->Kind == 2 && at != NULL);
    if (x->Options & FILE_NO_INTERMEDIATE_BUFFERING) CHECK(at->QuadPart % 4096 == 0 && n % 4096 == 0 && data != NULL);
    return x->What;
}
static NTSTATUS ZwReadFile(HANDLE h, PVOID a, PVOID b, PVOID c, IO_STATUS_BLOCK *io, PVOID to, ULONG n, LARGE_INTEGER *at, PVOID d)
{
    FK_FILE *f = FkFileOf(h, at, n, to); SIZE_T from = (SIZE_T)at->QuadPart, got; (void)a; (void)b; (void)c; (void)d;
    FK_CALL("ZwReadFile");
    CHECK(((FK_HANDLE *)h)->Access & FILE_READ_DATA);
    if (from >= f->Size) { io->Information = 0; return io->Status = STATUS_END_OF_FILE; }
    got = f->Size - from < n ? f->Size - from : n;
    memcpy(to, f->Data + from, got); io->Information = got;
    return io->Status = STATUS_SUCCESS;
}
static NTSTATUS ZwWriteFile(HANDLE h, PVOID a, PVOID b, PVOID c, IO_STATUS_BLOCK *io, PVOID from, ULONG n, LARGE_INTEGER *at, PVOID d)
{
    FK_FILE *f = FkFileOf(h, at, n, from); SIZE_T to = (SIZE_T)at->QuadPart; (void)a; (void)b; (void)c; (void)d;
    CHECK((((FK_HANDLE *)h)->Access & GENERIC_WRITE) && to + n <= FkFileMax);
    if (g_Call + 1 == g_CutAt) { memset(f->Data + to, 0xEE, n); if (f->Size < to + n) f->Size = to + n; }     /* torn */
    FK_CALL("ZwWriteFile");
    memcpy(f->Data + to, from, n); if (f->Size < to + n) f->Size = to + n;
    g_Unflushed = 1; io->Information = n;
    return io->Status = STATUS_SUCCESS;
}
static NTSTATUS ZwFlushBuffersFile(HANDLE h, IO_STATUS_BLOCK *io) { (void)h; FK_CALL("ZwFlushBuffersFile"); g_Unflushed = 0; return io->Status = STATUS_SUCCESS; }

static PPHYSICAL_MEMORY_RANGE MmGetPhysicalMemoryRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE r;
    if (FkCall("MmGetPhysicalMemoryRanges") || g_NoRam) return NULL;
    r = malloc(sizeof(g_Ram)); memcpy(r, g_Ram, sizeof(g_Ram)); g_Pools++; return r;
}
static PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, SIZE_T size, ULONG protect)
{
    if (FkCall("MmMapIoSpaceEx")) return NULL;
    CHECK(g_MapCount < 4);
    g_Maps[g_MapCount++] = (FK_MAP){ (ULONGLONG)pa.QuadPart, size, protect };
    return (PVOID)(uintptr_t)0x1000;
}
/* TrustZone: first g_SmcInterrupts times "interrupted" (x0 = 1, a session in x6, the rest destroyed), then g_SmcAnswer */
static VOID A740SmcCall(ULONGLONG r[8])
{
    (void)FkCall("A740SmcCall");
    CHECK(g_SmcCount < 1100);
    memcpy(g_Smc[g_SmcCount++], r, 8 * sizeof(r[0]));
    for (int i = 1; i < 8; i++) r[i] = 0xBAD0ull + (unsigned)i;
    if (g_SmcInterrupts) { g_SmcInterrupts--; r[0] = 1; r[6] = 0x5E55000ull + g_SmcCount; } else { r[0] = g_SmcAnswer; r[1] = 1; }
}
