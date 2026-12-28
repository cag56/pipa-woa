// SPDX-License-Identifier: MIT
/* helptest.c -- host test of ../pephelp.h.
 * cc -std=gnu99 -O1 -Wall -Wextra -Werror -pthread -o helptest helptest.c && ./helptest
 * -DHELP_MUTANT=1..4 breaks the helpers in one place each; the test must then fail (run.sh checks that). */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#define _Inout_
#define _In_
#define VOID void
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint16_t WCHAR;

static int gInject;                                 /* another writer comes between the read and the exchange, this often */
static LONG gOther;                                 /* and leaves this value */
static LONG InterlockedCompareExchange(volatile LONG *p, LONG set, LONG expect)
{
    if (gInject > 0) { gInject--; __atomic_store_n(p, gOther, __ATOMIC_SEQ_CST); }
    __atomic_compare_exchange_n(p, &expect, set, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expect;                                  /* the value found, as Windows returns it */
}

#if HELP_MUTANT == 1
#define PepMaxL PepMaxLReal                         /* a mark that also goes down */
#elif HELP_MUTANT == 2
#define PepMaxL PepMaxLReal                         /* gives up when somebody else was faster */
#elif HELP_MUTANT >= 3
#define PepUp PepUpReal
#endif
#include "../pephelp.h"
#undef PepMaxL
#undef PepUp
#if HELP_MUTANT == 1
static void PepMaxL(volatile LONG *m, LONG v) { (void)PepMaxLReal; *m = v; }
#elif HELP_MUTANT == 2
static void PepMaxL(volatile LONG *m, LONG v) { LONG h = *m; (void)PepMaxLReal; if (v > h) InterlockedCompareExchange(m, v, h); }
#elif HELP_MUTANT == 3
static WCHAR PepUp(WCHAR c) { (void)PepUpReal; return (WCHAR)(c & ~0x20u); }              /* also changes { and digits */
#elif HELP_MUTANT == 4
static WCHAR PepUp(WCHAR c) { (void)PepUpReal; return c > 0x61 && c <= 0x7A ? (WCHAR)(c - 32) : c; }        /* forgets a */
#endif

static int gN, gBad;
static void Ok(int good, const char *what) { gN++; if (!good) { gBad++; printf("FAIL: %s\n", what); } }

static volatile LONG gShared = INT32_MIN;
static void *Climb(void *arg)
{
    for (LONG i = 0; i < 200000; i++) PepMaxL(&gShared, i * 4 + (LONG)(intptr_t)arg);
    return NULL;
}

int main(void)
{
    static const LONG v[] = { INT32_MIN, INT32_MIN + 1, -1, 0, 1, 2, 255, INT32_MAX - 1, INT32_MAX };
    const unsigned n = sizeof v / sizeof v[0];
    pthread_t t[4];

    for (unsigned a = 0; a < n; a++)
        for (unsigned b = 0; b < n; b++) {
            volatile LONG m = v[a];
            PepMaxL(&m, v[b]);
            Ok(m == (v[a] > v[b] ? v[a] : v[b]), "the mark is the larger one");
        }
    { volatile LONG m = 1; gInject = 1; gOther = 3; PepMaxL(&m, 5); Ok(m == 5, "another writer, lower: ours still gets in"); }
    { volatile LONG m = 1; gInject = 1; gOther = 9; PepMaxL(&m, 5); Ok(m == 9, "another writer, higher: his stays"); }
    { volatile LONG m = 1; gInject = 3; gOther = 4; PepMaxL(&m, 5); Ok(m == 5, "another writer, again and again"); }
    gInject = 0;
    for (intptr_t i = 0; i < 4; i++) pthread_create(&t[i], NULL, Climb, (void *)i);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    Ok(gShared == 199999 * 4 + 3, "four threads: the largest value of all");

    for (ULONG c = 0; c <= 0xFFFF; c++) {
        WCHAR want = (WCHAR)c;
        for (int k = 0; k < 26; k++) if ((char)c == "abcdefghijklmnopqrstuvwxyz"[k] && c < 0x80) want = (WCHAR)"ABCDEFGHIJKLMNOPQRSTUVWXYZ"[k];
        if (PepUp((WCHAR)c) != want) { Ok(0, "upper case of one character"); break; }
    }
    Ok(1, "all 65536 characters seen");
    printf("helptest: %d checks, %d failures\n", gN, gBad);
    return gBad != 0;
}
