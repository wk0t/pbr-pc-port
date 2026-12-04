/* Effets auxiliaires AX (réverbération du jeu) exécutés par un fil hôte dédié.
 * Sur Windows : CreateThread/Event natifs ; sur POSIX (Linux/macOS/Android) : pthread + condvar. */
#define _CRT_SECURE_NO_WARNINGS
#include "pal.h"
#ifndef _WIN32
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

extern int g_det;
void axfx_reverb_hi_exp_exec(uint32_t data_a, uint32_t rev_a);   /* implémentation C native bit-exacte (hle_fast.c) */

#define WSTACK_TOP 0x93FF0000u   /* zone MEM2 hors arène du jeu pour les 3 pointeurs de canaux */
#define QN 8

typedef struct { uint32_t chan[3], ctx; } AuxJob;
static AuxJob jobs[QN];
static volatile int32_t submitted, completed;
static __thread int in_worker;
static unsigned long long n_async, n_sync, n_wait;

#ifdef _WIN32
static HANDLE worker, ev_job;
static DWORD WINAPI aux_main(LPVOID p) {
    (void)p;
    in_worker = 1;
    for (;;) {
        WaitForSingleObject(ev_job, INFINITE);
        while (__atomic_load_n(&completed, __ATOMIC_RELAXED) != __atomic_load_n(&submitted, __ATOMIC_ACQUIRE)) {
            int32_t cidx = __atomic_load_n(&completed, __ATOMIC_RELAXED);
            AuxJob* j = &jobs[(unsigned)cidx % QN];
            wr32(WSTACK_TOP - 0x20, j->chan[0]); wr32(WSTACK_TOP - 0x1C, j->chan[1]); wr32(WSTACK_TOP - 0x18, j->chan[2]);
            axfx_reverb_hi_exp_exec(WSTACK_TOP - 0x20, j->ctx);
            __atomic_store_n(&completed, cidx + 1, __ATOMIC_RELEASE);
        }
    }
    return 0;
}
#else
static int worker_started;
static pthread_t worker_thr;
static pthread_mutex_t aux_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t aux_cv = PTHREAD_COND_INITIALIZER;
static void* aux_main(void* p) {
    (void)p;
    in_worker = 1;
    for (;;) {
        pthread_mutex_lock(&aux_mx);
        while (__atomic_load_n(&completed, __ATOMIC_RELAXED) == __atomic_load_n(&submitted, __ATOMIC_ACQUIRE))
            pthread_cond_wait(&aux_cv, &aux_mx);
        pthread_mutex_unlock(&aux_mx);
        while (__atomic_load_n(&completed, __ATOMIC_RELAXED) != __atomic_load_n(&submitted, __ATOMIC_ACQUIRE)) {
            int32_t cidx = __atomic_load_n(&completed, __ATOMIC_RELAXED);
            AuxJob* j = &jobs[(unsigned)cidx % QN];
            wr32(WSTACK_TOP - 0x20, j->chan[0]); wr32(WSTACK_TOP - 0x1C, j->chan[1]); wr32(WSTACK_TOP - 0x18, j->chan[2]);
            axfx_reverb_hi_exp_exec(WSTACK_TOP - 0x20, j->ctx);
            __atomic_store_n(&completed, cidx + 1, __ATOMIC_RELEASE);
        }
    }
    return NULL;
}
#endif

int aux_offload(ppc_ctx* c) {
    static int mode = -1;
    if (in_worker) return 0;
    if (mode < 0) { const char* e = getenv("PBR_AUXASYNC"); mode = e ? atoi(e) != 0 : !g_det; }
    if (!mode) return 0;
#ifdef _WIN32
    if (!worker) {
        ev_job = CreateEventA(NULL, FALSE, FALSE, NULL);
        worker = CreateThread(NULL, 0, aux_main, NULL, 0, NULL);
        if (worker) SetThreadPriority(worker, THREAD_PRIORITY_ABOVE_NORMAL);
        else { mode = 0; return 0; }
        hle_log("[ax] effets auxiliaires (reverberation C native) executes par un fil dedie\n");
    }
#else
    if (!worker_started) {
        if (pthread_create(&worker_thr, NULL, aux_main, NULL) == 0) {
            worker_started = 1;
            hle_log("[ax] effets auxiliaires (reverberation C native) executes par un fil dedie\n");
        } else { mode = 0; return 0; }
    }
#endif
    int32_t sub = __atomic_load_n(&submitted, __ATOMIC_RELAXED);
    if (sub - __atomic_load_n(&completed, __ATOMIC_ACQUIRE) >= QN) { n_sync++; return 0; }
    AuxJob* j = &jobs[(unsigned)sub % QN];
    j->chan[0] = rd32(c->r[3]); j->chan[1] = rd32(c->r[3] + 4); j->chan[2] = rd32(c->r[3] + 8); j->ctx = c->r[4];
    __atomic_store_n(&submitted, sub + 1, __ATOMIC_RELEASE);
#ifdef _WIN32
    SetEvent(ev_job);
#else
    pthread_mutex_lock(&aux_mx);
    pthread_cond_signal(&aux_cv);
    pthread_mutex_unlock(&aux_mx);
#endif
    n_async++;
    return 1;
}

void aux_wait(void) {
    if (__atomic_load_n(&completed, __ATOMIC_ACQUIRE) == __atomic_load_n(&submitted, __ATOMIC_RELAXED)) return;
    n_wait++;
    uint64_t t0 = host_now_us();
    while (__atomic_load_n(&completed, __ATOMIC_ACQUIRE) != __atomic_load_n(&submitted, __ATOMIC_RELAXED) && host_now_us() - t0 < 50000ULL)
        pbr_yield();
}

void aux_stats(unsigned long long* a, unsigned long long* s, unsigned long long* w) { *a = n_async; *s = n_sync; *w = n_wait; }
