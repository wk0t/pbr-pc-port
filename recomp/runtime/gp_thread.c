/* Fil GP : le CPU émulé écrit les commandes GX dans un anneau (comme le write-gather pipe vers la FIFO du GPU réel) ; ce fil les interprète
 * et possède le contexte OpenGL. Les opérations qui doivent s'exécuter à un point précis du flux (présentation, appels synchrones) passent par
 * une file de contrôle repérée par la position dans l'anneau. Le mode synchrone (--gx-sync, --det) conserve l'exécution sur le fil CPU. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "gx.h"
#include "hle.h"

#define RING_SZ (16u << 20)
#define RING_MASK (RING_SZ - 1)
#define CTRL_N 256

enum { C_PRESENT = 1, C_CALL = 2 };
typedef struct { uint64_t pos; int type; void (*fn)(void*); void* arg; volatile LONG* done; } ctrl_t;

static uint8_t ring[RING_SZ];
static volatile uint64_t ring_head, ring_tail;
static ctrl_t ctrlq[CTRL_N];
static volatile uint64_t c_head, c_tail;
static HANDLE gp_ev, mb_done_ev;
static volatile LONG gp_sleeping;
volatile LONG g_active;   /* lu aussi par gx_hw_store (gx.c) : chemin rapide du write-gather pipe */
static DWORD gp_tid;
static volatile LONG frames_sub, frames_done;
static CRITICAL_SECTION mb_cs;
static volatile LONG mb_state;
static uintptr_t mb_addr;

unsigned long long g_gpidle_tsc, g_swap_tsc;   /* cycles rdtsc : attente de travail du fil GP, temps dans SwapBuffers (journal [perf]) */
static HANDLE gp_handle;
HANDLE gp_thread_handle(void) { return gp_handle; }
int gp_active(void) { return g_active; }
int gp_on_thread(void) { return g_active && GetCurrentThreadId() == gp_tid; }

static void wake(void) { if (gp_sleeping) SetEvent(gp_ev); }

/* Les écritures du jeu (4 octets à la fois) sont d'abord regroupées dans un tampon local au fil CPU, puis publiées dans l'anneau par paquets :
 * une seule publication atomique et un seul réveil par paquet. Le tampon est vidé à chaque point de contrôle (présentation, appel synchrone),
 * à chaque passage dans le planificateur et quand il est plein ; un thread qui attend le GPU passe forcément par le planificateur. */
#define STAGE_SZ 4096
uint8_t gp_stage[STAGE_SZ + 16];   /* exportés pour le chemin rapide de gx_hw_store (gx.c) */
size_t gp_stage_n;
#define stage gp_stage
#define stage_n gp_stage_n
void gp_flush(void) {
    if (!stage_n) return;
    uint64_t h = ring_head;
    while (h + stage_n - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE) > RING_SZ) { wake(); Sleep(0); }   /* anneau plein : le GP rattrape son retard */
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

static void ctrl_push(int type, void (*fn)(void*), void* arg, volatile LONG* done) {
    gp_flush();   /* la position de la commande de contrôle doit inclure tous les octets déjà écrits */
    uint64_t h = c_head;
    while (h - __atomic_load_n(&c_tail, __ATOMIC_ACQUIRE) >= CTRL_N) { wake(); Sleep(0); }
    ctrl_t* c = &ctrlq[h % CTRL_N];
    c->pos = ring_head; c->type = type; c->fn = fn; c->arg = arg; c->done = done;
    __atomic_store_n(&c_head, h + 1, __ATOMIC_RELEASE);
    wake();
}

/* Présentation à l'ordre du flux ; au plus 1 image d'avance du CPU sur le GP (comme la double mise en tampon d'un vrai GPU). */
void gp_present(void) {
    if (!g_active) { platform_present(); return; }
    InterlockedIncrement(&frames_sub);
    ctrl_push(C_PRESENT, NULL, NULL, NULL);
}
int gp_behind(void) { return g_active && frames_sub - frames_done > 1; }   /* 1 image d'avance au plus : le jeu double-tamponne ses tableaux de sommets pour ce cas (comme sur le vrai GPU) */
int gp_in_flight(void) { return g_active ? (int)(frames_sub - frames_done) : 0; }

void gp_call_sync(void (*fn)(void*), void* arg) {
    if (!g_active || gp_on_thread()) { fn(arg); return; }
    volatile LONG done = 0;
    ctrl_push(C_CALL, fn, arg, &done);
    while (!done) { wake(); Sleep(0); }
}

void gp_request_flush(uintptr_t a) {
    EnterCriticalSection(&mb_cs);
    mb_addr = a; InterlockedExchange(&mb_state, 1);
    SetEvent(gp_ev);
    WaitForSingleObject(mb_done_ev, INFINITE);
    LeaveCriticalSection(&mb_cs);
}

static void service_mailbox(void) {
    if (mb_state == 1) { gxr_flush_host(mb_addr); InterlockedExchange(&mb_state, 0); SetEvent(mb_done_ev); }
}

/* Signature d'écran des scénarios (--auto) : avec le fil GP, elle est calculée par ce fil juste après la présentation qui suit une demande,
 * et le CPU lit la dernière disponible sans attendre. L'ancien appel synchrone vidait tout le fil GP et relisait l'image ~6 fois par seconde
 * pendant les attentes du scénario, ce qui faisait manquer des images et faussait les mesures en temps réel. Mode synchrone (--det) inchangé. */
static volatile LONG sig_req, sig_have, sig_lk;
static uint8_t sig_last[768];
static void sig_service(void) {
    if (!sig_req) return;
    uint8_t t[768];
    if (gxr_screen_sig(t)) { while (InterlockedExchange(&sig_lk, 1)) YieldProcessor(); memcpy(sig_last, t, sizeof t); InterlockedExchange(&sig_have, 1); InterlockedExchange(&sig_lk, 0); }
    InterlockedExchange(&sig_req, 0);
}
int gp_screen_sig(uint8_t* sig) {
    if (!g_active || gp_on_thread()) return gxr_screen_sig(sig);
    InterlockedExchange(&sig_req, 1);
    if (!sig_have) return 0;
    while (InterlockedExchange(&sig_lk, 1)) YieldProcessor();
    memcpy(sig, sig_last, sizeof sig_last);
    InterlockedExchange(&sig_lk, 0);
    return 1;
}

static DWORD WINAPI gp_main(LPVOID p) {
    (void)p;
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
            if (c.type == C_PRESENT) { platform_present(); InterlockedIncrement(&frames_done); { void vi_gp_frame_done(void); vi_gp_frame_done(); } sig_service(); last_pres_us = host_now_us(); }
            else { c.fn(c.arg); if (c.done) InterlockedExchange(c.done, 1); }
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
        for (int i = 0; i < 400; i++) { YieldProcessor(); if (ring_head != tail || c_head != c_tail || mb_state) break; }
        if (ring_head != tail || c_head != c_tail || mb_state) continue;
        InterlockedExchange(&gp_sleeping, 1);
        if (ring_head == tail && c_head == c_tail && !mb_state) { unsigned long long t0 = __builtin_ia32_rdtsc(); WaitForSingleObject(gp_ev, 1); g_gpidle_tsc += __builtin_ia32_rdtsc() - t0; }   /* fil GP sans travail (attend le CPU) */
        InterlockedExchange(&gp_sleeping, 0);
    }
    return 0;
}

void gp_start(void) {
    if (g_active) return;
    gp_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    mb_done_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&mb_cs);
    sched_enable_mt();
    platform_gl_detach();
    HANDLE h = CreateThread(NULL, 0, gp_main, NULL, 0, &gp_tid);
    if (!h) { platform_gl_attach(); hle_log("[gp] fil indisponible : mode synchrone\n"); return; }
    gp_handle = h;
    SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL);
    InterlockedExchange(&g_active, 1);
    hle_log("[gp] fil GP actif (anneau %u Mo)\n", RING_SZ >> 20);
}
