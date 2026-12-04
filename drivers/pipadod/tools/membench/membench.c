/*
 * membench.c - user-mode memory bandwidth benchmark for pipadod measurements (section 6 of the plan).
 * memcpy / memset / read over a 256 MB buffer (2 x 128 MB for copy), 1, 4 and 8 threads, best of N runs, GB/s.
 * Same source builds for Windows ARM64 (cl, CI) and Linux aarch64 (cc -O2 -pthread) for a like-for-like baseline.
 * No WMI, no power reports, nothing but memory traffic. Output: one prefixed line per result.
 *
 *   membench.exe [MB=256] [runs=5]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
typedef HANDLE thr_t;
static double now_s(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static void* big_alloc(size_t n) { return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static void big_free(void* p, size_t n) { (void)n; VirtualFree(p, 0, MEM_RELEASE); }
#define THR_RET DWORD WINAPI
#define THR_RETVAL 0
static int thr_start(thr_t* t, LPTHREAD_START_ROUTINE fn, void* a) { *t = CreateThread(NULL, 0, fn, a, 0, NULL); return *t ? 0 : -1; }
static void thr_join(thr_t t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
#else
#include <pthread.h>
#include <time.h>
#include <sys/mman.h>
typedef pthread_t thr_t;
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void* big_alloc(size_t n) { void* p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return p == MAP_FAILED ? NULL : p; }
static void big_free(void* p, size_t n) { munmap(p, n); }
#define THR_RET void*
#define THR_RETVAL NULL
static int thr_start(thr_t* t, void* (*fn)(void*), void* a) { return pthread_create(t, NULL, fn, a); }
static void thr_join(thr_t t) { pthread_join(t, NULL); }
#endif

enum { OP_COPY = 0, OP_SET = 1, OP_READ = 2 };
static const char* op_name[] = { "memcpy", "memset", "read" };

typedef struct { uint8_t* dst; const uint8_t* src; size_t n; int op; volatile uint64_t sink; } job_t;

static THR_RET worker(void* p)
{
    job_t* j = (job_t*)p;
    if (j->op == OP_COPY) {
        memcpy(j->dst, j->src, j->n);
    } else if (j->op == OP_SET) {
        memset(j->dst, 0x5A, j->n);
    } else {
        const uint64_t* s = (const uint64_t*)j->src;
        uint64_t a = 0, b = 0, c = 0, d = 0;
        for (size_t i = 0; i + 4 <= j->n / 8; i += 4) { a += s[i]; b ^= s[i + 1]; c += s[i + 2]; d ^= s[i + 3]; }
        j->sink = a + b + c + d;
    }
    return THR_RETVAL;
}

static double run(uint8_t* dst, const uint8_t* src, size_t n, int threads, int op)
{
    job_t jobs[8];
    thr_t t[8];
    size_t chunk = (n / threads) & ~(size_t)4095;
    for (int i = 0; i < threads; ++i) {
        jobs[i].dst = dst + i * chunk;
        jobs[i].src = src + i * chunk;
        jobs[i].n = (i == threads - 1) ? n - i * chunk : chunk;
        jobs[i].op = op;
        jobs[i].sink = 0;
    }
    double t0 = now_s();
    if (threads == 1) {
        worker(&jobs[0]);
    } else {
        for (int i = 0; i < threads; ++i) if (thr_start(&t[i], worker, &jobs[i]) != 0) return -1.0;
        for (int i = 0; i < threads; ++i) thr_join(t[i]);
    }
    return now_s() - t0;
}

int main(int argc, char** argv)
{
    size_t mb = (argc > 1) ? (size_t)atoi(argv[1]) : 256;
    int runs = (argc > 2) ? atoi(argv[2]) : 5;
    if (mb < 8 || mb > 2048) mb = 256;
    if (runs < 1 || runs > 50) runs = 5;

    size_t total = mb << 20;          /* memset/read: whole buffer; memcpy: half -> half */
    uint8_t* buf = (uint8_t*)big_alloc(total);
    if (!buf) { printf("MEMBENCH error alloc %u MB\n", (unsigned)mb); return 1; }
    memset(buf, 1, total);            /* fault in all pages before timing */

    printf("MEMBENCH start MB=%u runs=%u\n", (unsigned)mb, (unsigned)runs);
    static const int thr[] = { 1, 4, 8 };
    for (int op = 0; op < 3; ++op) {
        for (int k = 0; k < 3; ++k) {
            size_t n = (op == OP_COPY) ? total / 2 : total;
            double best = 1e30;
            for (int r = 0; r < runs; ++r) {
                double s = run(buf, (op == OP_COPY) ? buf + total / 2 : buf, n, thr[k], op);
                if (s > 0 && s < best) best = s;
            }
            /* GB/s counts bytes moved by the program: memcpy = read n + write n */
            double bytes = (op == OP_COPY) ? 2.0 * n : (double)n;
            printf("MEMBENCH %s threads=%d MB=%u best_ms=%.2f GBps=%.2f\n", op_name[op], thr[k], (unsigned)(n >> 20), best * 1e3, bytes / best / 1e9);
        }
    }
    printf("MEMBENCH done\n");
    big_free(buf, total);
    return 0;
}
