/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* windows.h -- the few Win32 calls soclock_test.c needs, on pthreads, so that the race test also runs on Linux.
 * One named auto-reset event (the test uses one name): create-or-open, initially signaled, gone with its last handle. */
#pragma once
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#define WINAPI
#define TRUE 1
#define FALSE 0
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
typedef long LONG; typedef int BOOL; typedef unsigned int DWORD; typedef void *LPVOID; typedef __INTPTR_TYPE__ INT_PTR;
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
typedef struct W_OBJ { int thread, joined; pthread_t t; LPTHREAD_START_ROUTINE f; LPVOID a; } *HANDLE;
#define InterlockedCompareExchange(p, v, c) __sync_val_compare_and_swap((p), (c), (v))
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __sync_add_and_fetch((p), 1)
#define InterlockedDecrement(p) __sync_sub_and_fetch((p), 1)
static pthread_mutex_t w_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t w_c = PTHREAD_COND_INITIALIZER; static int w_refs, w_signaled;
static inline BOOL SwitchToThread(void) { return sched_yield() == 0; }
static inline void Sleep(DWORD ms) { if (ms == 0) sched_yield(); else usleep(ms * 1000); }
static inline HANDLE CreateEventW(void *sa, BOOL manual, BOOL initial, const void *name)
{
    HANDLE h = calloc(1, sizeof(*h)); (void)sa; (void)name;
    if (h == NULL || manual) abort();
    pthread_mutex_lock(&w_m); if (w_refs++ == 0) w_signaled = initial; pthread_mutex_unlock(&w_m);
    return h;
}
static inline BOOL SetEvent(HANDLE h) { (void)h; pthread_mutex_lock(&w_m); w_signaled = 1; pthread_cond_signal(&w_c); pthread_mutex_unlock(&w_m); return TRUE; }
static inline void *w_run(void *p) { HANDLE h = p; h->f(h->a); return NULL; }
static inline HANDLE CreateThread(void *sa, size_t stack, LPTHREAD_START_ROUTINE f, LPVOID a, DWORD fl, DWORD *id)
{
    HANDLE h = calloc(1, sizeof(*h)); (void)sa; (void)stack; (void)fl; (void)id;
    if (h == NULL) abort();
    h->thread = 1; h->f = f; h->a = a; if (pthread_create(&h->t, NULL, w_run, h) != 0) abort();
    return h;
}
static inline DWORD WaitForSingleObject(HANDLE h, DWORD ms)
{
    struct timespec e; int rc = 0;
    if (h->thread) { if (ms != INFINITE) abort(); if (!h->joined) { pthread_join(h->t, NULL); h->joined = 1; } return WAIT_OBJECT_0; }
    clock_gettime(CLOCK_REALTIME, &e); e.tv_sec += ms / 1000; e.tv_nsec += (long)(ms % 1000) * 1000000; if (e.tv_nsec >= 1000000000) { e.tv_sec++; e.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&w_m);
    while (!w_signaled && rc != ETIMEDOUT) rc = ms == INFINITE ? pthread_cond_wait(&w_c, &w_m) : pthread_cond_timedwait(&w_c, &w_m, &e);
    rc = w_signaled ? 0 : 1; if (rc == 0) w_signaled = 0;
    pthread_mutex_unlock(&w_m);
    return rc ? WAIT_TIMEOUT : WAIT_OBJECT_0;
}
static inline DWORD WaitForMultipleObjects(DWORD n, HANDLE *h, BOOL all, DWORD ms) { DWORD i; if (!all) abort(); for (i = 0; i < n; i++) WaitForSingleObject(h[i], ms); return WAIT_OBJECT_0; }
static inline BOOL CloseHandle(HANDLE h) { if (!h->thread) { pthread_mutex_lock(&w_m); w_refs--; pthread_mutex_unlock(&w_m); } free(h); return TRUE; }
