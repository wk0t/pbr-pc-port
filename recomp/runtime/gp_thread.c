/* Fil GP : le CPU émulé écrit les commandes GX dans un anneau (comme le write-gather pipe vers la FIFO du GPU réel) ; ce fil les interprète
 * et possède le contexte OpenGL. Windows : CreateThread/Event/MMCSS natifs ; POSIX : pthread + condvar. */
#define _CRT_SECURE_NO_WARNINGS
#include "pal.h"
#ifndef _WIN32
#include <pthread.h>
#include <time.h>
#endif
#include <stdio.h>
#include <string.h>
#include "gx.h"
#include "hle.h"
#include "menu.h"

#define RING_SZ (16u << 20)
#define RING_MASK (RING_SZ - 1)
#define CTRL_N 256

enum { C_PRESENT = 1, C_CALL = 2 };
typedef struct { uint64_t pos; int type; void (*fn)(void*); void* arg; volatile int32_t* done; } ctrl_t;

static uint8_t ring[RING_SZ];
static volatile uint64_t ring_head, ring_tail;
static ctrl_t ctrlq[CTRL_N];
static volatile uint64_t c_head, c_tail;
static volatile int32_t gp_sleeping;
volatile int32_t g_active;   /* lu aussi par gx_hw_store (gx.c) : chemin rapide du write-gather pipe */
static volatile int32_t frames_sub, frames_done;
static volatile int32_t mb_state;
static uintptr_t mb_addr;

unsigned long long g_gpidle_tsc, g_swap_tsc;

#ifdef _WIN32
static HANDLE gp_ev, mb_done_ev, gp_handle;
static DWORD gp_tid;
static CRITICAL_SECTION mb_cs;
HANDLE gp_thread_handle(void) { return gp_handle; }
int gp_on_thread(void) { return g_active && GetCurrentThreadId() == gp_tid; }
static void wake(void) { if (gp_sleeping) SetEvent(gp_ev); }
#else
static pthread_t gp_thr;
static pthread_mutex_t gp_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gp_cv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t mb_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mb_cv = PTHREAD_COND_INITIALIZER;
int gp_on_thread(void) { return g_active && pthread_equal(pthread_self(), gp_thr); }
static void wake(void) {
    if (__atomic_load_n(&gp_sleeping, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&gp_mx);
        pthread_cond_signal(&gp_cv);
        pthread_mutex_unlock(&gp_mx);
    }
}
#endif

int gp_active(void) { return g_active; }

#define STAGE_SZ 4096
uint8_t gp_stage[STAGE_SZ + 16];
size_t gp_stage_n;
#define stage gp_stage
#define stage_n gp_stage_n
void gp_flush(void) {
    if (!stage_n) return;
    uint64_t h = ring_head;
    while (h + stage_n - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE) > RING_SZ) { wake(); pbr_yield(); }
    size_t i0 = (size_t)(h & RING_MASK), first = RING_SZ - i0 < stage_n ? RING_SZ - i0 : stage_n;
    memcpy(ring + i0, stage, first); if (first < stage_n) memcpy(ring, stage + first, stage_n - first);
    __atomic_store_n(&ring_head, h + stage_n, __ATOMIC_RELEASE);
    stage_n = 0;
    wake();
}
void gp_push(uint64_t v, int size) {
    uint8_t* d = stage + stage_n;
    switch (size) {
    case 4: { uint32_t x = __builtin_bswap32((uint32_t)v); memcpy(d, &x, 4); } break;
    case 8: { uint64_t x = __builtin_bswap64(v); memcpy(d, &x, 8); } break;
    case 2: { uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(d, &x, 2); } break;
    default: d[0] = (uint8_t)v; break;
    }
    stage_n += (size_t)size;
    if (stage_n >= STAGE_SZ) gp_flush();
}

static void ctrl_push(int type, void (*fn)(void*), void* arg, volatile int32_t* done) {
    gp_flush();
    uint64_t h = c_head;
    while (h - __atomic_load_n(&c_tail, __ATOMIC_ACQUIRE) >= CTRL_N) { wake(); pbr_yield(); }
    ctrl_t* c = &ctrlq[h % CTRL_N];
    c->pos = ring_head; c->type = type; c->fn = fn; c->arg = arg; c->done = done;
    __atomic_store_n(&c_head, h + 1, __ATOMIC_RELEASE);
    wake();
}

void gp_present(void) {
    if (!g_active) { platform_present(); return; }
    __atomic_add_fetch(&frames_sub, 1, __ATOMIC_SEQ_CST);
    ctrl_push(C_PRESENT, NULL, NULL, NULL);
}
int gp_behind(void) { return g_active && frames_sub - frames_done > (g_set.lowlat ? 0 : 1); }
int gp_in_flight(void) { return g_active ? (int)(frames_sub - frames_done) : 0; }

void gp_call_sync(void (*fn)(void*), void* arg) {
    if (!g_active || gp_on_thread()) { fn(arg); return; }
    volatile int32_t done = 0;
    ctrl_push(C_CALL, fn, arg, &done);
    while (!__atomic_load_n(&done, __ATOMIC_ACQUIRE)) { wake(); pbr_yield(); }
}

void gp_request_flush(uintptr_t a) {
#ifdef _WIN32
    EnterCriticalSection(&mb_cs);
    mb_addr = a; __atomic_store_n(&mb_state, 1, __ATOMIC_RELEASE);
    SetEvent(gp_ev);
    WaitForSingleObject(mb_done_ev, INFINITE);
    LeaveCriticalSection(&mb_cs);
#else
    pthread_mutex_lock(&mb_mx);
    mb_addr = a; __atomic_store_n(&mb_state, 1, __ATOMIC_RELEASE);
    wake();
    while (__atomic_load_n(&mb_state, __ATOMIC_ACQUIRE) != 0)
        pthread_cond_wait(&mb_cv, &mb_mx);
    pthread_mutex_unlock(&mb_mx);
#endif
}

static void service_mailbox(void) {
    if (__atomic_load_n(&mb_state, __ATOMIC_ACQUIRE) == 1) {
        gxr_flush_host(mb_addr);
#ifdef _WIN32
        __atomic_store_n(&mb_state, 0, __ATOMIC_RELEASE);
        SetEvent(mb_done_ev);
#else
        pthread_mutex_lock(&mb_mx);
        __atomic_store_n(&mb_state, 0, __ATOMIC_RELEASE);
        pthread_cond_signal(&mb_cv);
        pthread_mutex_unlock(&mb_mx);
#endif
    }
}

static volatile int32_t sig_req, sig_have, sig_lk;
static uint8_t sig_last[768];
static void sig_service(void) {
    if (!__atomic_load_n(&sig_req, __ATOMIC_ACQUIRE)) return;
    uint8_t t[768];
    if (gxr_screen_sig(t)) {
        while (__atomic_exchange_n(&sig_lk, 1, __ATOMIC_ACQUIRE)) pbr_cpu_pause();
        memcpy(sig_last, t, sizeof t);
        __atomic_store_n(&sig_have, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&sig_lk, 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&sig_req, 0, __ATOMIC_RELEASE);
}
int gp_screen_sig(uint8_t* sig) {
    if (!g_active || gp_on_thread()) return gxr_screen_sig(sig);
    __atomic_store_n(&sig_req, 1, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&sig_have, __ATOMIC_ACQUIRE)) return 0;
    while (__atomic_exchange_n(&sig_lk, 1, __ATOMIC_ACQUIRE)) pbr_cpu_pause();
    memcpy(sig, sig_last, sizeof sig_last);
    __atomic_store_n(&sig_lk, 0, __ATOMIC_RELEASE);
    return 1;
}

static void gp_loop_body(void) {
    platform_gl_attach();
    static uint8_t buf[65536];
    uint64_t last_pres_us = host_now_us();
    for (;;) {
        service_mailbox();
        uint64_t head = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE), tail = ring_tail;
        uint64_t ch = __atomic_load_n(&c_head, __ATOMIC_ACQUIRE);
        int have_ctrl = c_tail != ch;
        uint64_t limit = head;
        if (have_ctrl && ctrlq[c_tail % CTRL_N].pos < limit) limit = ctrlq[c_tail % CTRL_N].pos;
        if (tail < limit) {
            size_t n = (size_t)(limit - tail); if (n > sizeof buf) n = sizeof buf;
            size_t i0 = (size_t)(tail & RING_MASK), first = RING_SZ - i0 < n ? RING_SZ - i0 : n;
            memcpy(buf, ring + i0, first); if (first < n) memcpy(buf + first, ring, n - first);
            gp_feed(buf, n);
            __atomic_store_n(&ring_tail, tail + n, __ATOMIC_RELEASE);
            continue;
        }
        if (have_ctrl) {
            ctrl_t c = ctrlq[c_tail % CTRL_N];
            if (c.type == C_PRESENT) { platform_present(); __atomic_add_fetch(&frames_done, 1, __ATOMIC_SEQ_CST); { void vi_gp_frame_done(void); vi_gp_frame_done(); } sig_service(); last_pres_us = host_now_us(); }
            else { c.fn(c.arg); if (c.done) __atomic_store_n(c.done, 1, __ATOMIC_RELEASE); }
            __atomic_store_n(&c_tail, c_tail + 1, __ATOMIC_RELEASE);
            continue;
        }
        {
            extern int platform_interp_active(void);
            extern int platform_target_fps(void);
            if (platform_interp_active()) {
                int tfps = platform_target_fps();
                uint64_t want_us = tfps > 0 ? (1000000ULL / (uint64_t)tfps) : 1000ULL;
                uint64_t now = host_now_us();
                if (now >= last_pres_us + want_us) {
                    uint64_t t0 = gxr_last_xfb_us(), dt = gxr_xfb_dt_us();
                    float alpha = (dt > 0 && now > t0) ? (float)(now - t0) / (float)dt : 0.5f;
                    if (alpha < 0.05f) alpha = 0.05f;
                    if (alpha > 0.95f) alpha = 0.95f;
                    platform_present_interp(alpha);
                    last_pres_us = host_now_us();
                    continue;
                }
            }
        }
        for (int i = 0; i < 400; i++) { pbr_cpu_pause(); if (ring_head != tail || c_head != c_tail || mb_state) break; }
        if (ring_head != tail || c_head != c_tail || mb_state) continue;
        __atomic_store_n(&gp_sleeping, 1, __ATOMIC_SEQ_CST);
        if (ring_head == tail && c_head == c_tail && !mb_state) {
            unsigned long long t0 = pbr_rdtsc();
#ifdef _WIN32
            WaitForSingleObject(gp_ev, 1);
#else
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_mutex_lock(&gp_mx);
            if (ring_head == tail && c_head == c_tail && !mb_state)
                pthread_cond_timedwait(&gp_cv, &gp_mx, &ts);
            pthread_mutex_unlock(&gp_mx);
#endif
            g_gpidle_tsc += pbr_rdtsc() - t0;
        }
        __atomic_store_n(&gp_sleeping, 0, __ATOMIC_SEQ_CST);
    }
}

#ifdef _WIN32
static DWORD WINAPI gp_main(LPVOID p) {
    (void)p;
    {
        typedef HANDLE (WINAPI* PFN_AvSetMm)(LPCWSTR, LPDWORD);
        HMODULE av = LoadLibraryA("avrt.dll");
        PFN_AvSetMm fn = av ? (PFN_AvSetMm)(void*)GetProcAddress(av, "AvSetMmThreadCharacteristicsW") : NULL;
        DWORD tidx = 0;
        if (fn) fn(L"Games", &tidx);
    }
    gp_loop_body();
    return 0;
}
#else
static void* gp_main(void* p) { (void)p; gp_loop_body(); return NULL; }
#endif

void gp_start(void) {
    if (g_active) return;
#ifdef _WIN32
    gp_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    mb_done_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&mb_cs);
    sched_enable_mt();
    platform_gl_detach();
    HANDLE h = CreateThread(NULL, 0, gp_main, NULL, 0, &gp_tid);
    if (!h) { platform_gl_attach(); hle_log("[gp] fil indisponible : mode synchrone\n"); return; }
    gp_handle = h;
    SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL);
    __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
#else
    sched_enable_mt();
    platform_gl_detach();
    if (pthread_create(&gp_thr, NULL, gp_main, NULL) != 0) {
        platform_gl_attach();
        hle_log("[gp] fil indisponible : mode synchrone\n");
        return;
    }
    __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
#endif
    hle_log("[gp] fil GP actif (anneau %u Mo)\n", RING_SZ >> 20);
}
