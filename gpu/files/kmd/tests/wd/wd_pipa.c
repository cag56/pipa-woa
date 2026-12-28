/* wd_pipa.c - pipa.c of the driver with a table of other firmware files: those of the tablet are not ours to give away. */
#include "pipa_policy.h"                 /* not adreno740.h: it sends MmMapIoSpaceEx back to PipaMap */
static PIPA_FILE g_TestFiles[3] = { { L"a650_gmu.bin", 0, { 0 } }, { L"a650_sqe.fw", 0, { 0 } }, { L"a650_zap.elf", 0, { 0 } } };
#define g_PipaFiles g_TestFiles
#include "../../src/pipa.c"
#undef g_PipaFiles

static UCHAR g_Image[3][512];
static ULONG Block(PUCHAR p, ULONG n, ULONG addr, ULONG value) { PULONG w = (PULONG)(p + n); w[0] = addr; w[1] = 4; w[2] = w[3] = 0; w[4] = value; return n + 20; }
VOID FkFirmware(VOID)
{
    PUCHAR z = g_Image[2]; PULONG p = (PULONG)(z + 52); ULONG i, n = 0;
    n = Block(g_Image[0], n, 0, 0x11111111); n = Block(g_Image[0], n, 0x10007FE0, 0x20010004); n = Block(g_Image[0], n, 0x4000, 0x22222222); n = Block(g_Image[0], n, 0x157000, 0x33333333);
    g_TestFiles[0].Length = n;
    for (i = 0; i < 64; i++) g_Image[1][i] = (UCHAR)(i * 7);
    g_TestFiles[1].Length = 64;
    z[0] = 0x7F; z[1] = 'E'; z[2] = 'L'; z[3] = 'F'; *(PULONG)(z + 28) = 52; *(PUSHORT)(z + 42) = 32; *(PUSHORT)(z + 44) = 3;
    p[4] = 148; p[6] = 7u << 24;                                                    /* the headers themselves */
    p[8 + 1] = 148; p[8 + 4] = 40; p[8 + 5] = 40; p[8 + 6] = 2u << 24;              /* the hashes */
    p[16] = 1; p[16 + 1] = 188; p[16 + 3] = 0x8681A000; p[16 + 4] = 16; p[16 + 5] = 0x1000; p[16 + 6] = 1u << 27;
    g_TestFiles[2].Length = 204;
    FkFilePut(L"\\SystemRoot\\System32\\drivers\\a650_gmu.bin", g_Image[0], g_TestFiles[0].Length);
    FkFilePut(L"\\SystemRoot\\System32\\drivers\\a650_sqe.fw", g_Image[1], g_TestFiles[1].Length);
    FkFilePut(L"\\SystemRoot\\System32\\drivers\\a650_zap.elf", g_Image[2], g_TestFiles[2].Length);
    for (i = 0; i < 3; i++) Sha256(g_Image[i], g_TestFiles[i].Length, (PUCHAR)g_TestFiles[i].Sha);
}
