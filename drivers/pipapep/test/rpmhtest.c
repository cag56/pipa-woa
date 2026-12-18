// SPDX-License-Identifier: MIT
/*
 * rpmhtest.c -- хост-тести розбору cmd-db (../rpmh_core.h, NOTES.md §10.25). Не входить у збірку драйвера.
 *
 *   cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/rpmhtest pipapep/test/rpmhtest.c && /tmp/rpmhtest
 *   /tmp/rpmhtest dump DIR   -- лише записати фікстуру «як реєстр» для tools/rpmh_read.py (Rpmh_*.bin)
 *
 * Код виходу 0 -- усі перевірки пройдено. Образи синтетичні; імена й адреси pipa, що відомі з PipaVregStatus (D2), справжні.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../rpmh_core.h"

static int gFail = 0, gChecks = 0;
#define CHECK(c) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define SZ 0x20000u
static unsigned char *gDb;               /* malloc рівно SZ: ASan ловить вихід за межі */
static unsigned int gCalls, gWords, gFailAt, gMaxEnd;

static int Rd(void *Ctx, unsigned int Off, unsigned int *Dst, unsigned int Words)
{
    unsigned int size = *(unsigned int *)Ctx;
    gCalls++;
    if (gFailAt != 0 && gCalls == gFailAt) return 0;
    CHECK((Off & 3u) == 0 && Words != 0 && Off + Words * 4u <= size);
    if (Off + Words * 4u > size) return 0;
    if (Off + Words * 4u > gMaxEnd) gMaxEnd = Off + Words * 4u;
    memcpy(Dst, gDb + Off, Words * 4u);  /* хост little-endian, як і ціль */
    gWords += Words;
    return 1;
}

static void P16(unsigned int o, unsigned int v) { gDb[o] = (unsigned char)v; gDb[o + 1] = (unsigned char)(v >> 8); }
static void P32(unsigned int o, unsigned int v) { P16(o, v & 0xFFFF); P16(o + 2, v >> 16); }

/* Заголовок h: записи з ent, aux з aux (обидва -- від data[]). */
static void Hd(unsigned int h, unsigned int slv, unsigned int ent, unsigned int aux, unsigned int cnt)
{
    unsigned int b = 8 + 16 * h;
    P16(b, slv); P16(b + 2, ent); P16(b + 4, aux); P16(b + 6, cnt); P16(b + 8, 0x0100);
}

static void En(unsigned int ent, unsigned int i, const char *id, unsigned int addr, unsigned int len, unsigned int off)
{
    unsigned int b = 144 + ent + 24 * i, k;
    for (k = 0; k < 8; k++) gDb[b + k] = 0;
    for (k = 0; k < 8 && id[k]; k++) gDb[b + k] = (unsigned char)id[k];
    P32(b + 8, 0); P32(b + 12, 0); P32(b + 16, addr); P16(b + 20, len); P16(b + 22, off);
}

/* Нормальна база: ARC (gfx/cx/mx з рівнями), VRM (5 рейок QCA6390), BCM (MC0/SH0). */
static void Good(void)
{
    static const unsigned int lv[10] = { 0, 48, 64, 128, 144, 192, 224, 256, 320, 384 };
    unsigned int i;
    memset(gDb, 0xEE, SZ);                                   /* сміття поза базою: читати його не повинні */
    memset(gDb, 0, 0x1000);
    P32(0, 1); P32(4, 0x0C0330DBu);
    Hd(0, 3, 0, 0x200, 3);
    En(0, 0, "cx.lvl", 0x30000, 20, 0); En(0, 1, "mx.lvl", 0x30010, 20, 0); En(0, 2, "gfx.lvl", 0x30050, 20, 0);
    for (i = 0; i < 10; i++) P16(144 + 0x200 + 2 * i, lv[i]);
    Hd(1, 4, 0x300, 0x500, 5);
    En(0x300, 0, "smpa4", 0x40000, 0, 0); En(0x300, 1, "smpa5", 0x40100, 0, 0); En(0x300, 2, "smpa6", 0x40200, 0, 0);
    En(0x300, 3, "smpc8", 0x40400, 0, 0); En(0x300, 4, "ldoa16", 0x40B00, 0, 0);
    Hd(2, 5, 0x600, 0x700, 2);
    En(0x600, 0, "MC0", 0x50000, 8, 0); En(0x600, 1, "SH0", 0x50004, 8, 8);
    P32(144 + 0x700, 0x0009C400u); P32(144 + 0x704, 0x00000004u); P32(144 + 0x708, 0x1234u); P32(144 + 0x70C, 0x20u);
}

#define WN 6u
enum { W_A6, W_C8, W_F2, W_GFX, W_MC0, W_L16 };
static const char *const kWant[WN] = { "smpa6", "smpc8", "smpf2", "gfx.lvl", "MC0", "ldoa16" };
static unsigned int gHdr[36];
static RPDB_REC gRec[RPDB_REC_MAX];
static RPDB_WANT gW[WN];
static RPDB_STAT gSt;

static unsigned int ScanSz(unsigned int size)
{
    unsigned int i, rc;
    for (i = 0; i < WN; i++) {
        memset(&gW[i], 0xA5, sizeof(gW[i]));
        memset(gW[i].Id, 0, 8);
        memcpy(gW[i].Id, kWant[i], strlen(kWant[i]));
    }
    memset(gRec, 0xA5, sizeof(gRec));
    gCalls = gWords = gMaxEnd = 0;
    rc = RpDbScan(Rd, &size, size, gHdr, gRec, gW, WN, &gSt);
    CHECK(rc == gSt.Rc && gSt.Total <= RPDB_REC_MAX && gSt.MaxOff == gMaxEnd);
    for (i = 0; i < WN; i++) if (rc != RPDB_OK) CHECK(gW[i].Usable == 0);
    return rc;
}
static unsigned int Scan(void) { return ScanSz(SZ); }

static void Put(const char *dir, const char *name, const void *p, size_t n)
{
    char path[512];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s.bin", dir, name);
    f = fopen(path, "wb");
    if (f == NULL || fwrite(p, 1, n, f) != n || fclose(f) != 0) { perror(path); exit(2); }
}

int main(int argc, char **argv)
{
    unsigned int i, j, r, n, lim;

    gDb = malloc(SZ);
    if (gDb == NULL) return 2;
    CHECK(sizeof(RPDB_REC) == 28 && sizeof(RPDB_WANT) == 52 && sizeof(RPDB_STAT) == 80);

    if (argc == 3 && strcmp(argv[1], "dump") == 0) {
        Good();
        Hd(3, 4, 0x800, 0x500, 2);                           /* як на umi: другий заголовок VRM */
        En(0x800, 0, "smpa6", 0x40200, 0, 0); En(0x800, 1, "smpc8", 0x40410, 0, 0);
        Scan();
        Put(argv[2], "Rpmh_Hdr", gHdr, sizeof(gHdr)); Put(argv[2], "Rpmh_Stat", &gSt, sizeof(gSt));
        Put(argv[2], "Rpmh_Want", gW, sizeof(gW)); Put(argv[2], "Rpmh_Tab", gRec, gSt.Total * sizeof(gRec[0]));
        free(gDb);
        return 0;
    }

    /* 1. нормальна */
    Good();
    CHECK(Scan() == RPDB_OK);
    CHECK(gSt.HdrN == 3 && gSt.Total == 10 && gSt.Arc == 3 && gSt.Vrm == 5 && gSt.Bcm == 2 && gSt.Other == 0);
    CHECK(gSt.DupSame == 0 && gSt.DupDiff == 0 && gSt.BadEnt == 0 && gSt.SlvRep == 0 && gSt.VrmF == 0 && gSt.HdrErr == 0);
    CHECK(gSt.Version == 1 && gSt.Magic == RPDB_MAGIC && gSt.WantOk == 5 && gSt.WantMiss == 1 && gSt.WantBad == 0);
    CHECK(gW[W_A6].Usable == 1 && gW[W_A6].Addr == 0x40200 && gW[W_C8].Addr == 0x40400 && gW[W_L16].Addr == 0x40B00);
    CHECK(gW[W_F2].N == 0 && gW[W_F2].Addr == 0 && gW[W_F2].Usable == 0);           /* немає smpf2 -- так і сказано */
    CHECK(gW[W_GFX].Addr == 0x30050 && gW[W_GFX].AuxLen == 20 && gW[W_GFX].Aux[2] == 48 && gW[W_GFX].Aux[18] == 0x80 &&
          gW[W_GFX].Aux[19] == 1 && gW[W_GFX].Aux[20] == 0);
    CHECK(gW[W_MC0].Aux[1] == 0xC4 && gW[W_MC0].Aux[4] == 4 && gRec[9].Aux[0] == 0x34 && memcmp(gRec[9].Id, "SH0\0\0\0\0\0", 8) == 0);
    CHECK(gMaxEnd <= 0x1000 && gWords < 200);                /* решти 128 КБ не торкались */

    /* 2. дублікати з ОДНАКОВОЮ адресою під другим заголовком VRM (факт umi): прийняти */
    Hd(3, 4, 0x800, 0x500, 3);
    En(0x800, 0, "smpa5", 0x40100, 0, 0); En(0x800, 1, "smpa6", 0x40200, 0, 0); En(0x800, 2, "smpc8", 0x40400, 0, 0);
    CHECK(Scan() == RPDB_OK && gSt.SlvRep == 8 && gSt.DupSame == 6 && gSt.DupDiff == 0 && gSt.Vrm == 8);
    CHECK(gW[W_A6].N == 2 && gW[W_A6].Usable == 1 && gW[W_A6].Flags == RPDB_F_DUP_SAME && gW[W_C8].Usable == 1);

    /* 3. дублікат з РІЗНОЮ адресою: відмова лише для цього ресурсу; порядок не важить; і три копії 2+1 */
    En(0x800, 2, "smpc8", 0x40410, 0, 0);
    CHECK(Scan() == RPDB_OK && gSt.DupSame == 4 && gSt.DupDiff == 2);
    CHECK(gW[W_C8].N == 2 && gW[W_C8].Usable == 0 && (gW[W_C8].Flags & RPDB_F_DUP_DIFF) && gW[W_A6].Usable == 1 && gSt.WantBad == 1);
    En(0x800, 0, "smpc8", 0x40400, 0, 0);
    CHECK(Scan() == RPDB_OK && gW[W_C8].N == 3 && gW[W_C8].Usable == 0 &&
          gW[W_C8].Flags == (RPDB_F_DUP_SAME | RPDB_F_DUP_DIFF));

    /* 4. є smpf2 => модуль сам це каже */
    Good();
    Hd(3, 4, 0x800, 0x500, 1); En(0x800, 0, "smpf2", 0x40F00, 0, 0);
    CHECK(Scan() == RPDB_OK && gSt.VrmF == 1 && gW[W_F2].Usable == 1 && gW[W_F2].Addr == 0x40F00);

    /* 5. magic: нульовий, усі FF, перевернутий -- рівно одне читання 8 байтів */
    for (i = 0; i < 3; i++) {
        Good();
        P32(4, i == 0 ? 0 : i == 1 ? 0xFFFFFFFFu : 0xDB30030Cu);
        CHECK(Scan() == RPDB_E_MAGIC && gCalls == 1 && gWords == 2 && gSt.Total == 0);
    }
    memset(gDb, 0, SZ);
    CHECK(Scan() == RPDB_E_MAGIC && gCalls == 1);

    /* 6. биті заголовки: решту розібрано, але придатного нічого */
    Good(); Hd(1, 9, 0x300, 0x500, 5);                       /* slv > 7 */
    CHECK(Scan() == RPDB_E_HDR && gSt.HdrErr == 2 && gSt.Total == 5 && gW[W_GFX].N == 1);
    Good(); Hd(1, 4, 0x302, 0x500, 5);                       /* невирівняні записи */
    CHECK(Scan() == RPDB_E_HDR && gSt.HdrErr == 2);
    Good(); Hd(1, 4, 0xFFFC, 0x500, 0xFFFF);                 /* cnt далеко за межі */
    CHECK(Scan() == RPDB_E_HDR && gSt.HdrErr == 2);
    Good(); Hd(0, 0, 0, 0, 3);                               /* slv 0 першим => порожньо */
    CHECK(Scan() == RPDB_E_EMPTY && gSt.HdrN == 0);
    Good(); Hd(1, 0, 0, 0, 0);                               /* slv 0 посередині => кінець, як у Linux */
    CHECK(Scan() == RPDB_OK && gSt.HdrN == 1 && gSt.Vrm == 0 && gW[W_A6].N == 0);
    Good(); for (i = 3; i < 8; i++) Hd(i, 6, 0x300, 0x500, 1);   /* усі 8 заголовків */
    CHECK(Scan() == RPDB_OK && gSt.HdrN == 8 && gSt.Other == 5 && gSt.BadEnt == 5 && gW[W_A6].Usable == 1);

    /* 7. забагато записів: жодного запису не читаємо */
    Good(); Hd(1, 4, 0x300, 0x500, RPDB_REC_MAX - 5 + 1);
    CHECK(Scan() == RPDB_E_MANY && gCalls == 2 && gSt.Total == 0);
    Hd(1, 4, 0x300, 0x500, RPDB_REC_MAX - 5);
    CHECK(Scan() == RPDB_OK && gSt.Total == RPDB_REC_MAX);

    /* 8. вихід за межі: мала область, запис рівно до кінця, aux на 1 байт далі */
    Good();
    CHECK(ScanSz(143) == RPDB_E_SIZE && gCalls == 0);
    CHECK(ScanSz(0) == RPDB_E_SIZE && ScanSz(SZ + 4) == RPDB_E_SIZE && ScanSz(146) == RPDB_E_SIZE && gCalls == 0);
    CHECK(ScanSz(144) == RPDB_E_HDR && gSt.Total == 0);
    CHECK(ScanSz(144 + 0x300 + 5 * 24) == RPDB_E_HDR && gSt.HdrErr == 6);       /* VRM: записи влазять, aux-база -- ні */
    CHECK(ScanSz(144 + 0x710) == RPDB_OK);                                      /* aux SH0 -- рівно до кінця */
    CHECK(ScanSz(144 + 0x70C) == RPDB_OK && gSt.BadEnt == 1 && (gRec[9].Flags & RPDB_F_AUX) && gW[W_MC0].Usable == 1);
    Good(); En(0x600, 0, "MC0", 0x50000, 0xFFFF, 0xFFFF);
    CHECK(Scan() == RPDB_OK && gW[W_MC0].Usable == 0 && (gW[W_MC0].Flags & RPDB_F_AUX));   /* 133006 > 0x20000 */
    En(0x600, 0, "MC0", 0x50000, 0xFFFF, 0xF000);
    CHECK(Scan() == RPDB_OK && gW[W_MC0].Usable == 1);       /* 128911 < 0x20000 */
    CHECK(ScanSz(0x10000) == RPDB_OK && gW[W_MC0].Usable == 0 && (gW[W_MC0].Flags & RPDB_F_AUX));

    /* 9. погані записи */
    Good(); En(0x300, 2, "smpa6", 0x50200, 0, 0);            /* слейв у адресі не той */
    CHECK(Scan() == RPDB_OK && gW[W_A6].Usable == 0 && gSt.BadEnt == 1);
    Good(); En(0x300, 2, "smpa6", 0, 0, 0);
    CHECK(Scan() == RPDB_OK && gW[W_A6].Usable == 0);
    Good(); En(0x300, 2, "smpa6", 0x140200, 0, 0);           /* біти вище 19 */
    CHECK(Scan() == RPDB_OK && gW[W_A6].Usable == 0);
    Good(); En(0x300, 2, "sm\x01" "a6", 0x40200, 0, 0); En(0x300, 1, "", 0x40100, 0, 0);
    CHECK(Scan() == RPDB_OK && gSt.BadEnt == 2 && gW[W_A6].N == 0);
    Good(); En(0x300, 2, "smpa6", 0x40200, 0, 0); gDb[144 + 0x300 + 48 + 7] = 'x';     /* символ після NUL */
    CHECK(Scan() == RPDB_OK && gW[W_A6].N == 0 && gSt.BadEnt == 1);
    Good(); En(0x300, 2, "smpa6xyz", 0x40200, 0, 0);         /* 8 символів без NUL: не збігається з префіксом */
    CHECK(Scan() == RPDB_OK && gW[W_A6].N == 0 && gSt.BadEnt == 0);

    /* 10. невирівняний aux */
    Good(); En(0x600, 0, "MC0", 0x50000, 7, 3);
    CHECK(Scan() == RPDB_OK && gW[W_MC0].Aux[0] == 0x00 && gW[W_MC0].Aux[1] == 4 && gW[W_MC0].Aux[5] == 0x34 && gW[W_MC0].Aux[7] == 0);

    /* 11. Rd відмовив (час/вимкнення) на кожному виклику: ніколи не «придатно» */
    Good(); Scan(); n = gCalls;
    for (gFailAt = 1; gFailAt <= n; gFailAt++) CHECK(Scan() == RPDB_E_READ && gCalls == gFailAt);
    gFailAt = 0;

    /* 12. аргументи */
    lim = SZ;
    CHECK(RpDbScan(0, &lim, SZ, gHdr, gRec, gW, WN, &gSt) == RPDB_E_ARG);
    CHECK(RpDbScan(Rd, &lim, SZ, gHdr, gRec, 0, 1, &gSt) == RPDB_E_ARG);
    CHECK(RpDbScan(Rd, &lim, SZ, gHdr, gRec, 0, 0, &gSt) == RPDB_OK);

    /* другий рубіж: RpRd сам не пускає за межі й невирівняне, навіть якщо перевірки вище зникнуть */
    Good();
    lim = 64;
    memset(&gSt, 0, sizeof(gSt));
    gCalls = 0;
    CHECK(!RpRd(Rd, &lim, 64, 64, gHdr, 1, &gSt) && !RpRd(Rd, &lim, 64, 60, gHdr, 2, &gSt) && !RpRd(Rd, &lim, 64, 2, gHdr, 1, &gSt) &&
          !RpRd(Rd, &lim, 64, 0xFFFFFFFCu, gHdr, 1, &gSt) && gCalls == 0 && gSt.MaxOff == 0);
    CHECK(RpRd(Rd, &lim, 64, 60, gHdr, 1, &gSt) && gCalls == 1 && gSt.MaxOff == 64);

    /* 13. випадкове псування: 30000 образів, різні розміри; межі стежить Rd і ASan */
    srand(20261203);
    for (r = 0; r < 30000; r++) {
        Good();
        n = 1 + (unsigned int)rand() % 12;
        for (i = 0; i < n; i++) {
            j = (rand() & 1) ? 8 + (unsigned int)rand() % 136 : (unsigned int)rand() % 0x1000;
            if (j < 4 || j > 7) gDb[j] = (unsigned char)rand();
        }
        lim = (rand() & 3) ? SZ : 144 + 4 * ((unsigned int)rand() % 0x700);
        i = ScanSz(lim);
        CHECK(i <= RPDB_E_READ && i != RPDB_E_READ && i != RPDB_E_MAGIC);
        for (j = 0; j < WN; j++) CHECK(!gW[j].Usable || (gW[j].N != 0 && (gW[j].Flags & RPDB_F_BAD) == 0 && gW[j].Addr != 0));
    }
    free(gDb);
    printf("%s: %d checks, %d failed\n", gFail ? "FAIL" : "OK", gChecks, gFail);
    return gFail != 0;
}
