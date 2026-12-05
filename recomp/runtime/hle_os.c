/* Planificateur coopératif sur fibres (Windows Fibers natif, ou fibres ASM portables sur Linux/macOS/Android)
 * et remplacement des fonctions OS du SDK Wii (threads, files de messages, mutex, sémaphores, alarmes). */
#define _CRT_SECURE_NO_WARNINGS
#include "pal.h"
#ifdef _WIN32
#include <mmsystem.h>
typedef LPVOID os_fiber_t;
#else
#include <pthread.h>
#include <time.h>
typedef pbr_fiber_t* os_fiber_t;
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "hle.h"

#define MAX_THREADS 256
#define MAX_EVENTS 2048

enum { TS_FREE = 0, TS_READY = 1, TS_RUN = 2, TS_WAIT = 4, TS_DEAD = 8 };

struct hthread {
    uint32_t addr;
    ppc_ctx ctx;
    os_fiber_t fiber;
    int state, prio, suspend, detached;
    uint32_t wait_key, entry, param, retval;
    uint64_t seq;
};

typedef struct { uint64_t due; void (*fn)(void*); void* arg; int used; } event_t;

static hthread threads[MAX_THREADS];
static int thr_hi;   /* 1 + plus grand indice de thread alloué : borne des parcours (pick_ready est appelé à chaque réveil) */
static event_t events[MAX_EVENTS];
static int ev_hi;    /* 1 + plus grand indice d'événement utilisé */
static hthread* cur;
static os_fiber_t host_fiber;
static uint64_t seq_counter = 100;
static int sched_lock;
int sched_quit_flag;
static ppc_ctx irq_pool[4];
static int irq_depth;
const char* g_files_root = "";

/* Journal : tampons de 64 Ko vidés au plus une fois par seconde, à la sortie et sur exception non gérée. */
unsigned long long g_sched_idle_tsc;
static FILE* logf_;
static uint64_t log_last;
void hle_log_flush(void) { fflush(stderr); if (logf_) fflush(logf_); }
#ifdef _WIN32
static LONG WINAPI log_crash_filter(EXCEPTION_POINTERS* e) { (void)e; hle_log_flush(); return EXCEPTION_CONTINUE_SEARCH; }
#endif
static void log_atexit(void) { hle_log_flush(); }
static uint64_t log_now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}
void hle_log(const char* fmt, ...) {
    va_list ap;
    if (!log_last) {
        log_last = log_now_ms();
        if (!log_last) log_last = 1;
        setvbuf(stderr, NULL, _IOFBF, 1 << 16);
        logf_ = pbr_fopen("pbr-recomp.log", "w");
        if (logf_) setvbuf(logf_, NULL, _IOFBF, 1 << 16);
#ifdef _WIN32
        SetUnhandledExceptionFilter(log_crash_filter);
#endif
        atexit(log_atexit);
    }
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    if (logf_) { va_start(ap, fmt); vfprintf(logf_, fmt, ap); va_end(ap); }
    uint64_t now = log_now_ms();
    if (now - log_last >= 1000) { log_last = now; hle_log_flush(); }
}

void ppc_stub(ppc_ctx* c, const char* name) {
    static const char* seen[1024]; static int n;
    for (int i = 0; i < n; i++) if (seen[i] == name) { RET(0); return; }
    if (n < 1024) seen[n++] = name;
    char s3[80] = "", s4[80] = "";
    for (int k = 0; k < 2; k++) {
        uint32_t a = c->r[3 + k]; char* o = k ? s4 : s3;
        if (a >= 0x80000000u && a < 0x94000000u) {
            int i = 0; for (; i < 70; i++) { uint8_t ch = rd8(a + (uint32_t)i); if (ch < 32 || ch > 126) break; o[i] = (char)ch; }
            if (i < 3 || rd8(a + (uint32_t)i)) o[0] = 0; else o[i] = 0;
        }
    }
    hle_log("[stub] %s(r3=%08X r4=%08X r5=%08X r6=%08X) str3='%s' str4='%s' lr=%08X -> 0\n", name, c->r[3], c->r[4], c->r[5], c->r[6], s3, s4, c->lr);
    RET(0);
}

#ifdef PPC_TRACE
extern uint32_t ppc_trace_ring[1024];
extern volatile uint32_t ppc_trace_pos;
#endif
#ifdef PPC_READ_ADDR
void ppc_read_watch(uint32_t a) {
    static int n, last_pos;
    (void)last_pos;
    if (n++ > 400) return;
    hle_log("[read %08X] valeur=%08X ; fonctions recentes :", a, rd32(a + 0));
#ifdef PPC_TRACE
    for (uint32_t i = ppc_trace_pos - 3; i != ppc_trace_pos; i++) hle_log(" %08X", ppc_trace_ring[i & 1023u]);
#endif
    hle_log("\n");
}
#endif
#ifdef PPC_WATCH_ADDR
void ppc_write_watch(uint32_t a, int size, uint64_t v) {
    static int n;
    if (n++ > 400) return;
    hle_log("[write %08X] taille=%d valeur=%llX ; fonctions recentes :", a, size, (unsigned long long)v);
#ifdef PPC_TRACE
    for (uint32_t i = ppc_trace_pos - 4; i != ppc_trace_pos; i++) hle_log(" %08X", ppc_trace_ring[i & 1023u]);
#endif
    hle_log("\n");
}
#endif
void ppc_watch(ppc_ctx* c, uint32_t addr, int exit) {
    static int n;
    if (addr == 0x8023FC0Cu && !exit) {
        static int m;
        if (m++ < 12) {
            uint32_t t = c->r[3]; int cnt = (int)rd8(t + 0x58);
            hle_log("[xfb] this=%08X n=%d want=%u states:", t, cnt, c->r[4]);
            for (int i = 0; i < cnt && i < 4; i++) hle_log(" %u@%08X", rd32(t + 0x3C + 8 * i), rd32(t + 0x38 + 8 * i));
            hle_log("\n");
        }
        return;
    }
#ifdef PPC_TRACE
    if (addr == 0x80055D98u) {
        static uint32_t start_pos; static int shown;
        if (!exit) { start_pos = ppc_trace_pos; hle_log("[load] 80055D98(r3=%08X r4=%08X)\n", c->r[3], c->r[4]); }
        else if (shown++ < 3) {
            uint32_t n = ppc_trace_pos - start_pos; if (n > 1000) n = 1000;
            hle_log("[load] retour r3=%08X ; %u fonctions appelees :", c->r[3], ppc_trace_pos - start_pos);
            for (uint32_t i = 0; i < n; i++) hle_log(" %08X", ppc_trace_ring[(start_pos + i) & 1023u]);
            hle_log("\n");
        }
        return;
    }
#endif
    if (addr == 0x801E34DCu && !exit) {
        hle_log("[scene] data=%08X base=%08X lr=%08X words:", c->r[3], c->r[4], c->lr);
        for (int i = 0; i < 16; i++) hle_log(" %08X", rd32(c->r[3] + 4 * i));
        hle_log("\n");
        return;
    }
    if (addr == 0x8023EE6Cu && !exit) {
        static int m;
        if (m++ < 10 || (m % 100) == 0)
            hle_log("[pre-retrace %u] sInstance=%08X r13=%08X mem[r13-5B38]=%08X\n", c->r[3], rd32(0x8063F788u), c->r[13], rd32(c->r[13] - 0x5B38u));
        return;
    }
    if (addr == 0x8024479Cu && !exit) {
        static uint32_t seen[64]; static int ns;
        for (int i = 0; i < ns; i++) if (seen[i] == c->lr) return;
        if (ns < 64) { seen[ns++] = c->lr; hle_log("[getDevice] appelant lr=%08X arg=%u\n", c->lr, c->r[3]); }
        return;
    }
    if (addr == 0x80243ED8u && exit) {
        static int n;
        uint32_t d = c->r[3];
        uint32_t b = rd32(d + 0x20);
        if ((b || rd32(d + 0x1C)) && n++ < 30) hle_log("[gsinput] dev=%08X ch=%d boutons=%04X nouveaux=%04X sets=%d err=%d\n", d, (int)c->r[4], b, rd32(d + 0x1C), (int)rd32(d + 0x40), (int)rd32(d + 0x3C));
        return;
    }
    if (addr == 0x80296F28u) {
        static uint32_t h, sz, al; static int fails;
        if (!exit) { h = c->r[3]; sz = c->r[4]; al = c->r[5]; }
        else if (c->r[3] == 0 && fails++ < 8) {
            hle_log("[heapfail] MEMAllocFromExpHeapEx(heap=%08X size=%X align=%d) -> NULL ; entete heap :", h, sz, (int)al);
            for (int i = 0; i < 20; i++) hle_log(" %08X", rd32(h + 4 * i));
            hle_log("\n");
        }
        return;
    }
    if (addr == 0x801DBD74u && !exit) {
        hle_log("[pool] createObjectPool(%u, %u) ; table @80491470 :\n", c->r[3], c->r[4]);
        for (int s = 0; s < 3; s++) {
            hle_log("   slot %d :", s);
            for (int i = 0; i < 7; i++) hle_log(" %08X", rd32(0x80491470u + 0x1C * s + 4 * i));
            hle_log("\n");
        }
        hle_log("   slot 31 :");
        for (int i = 0; i < 7; i++) hle_log(" %08X", rd32(0x80491470u + 0x1C * 31 + 4 * i));
        hle_log("\n");
    }
    if (addr == 0x801DB040u) {
        static uint32_t lastf;
        if (!exit) lastf = c->r[3];
        else if (lastf == 0x401 && c->r[3]) {
            hle_log("[cache401] find -> entree %08X :", c->r[3]);
            for (int i = 0; i < 12; i++) hle_log(" %08X", rd32(c->r[3] + 4 * i));
            hle_log("\n");
            uint32_t buf = rd32(c->r[3] + 0xC);
            hle_log("[cache401] tampon %08X ; mots avant :", buf);
            for (int i = -8; i < 4; i++) hle_log(" %08X", rd32(buf + 4 * i));
            hle_log("\n");
        }
        return;
    }
    if (addr == 0x801DB5E4u) {
        static uint32_t last;
        if (!exit && c->r[3] == 0x401) {
            uint32_t e = rd32(c->r[13] - 0x5FD8u); int n = 0, with401 = 0;
            hle_log("[cache401] liste sFileCacheList=%08X (r13=%08X) :", e, c->r[13]);
            while (e && n < 600) {
                uint32_t fs = rd32(e + 0x10), fi = rd32(e + 0x14);
                if (fs == 0x401) { with401++; hle_log(" [%08X:%08X@%08X owns=%u buf=%08X]", fs, fi, e, rd8(e), rd32(e + 0xC)); }
                e = rd32(e + 0x1C); n++;
            }
            hle_log(" ... %d entrees dont %d pour 0x401\n", n, with401);
        }
        if (!exit) last = c->r[3];
        else if (last == 0x401) { hle_log("[cache401] getCachedFileSize -> %08X (%u)\n", c->r[3], c->r[3]); }
    }
    if (!exit) {
        /* cache de fichiers : toujours journaliser ce qui concerne la ressource 0x401 */
        uint32_t id = addr == 0x801DB270u ? c->r[6] : addr == 0x801DB184u ? c->r[5] : addr == 0x801DB3BCu ? c->r[4] : (addr == 0x801DB5E4u || addr == 0x801DB4BCu) ? c->r[3] : 0;
        if (id == 0x401) {
            hle_log("[cache401] %08X r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X lr=%08X\n", addr, c->r[3], c->r[4], c->r[5], c->r[6], c->r[7], c->lr);
            return;
        }
        if (addr == 0x801DB270u || addr == 0x801DB184u || addr == 0x801DB3BCu || addr == 0x801DB5E4u || addr == 0x801DB4BCu) return;
    }
    if (n++ > 400) return;
    extern unsigned ax_ticks;
    hle_log("[watch %08X %s t=%u] r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X f1=%g lr=%08X\n", addr, exit ? "sortie" : "entree", ax_ticks,
            c->r[3], c->r[4], c->r[5], c->r[6], c->r[7], c->f[1].d, c->lr);
}

double g_speed = 1.0;   /* --speed N : horloge virtuelle accélérée (essais scriptés) ; 1 = temps réel */
/* --det : horloge virtuelle déterministe (essais de non-régression) : le temps n'avance que par sauts jusqu'au prochain événement quand tout est
 * en attente, et d'un petit quantum à chaque point d'interruption / lecture de la base de temps ; aucune attente réelle. Deux exécutions du même
 * script produisent alors exactement les mêmes images. */
int g_det; static uint64_t det_t = 1000000;
void det_advance(uint64_t us) { det_t += us; }
uint64_t det_ticks(void) { det_t += 1; return det_t * 6075u / 100u; }   /* base de temps Wii 60,75 MHz */
uint64_t host_now_us(void) {
    if (g_det) return det_t;
#ifdef _WIN32
    static double us_per_tick;
    LARGE_INTEGER t;
    if (__builtin_expect(us_per_tick == 0.0, 0)) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); us_per_tick = 1e6 / (double)f.QuadPart; }
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * us_per_tick * g_speed);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double us = (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
    return (uint64_t)(us * g_speed);
#endif
}
static uint64_t ticks_to_us(uint64_t t) { return (uint64_t)((double)t * (1e6 / 60750000.0)); }

hthread* sched_current(void) { return cur; }
ppc_ctx* sched_current_ctx(void) { return cur ? &cur->ctx : &irq_pool[irq_depth > 0 ? irq_depth - 1 : 0]; }
int sched_in_thread(void) { return cur != NULL; }

static hthread* find_thread(uint32_t addr) {
    hthread* dead = NULL;
    for (int i = 0; i < thr_hi; i++) if (threads[i].state != TS_FREE && threads[i].addr == addr) {
        if (threads[i].state != TS_DEAD) return &threads[i];
        dead = &threads[i];
    }
    return dead;
}
static void thread_free_fiber(hthread* t) {
    if (!t->fiber) return;
#ifdef _WIN32
    DeleteFiber(t->fiber);
#else
    pbr_fiber_destroy(t->fiber);
#endif
    t->fiber = NULL;
}
static hthread* alloc_thread(void) {
    for (int i = 0; i < MAX_THREADS; i++) if (threads[i].state == TS_FREE) { memset(&threads[i], 0, sizeof threads[i]); if (i + 1 > thr_hi) thr_hi = i + 1; return &threads[i]; }
    /* Réutilisation des fibres de threads terminés (en priorité les threads détachés) pour éviter l'épuisement sur les longues sessions. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < MAX_THREADS; i++) {
            if (threads[i].state == TS_DEAD && &threads[i] != cur && (pass == 1 || threads[i].detached)) {
                thread_free_fiber(&threads[i]);
                memset(&threads[i], 0, sizeof threads[i]);
                if (i + 1 > thr_hi) thr_hi = i + 1;
                return &threads[i];
            }
        }
    }
    hle_log("trop de threads\n"); hle_log_flush(); abort();
}

/* Le fil GP (gp_thread.c) poste des interruptions : accès aux événements protégés par un verrou court, et réveil du planificateur au repos. */
static volatile int32_t ev_lk;
static volatile uint64_t ev_min_due;
int g_mt_events;
static void ev_lock(void) { while (__atomic_exchange_n(&ev_lk, 1, __ATOMIC_ACQUIRE)) pbr_cpu_pause(); }
static void ev_unlock(void) { __atomic_store_n(&ev_lk, 0, __ATOMIC_RELEASE); }
#ifdef _WIN32
static HANDLE sched_wake_ev;
void sched_wake_idle(void) { if (sched_wake_ev) SetEvent(sched_wake_ev); }
static DWORD WINAPI preempt_thread(LPVOID p);
#else
static pthread_mutex_t wake_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake_cv = PTHREAD_COND_INITIALIZER;
static volatile int wake_sig;
void sched_wake_idle(void) {
    pthread_mutex_lock(&wake_mx);
    wake_sig = 1;
    pthread_cond_signal(&wake_cv);
    pthread_mutex_unlock(&wake_mx);
}
static void* preempt_thread(void* p);
#endif
void gx_poll_irqs(void);
void gp_flush(void);
void sched_enable_mt(void) {
#ifdef _WIN32
    if (!sched_wake_ev) sched_wake_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_mt_events = 1;
    static int started; if (!started && !g_det && getenv("PBR_IRQPOLL")) { started = 1; CreateThread(NULL, 0, preempt_thread, NULL, 0, NULL); }
#else
    g_mt_events = 1;
    static int started; if (!started && !g_det && getenv("PBR_IRQPOLL")) { started = 1; pthread_t pt; pthread_create(&pt, NULL, preempt_thread, NULL); pthread_detach(pt); }
#endif
}
void sched_post(uint64_t due, void (*fn)(void*), void* arg) {
    ev_lock();
    for (int i = 0; i < MAX_EVENTS; i++) if (!events[i].used) {
        events[i] = (event_t){ due, fn, arg, 1 };
        if (i + 1 > ev_hi) ev_hi = i + 1;
        if (due < ev_min_due) ev_min_due = due;
        ev_unlock();
        if (g_mt_events) sched_wake_idle();
        return;
    }
    {
        int n_now = 0, n_future = 0; uintptr_t f0 = 0; for (int i = 0; i < MAX_EVENTS; i++) if (events[i].used) { if (events[i].due <= host_now_us()) n_now++; else n_future++; f0 = (uintptr_t)events[i].fn; }
        hle_log("[events] pleine : %d dus, %d futurs, derniere fn=%p\n", n_now, n_future, (void*)f0);
    }
    ev_unlock();
    hle_log("file d'evenements pleine\n"); hle_log_flush(); abort();
}
void sched_unpost(void (*fn)(void*), void* arg) {
    ev_lock();
    for (int i = 0; i < ev_hi; i++) if (events[i].used && events[i].fn == fn && events[i].arg == arg) events[i].used = 0;
    while (ev_hi > 0 && !events[ev_hi - 1].used) ev_hi--;
    ev_unlock();
}

static void switch_out(void) {
#ifdef _WIN32
    SwitchToFiber(host_fiber);
#else
    pbr_fiber_switch(cur->fiber, host_fiber);
#endif
}

static hthread* pick_ready(void) {
    hthread* best = NULL;
    for (int i = 0; i < thr_hi; i++) {
        hthread* t = &threads[i];
        if (t->state != TS_READY || t->suspend > 0) continue;
        if (!best || t->prio < best->prio || (t->prio == best->prio && t->seq < best->seq)) best = t;
    }
    return best;
}

static int in_irq;
static void run_due_events(void);

void sched_yield_if_needed(void) {
    if (!cur || sched_lock || in_irq) return;
    hthread* b = pick_ready();
    if (b && b->prio < cur->prio) { cur->state = TS_READY; cur->seq = 0; switch_out(); }
}

static void make_ready(hthread* t) { t->state = TS_READY; t->seq = ++seq_counter; }

static void wake_thread_event(void* p) {
    hthread* t = (hthread*)p;
    if (t->state == TS_WAIT) make_ready(t);
}

void sched_wait_key(uint32_t key) {
    if (!cur) { hle_log("attente bloquante hors thread (cle %08X)\n", key); return; }
    cur->state = TS_WAIT; cur->wait_key = key;
    switch_out();
}
void sched_wait_key_until(uint32_t key, uint64_t due) {
    if (!cur) return;
    cur->state = TS_WAIT; cur->wait_key = key;
    if (due) sched_post(due, wake_thread_event, cur);
    switch_out();
    sched_unpost(wake_thread_event, cur);
}

/* Diagnostic : réveils par clé (nombre, nombre de threads réellement réveillés, dernière date) */
static struct { uint32_t key; uint32_t n, hit; uint64_t last; } wk_stat[64];
void sched_wake_key(uint32_t key) {
    int s = -1;
    for (int i = 0; i < 64; i++) { if (wk_stat[i].key == key) { s = i; break; } if (!wk_stat[i].key) { s = i; wk_stat[i].key = key; break; } }
    for (int i = 0; i < thr_hi; i++) if (threads[i].state == TS_WAIT && threads[i].wait_key == key) { make_ready(&threads[i]); if (s >= 0) wk_stat[s].hit++; }
    if (s >= 0) wk_stat[s].n++;
    sched_yield_if_needed();
}

volatile int ppc_irq_pending;
int gx_irqs_pending(void);
static void run_due_events(void);
/* Préemption du code du jeu (voir ppc.h) : sert les événements dus et cède à un thread plus prioritaire devenu prêt. */
void ppc_irq_check(ppc_ctx* c) {
    ppc_irq_pending = 0;
    if (!cur || in_irq || sched_lock || !(c->msr & 0x8000u) || c != &cur->ctx) return;
    run_due_events();
    sched_yield_if_needed();
}
/* Boucles d'attente active du jeu (GXGetGPStatus) : la préemption étant désactivée, une interruption due (retrace, « draw done » remonté par
 * le fil GP) n'était livrée qu'au prochain point d'interruption ; le jeu pouvait rester dans sa boucle et manquer une image entière. Ces
 * fonctions livrent tout de suite ce qui est dû (si MSR[EE] le permet) et attendent l'événement suivant sans dormir à l'aveugle. */
void sched_service_now(ppc_ctx* c) { if (ev_min_due <= host_now_us() || (g_mt_events && gx_irqs_pending())) ppc_irq_check(c); }
void sched_idle_wait_ms(unsigned ms) {
#ifdef _WIN32
    if (!g_mt_events || !sched_wake_ev) { Sleep(ms); return; }
    ResetEvent(sched_wake_ev);
    uint64_t now = host_now_us();
    if (gx_irqs_pending() || ev_min_due <= now) return;
    uint64_t left = ev_min_due - now;
    WaitForSingleObject(sched_wake_ev, left < (uint64_t)ms * 1000u ? (DWORD)(left / 1000u) : ms);
#else
    if (!g_mt_events) { pbr_sleep_ms(ms); return; }
    uint64_t now = host_now_us();
    if (gx_irqs_pending() || ev_min_due <= now) return;
    uint64_t left = ev_min_due - now;
    uint64_t wait_us = left < (uint64_t)ms * 1000u ? left : (uint64_t)ms * 1000u;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += (long)(wait_us * 1000u);
    ts.tv_sec += ts.tv_nsec / 1000000000L;
    ts.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&wake_mx);
    wake_sig = 0;
    if (!gx_irqs_pending() && ev_min_due > host_now_us())
        pthread_cond_timedwait(&wake_cv, &wake_mx, &ts);
    pthread_mutex_unlock(&wake_mx);
#endif
}
#ifdef _WIN32
static DWORD WINAPI preempt_thread(LPVOID p) {
    (void)p;
    for (;;) {
        Sleep(1);
        if (ev_min_due <= host_now_us() || gx_irqs_pending()) ppc_irq_pending = 1;
    }
    return 0;
}
#else
static void* preempt_thread(void* p) {
    (void)p;
    for (;;) {
        pbr_sleep_ms(1);
        if (ev_min_due <= host_now_us() || gx_irqs_pending()) ppc_irq_pending = 1;
    }
    return NULL;
}
#endif

static void run_due_events(void) {
    if (in_irq) return;
    in_irq = 1;
    if (g_mt_events) gx_poll_irqs();
    uint64_t now = host_now_us();
    if (now < ev_min_due) { in_irq = 0; return; }
    for (;;) {
        int pick = -1; event_t e; uint64_t mn = ~0ull;
        ev_lock();
        int hi = ev_hi;
        for (int i = 0; i < hi; i++) if (events[i].used) { if (events[i].due <= now) { if (pick < 0 || events[i].due < events[pick].due) pick = i; } else if (events[i].due < mn) mn = events[i].due; }
        if (pick >= 0) { e = events[pick]; events[pick].used = 0; while (ev_hi > 0 && !events[ev_hi - 1].used) ev_hi--; }
        else ev_min_due = mn;
        ev_unlock();
        if (pick < 0) break;
        e.fn(e.arg);
    }
    in_irq = 0;
}

/* Point de remise des interruptions : activation de MSR[EE] (OSRestoreInterrupts/OSEnableInterrupts). */
void sched_interrupt_point(void) {
    static uint32_t n;
    if (g_det) det_t += 3;
    /* Hors --det, le fil de veille (preempt_thread) lève ppc_irq_pending dès qu'un événement ou une interruption du GP est dû : livraison
     * au premier point d'interruption suivant au lieu d'attendre le seizième (même cause de retard que la boucle GXGetGPStatus). */
    if ((++n & 15) == 0 || ppc_irq_pending) { ppc_irq_pending = 0; gp_flush(); platform_poll(); run_due_events(); }
    sched_yield_if_needed();
}

uint32_t g_last_irq_fn, g_last_irq_a0;
void irq_call(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2) {
    if (!fn) return;
    g_last_irq_fn = fn; g_last_irq_a0 = a0;
    static uint32_t s_r2, s_r13;
    if (__builtin_expect(!s_r13, 0)) {
        for (int i = 0; i < thr_hi; i++) if (threads[i].ctx.r[13]) { s_r2 = threads[i].ctx.r[2]; s_r13 = threads[i].ctx.r[13]; break; }
    }
    /* Pile de 4 contextes statiques : évite deux copies complètes de ppc_ctx (~10 Ko) à chaque interruption. */
    int d = irq_depth < 4 ? irq_depth : 3;
    ppc_ctx* ic = &irq_pool[d];
    irq_depth++;
    ic->r[1] = 0x933F0000u - (uint32_t)d * 0x4000u;
    ic->msr = 0x8000;
    ic->r[2] = s_r2; ic->r[13] = s_r13;
    ic->r[3] = a0; ic->r[4] = a1; ic->r[5] = a2;
    ppc_call_addr(ic, fn);
    irq_depth--;
}

#ifdef _WIN32
static VOID CALLBACK thread_proc(LPVOID p) {
#else
static void thread_proc(void* p) {
#endif
    hthread* t = (hthread*)p;
    t->ctx.r[3] = t->param;
    ppc_call_addr(&t->ctx, t->entry);
    t->retval = t->ctx.r[3];
    t->state = TS_DEAD;
    wr16(t->addr + 0x2C8, 8);
    sched_wake_key(t->addr | 1);
    for (;;) switch_out();
}

void sched_run(uint32_t main_entry, uint32_t main_addr, uint32_t stack_top) {
#ifdef _WIN32
    host_fiber = ConvertThreadToFiber(NULL);
    timeBeginPeriod(1);
#else
    host_fiber = pbr_fiber_init_main();
#endif
    hthread* t = alloc_thread();
    t->addr = main_addr; t->prio = 16; t->entry = main_entry;
    t->ctx.r[1] = stack_top; t->ctx.msr = 0x8000;
#ifdef _WIN32
    t->fiber = CreateFiberEx(256u << 10, 16u << 20, 0, thread_proc, t);
#else
    t->fiber = pbr_fiber_create(8u << 20, thread_proc, t);
#endif
    wr16(main_addr + 0x2C8, 2); wr32(main_addr + 0x2D0, 16); wr32(main_addr + 0x2D4, 16);
    make_ready(t);
    while (!sched_quit_flag) {
        gp_flush();
        platform_poll();
        run_due_events();
        hthread* n = pick_ready();
        if (n) {
            cur = n; n->state = TS_RUN;
            wr32(LOWMEM_CURRENT_THREAD, n->addr);
#ifdef _WIN32
            SwitchToFiber(n->fiber);
#else
            pbr_fiber_switch(host_fiber, n->fiber);
#endif
            cur = NULL;
            if (n->state == TS_DEAD) {
                thread_free_fiber(n);
                if (n->detached) n->state = TS_FREE;
            }
            continue;
        }
        uint64_t next = ~0ull; int any = 0;
        ev_lock();
        for (int i = 0; i < ev_hi; i++) if (events[i].used) { any = 1; if (events[i].due < next) next = events[i].due; }
        ev_unlock();
        int alive = 0;
        for (int i = 0; i < thr_hi; i++) if (threads[i].state != TS_FREE && threads[i].state != TS_DEAD) { alive = 1; break; }
        if (!any) {
            if (!alive) { hle_log("tous les threads sont termines\n"); break; }
            hle_log("INTERBLOCAGE : aucun thread pret et aucun evenement. Threads :\n");
            for (int i = 0; i < MAX_THREADS; i++) if (threads[i].state != TS_FREE)
                hle_log("  thread %08X etat=%d prio=%d suspend=%d cle=%08X entry=%08X\n", threads[i].addr, threads[i].state, threads[i].prio, threads[i].suspend, threads[i].wait_key, threads[i].entry);
            break;
        }
        uint64_t now = host_now_us();
        if (g_det) { if (next > det_t) det_t = next; continue; }
        if (next > now) {
            uint64_t d = (uint64_t)((double)(next - now) / g_speed);
            unsigned long long t0 = pbr_rdtsc();
            if (d > 2000) {
                unsigned ms = (unsigned)(d / 1000u) - 1u;
                if (g_mt_events) sched_idle_wait_ms(ms);
                else pbr_sleep_ms(ms);
            } else {
                pbr_yield();
            }
            g_sched_idle_tsc += pbr_rdtsc() - t0;
        }
    }
}
void sched_dump(void) {
    hle_log("[sched] etat des threads :\n");
    for (int i = 0; i < MAX_THREADS; i++) if (threads[i].state != TS_FREE) {
        hle_log("  %08X etat=%d prio=%d suspend=%d attend=%08X entree=%08X", threads[i].addr, threads[i].state, threads[i].prio, threads[i].suspend, threads[i].wait_key, threads[i].entry);
        if (threads[i].state == TS_WAIT) {   /* pile d'appels du thread bloqué : adresses de retour sauvegardées par les prologues */
            uint32_t sp = threads[i].ctx.r[1]; hle_log(" lr=%08X pile:", threads[i].ctx.lr);
            for (int d = 0; d < 8 && sp >= 0x80000000u && sp < 0x94000000u; d++) { uint32_t back = rd32(sp); hle_log(" %08X", rd32(sp + 4)); if (back <= sp) break; sp = back; }
        }
        hle_log("\n");
    }
    int n = 0; for (int i = 0; i < MAX_EVENTS; i++) if (events[i].used) n++;
    hle_log("  evenements en attente : %d\n", n);
    hle_log("  reveils par cle (cle n reveilles dernier_us) now=%llu :\n", (unsigned long long)host_now_us());
    for (int i = 0; i < 64; i++) if (wk_stat[i].key) hle_log("    %08X %u %u %llu\n", wk_stat[i].key, wk_stat[i].n, wk_stat[i].hit, (unsigned long long)wk_stat[i].last);
}
void ppc_exit_now(void);
void sched_quit(void) { sched_quit_flag = 1; ppc_exit_now(); }

/* ---------------------------------------------------------------- threads OS */

#define T_STATE 0x2C8
#define T_ATTR 0x2CA
#define T_SUSP 0x2CC
#define T_PRIO 0x2D0
#define T_BASE 0x2D4
#define T_STACKBASE 0x304
#define T_STACKEND 0x308

HLE(OSCreateThread) {
    uint32_t addr = ARG(0), entry = ARG(1), param = ARG(2), stack = ARG(3), size = ARG(4);
    int prio = (int)ARG(5);
    uint32_t attr = ARG(6);
    /* L'espace OSThread d'un thread terminé peut être réutilisé : on libère l'ancien enregistrement. */
    for (int i = 0; i < MAX_THREADS; i++) if (threads[i].state == TS_DEAD && threads[i].addr == addr && &threads[i] != cur) {
        thread_free_fiber(&threads[i]);
        threads[i].state = TS_FREE;
    }
    hthread* t = alloc_thread();
    hle_log("[thr] creation %08X entry=%08X prio=%d stack=%08X taille=%X\n", addr, entry, prio, stack, size);
    t->addr = addr; t->entry = entry; t->param = param; t->prio = prio; t->suspend = 1; t->detached = attr & 1;
    t->ctx.r[1] = stack - 8; t->ctx.r[2] = c->r[2]; t->ctx.r[13] = c->r[13]; t->ctx.msr = 0x8000;
#ifdef _WIN32
    t->fiber = CreateFiberEx(64u << 10, 4u << 20, 0, thread_proc, t);
#else
    t->fiber = pbr_fiber_create(4u << 20, thread_proc, t);
#endif
    t->state = TS_READY;
    memset(PPC_MEM(addr), 0, 0x318);
    wr16(addr + T_STATE, 1); wr16(addr + T_ATTR, attr & 1); wr32(addr + T_SUSP, 1);
    wr32(addr + T_PRIO, (uint32_t)prio); wr32(addr + T_BASE, (uint32_t)prio);
    wr32(addr + T_STACKBASE, stack); wr32(addr + T_STACKEND, stack - size);
    RET(1);
}

HLE(OSResumeThread) {
    hthread* t = find_thread(ARG(0));
    if (!t) { RET(0); return; }
    int old = t->suspend;
    if (t->suspend > 0) t->suspend--;
    wr32(t->addr + T_SUSP, (uint32_t)t->suspend);
    RET(old);
    if (t->suspend == 0 && t->state == TS_READY) { t->seq = ++seq_counter; sched_yield_if_needed(); }
}

HLE(OSSuspendThread) {
    hthread* t = find_thread(ARG(0));
    if (!t) { RET(0); return; }
    int old = t->suspend++;
    wr32(t->addr + T_SUSP, (uint32_t)t->suspend);
    RET(old);
    if (t == cur) { t->state = TS_READY; t->seq = ++seq_counter; switch_out(); }
}

HLE(OSExitThread) {
    hthread* t = cur;
    if (!t) return;
    t->retval = ARG(0); t->state = TS_DEAD;
    wr16(t->addr + T_STATE, 8);
    sched_wake_key(t->addr | 1);
    for (;;) switch_out();
}

HLE(OSCancelThread) {
    hthread* t = find_thread(ARG(0));
    if (!t) return;
    if (t == cur) { hle_OSExitThread(c); return; }
    t->state = TS_DEAD; wr16(t->addr + T_STATE, 8);
    thread_free_fiber(t);
    if (t->detached) t->state = TS_FREE;
    sched_wake_key(t->addr | 1);
}

HLE(OSJoinThread) {
    hthread* t = find_thread(ARG(0));
    uint32_t outp = ARG(1);
    if (!t) { RET(0); return; }
    while (t->state != TS_DEAD) sched_wait_key(t->addr | 1);
    if (outp) wr32(outp, t->retval);
    thread_free_fiber(t);
    t->state = TS_FREE;
    RET(1);
}

HLE(OSYieldThread) {
    if (!cur) return;
    hthread* b = pick_ready();
    if (b && b->prio <= cur->prio) { cur->state = TS_READY; cur->seq = ++seq_counter; switch_out(); }
}

HLE(OSDisableInterrupts) { RET((c->msr >> 15) & 1); c->msr &= ~0x8000u; }
HLE(OSEnableInterrupts) { RET((c->msr >> 15) & 1); c->msr |= 0x8000u; sched_interrupt_point(); }
HLE(OSRestoreInterrupts) {
    uint32_t level = ARG(0);
    RET((c->msr >> 15) & 1);
    if (level) { c->msr |= 0x8000u; sched_interrupt_point(); } else c->msr &= ~0x8000u;
}

static int tn_; 
#define TLOG(...) do { if (tn_++ < 150) hle_log(__VA_ARGS__); } while (0)
HLE(OSSleepThread) { TLOG("[thr] %08X dort sur %08X\n", cur ? cur->addr : 0, ARG(0)); sched_wait_key(ARG(0)); }
HLE(OSWakeupThread) { TLOG("[thr] %08X reveille %08X\n", cur ? cur->addr : 0, ARG(0)); sched_wake_key(ARG(0)); }

HLE(OSSetThreadPriority) {
    hthread* t = find_thread(ARG(0));
    if (!t) { RET(0); return; }
    t->prio = (int)ARG(1); wr32(t->addr + T_PRIO, ARG(1)); wr32(t->addr + T_BASE, ARG(1));
    RET(1);
    sched_yield_if_needed();
}
HLE(OSGetThreadPriority) { hthread* t = find_thread(ARG(0)); RET(t ? t->prio : 0); }
HLE(OSIsThreadSuspended) { hthread* t = find_thread(ARG(0)); RET(t && t->suspend > 0); }
HLE(OSIsThreadTerminated) { hthread* t = find_thread(ARG(0)); RET(!t || t->state == TS_DEAD); }
HLE(OSDisableScheduler) { RET(sched_lock++); }
HLE(OSEnableScheduler) { RET(sched_lock > 0 ? sched_lock-- : 0); if (!sched_lock) sched_yield_if_needed(); }
HLE(OSSetIdleFunction) { (void)c; }
HLE(OSGetCurrentThread) { RET(cur ? cur->addr : 0); }
HLE(OSInitThreadQueue) { memset(PPC_MEM(ARG(0)), 0, 8); }

HLE(OSSleepTicks) {
    uint64_t ticks = ((uint64_t)ARG(0) << 32) | ARG(1);
    sched_wait_key_until(0xFFFFFFF0u, host_now_us() + ticks_to_us(ticks));
}

/* ------------------------------------------------------------ files de messages */

#define MQ_ARRAY 0x10
#define MQ_COUNT 0x14
#define MQ_FIRST 0x18
#define MQ_USED 0x1C
#define MQ_NOBLOCK 0
#define MQ_BLOCK 1

HLE(OSInitMessageQueue) {
    uint32_t q = ARG(0);
    memset(PPC_MEM(q), 0, 0x20);
    wr32(q + MQ_ARRAY, ARG(1)); wr32(q + MQ_COUNT, ARG(2));
}

static int mq_send(uint32_t q, uint32_t msg, uint32_t flags, int jam) {
    for (;;) {
        int32_t count = (int32_t)rd32(q + MQ_COUNT), used = (int32_t)rd32(q + MQ_USED);
        if (used < count) {
            int32_t first = (int32_t)rd32(q + MQ_FIRST);
            uint32_t arr = rd32(q + MQ_ARRAY);
            if (jam) { first = (first + count - 1) % count; wr32(q + MQ_FIRST, (uint32_t)first); wr32(arr + 4 * first, msg); }
            else wr32(arr + 4 * ((first + used) % count), msg);
            wr32(q + MQ_USED, (uint32_t)(used + 1));
            sched_wake_key(q + 8);
            return 1;
        }
        if (!(flags & MQ_BLOCK)) return 0;
        sched_wait_key(q);
    }
}
HLE(OSSendMessage) { if ((ARG(0) == 0x80638CE0u || ARG(0) == 0x8063CDC8u)) { static int n; if (n++ < 10) hle_log("[mq] envoi vers 8063CDD0 msg=%08X flags=%u lr=%08X\n", ARG(1), ARG(2), c->lr); } RET(mq_send(ARG(0), ARG(1), ARG(2), 0)); }
HLE(OSJamMessage) { if ((ARG(0) == 0x80638CE0u || ARG(0) == 0x8063CDC8u)) { static int n; if (n++ < 10) hle_log("[mq] jam vers 8063CDD0 msg=%08X flags=%u lr=%08X\n", ARG(1), ARG(2), c->lr); } RET(mq_send(ARG(0), ARG(1), ARG(2), 1)); }
HLE(OSReceiveMessage) {
    uint32_t q = ARG(0), out = ARG(1), flags = ARG(2);
    for (;;) {
        int32_t count = (int32_t)rd32(q + MQ_COUNT), used = (int32_t)rd32(q + MQ_USED);
        if (used > 0) {
            int32_t first = (int32_t)rd32(q + MQ_FIRST);
            uint32_t arr = rd32(q + MQ_ARRAY);
            if (out) wr32(out, rd32(arr + 4 * first));
            wr32(q + MQ_FIRST, (uint32_t)((first + 1) % count));
            wr32(q + MQ_USED, (uint32_t)(used - 1));
            sched_wake_key(q);
            RET(1); return;
        }
        if (!(flags & MQ_BLOCK)) { RET(0); return; }
        sched_wait_key(q + 8);
    }
}

/* ------------------------------------------------------------ mutex / sémaphores */

#define MX_OWNER 8
#define MX_COUNT 0xC

HLE(OSInitMutex) { memset(PPC_MEM(ARG(0)), 0, 0x18); }
HLE(OSLockMutex) {
    uint32_t m = ARG(0); uint32_t me = cur ? cur->addr : 1;
    for (;;) {
        uint32_t owner = rd32(m + MX_OWNER);
        if (owner == 0 || owner == me) { wr32(m + MX_OWNER, me); wr32(m + MX_COUNT, rd32(m + MX_COUNT) + 1); return; }
        sched_wait_key(m);
    }
}
HLE(OSTryLockMutex) {
    uint32_t m = ARG(0); uint32_t me = cur ? cur->addr : 1;
    uint32_t owner = rd32(m + MX_OWNER);
    if (owner == 0 || owner == me) { wr32(m + MX_OWNER, me); wr32(m + MX_COUNT, rd32(m + MX_COUNT) + 1); RET(1); } else RET(0);
}
HLE(OSUnlockMutex) {
    uint32_t m = ARG(0); uint32_t me = cur ? cur->addr : 1;
    if (rd32(m + MX_OWNER) != me) return;
    uint32_t n = rd32(m + MX_COUNT) - 1;
    wr32(m + MX_COUNT, n);
    if (n == 0) { wr32(m + MX_OWNER, 0); sched_wake_key(m); }
}

HLE(OSInitSemaphore) { uint32_t s = ARG(0); memset(PPC_MEM(s), 0, 0xC); wr32(s + 8, ARG(1)); }
HLE(OSWaitSemaphore) {
    uint32_t s = ARG(0);
    while ((int32_t)rd32(s + 8) <= 0) sched_wait_key(s);
    uint32_t old = rd32(s + 8); wr32(s + 8, old - 1); RET(old);
}
HLE(OSTryWaitSemaphore) {
    uint32_t s = ARG(0); int32_t v = (int32_t)rd32(s + 8);
    if (v > 0) { wr32(s + 8, (uint32_t)(v - 1)); RET(v); } else RET(0);
}
HLE(OSSignalSemaphore) { uint32_t s = ARG(0); uint32_t old = rd32(s + 8); wr32(s + 8, old + 1); RET(old); sched_wake_key(s); }

/* ------------------------------------------------------------ alarmes */

#define AL_HANDLER 0
#define AL_FIRE 8
#define AL_PERIOD 0x18
#define AL_START 0x20

static void alarm_fire(void* p) {
    uint32_t a = (uint32_t)(uintptr_t)p;
    uint32_t handler = rd32(a + AL_HANDLER);
    uint64_t period = ((uint64_t)rd32(a + AL_PERIOD) << 32) | rd32(a + AL_PERIOD + 4);
    if (period) sched_post(host_now_us() + ticks_to_us(period), alarm_fire, p);
    else wr32(a + AL_HANDLER, 0);
    if (handler) irq_call(handler, a, 0, 0);
}
HLE(OSCreateAlarm) { memset(PPC_MEM(ARG(0)), 0, 0x30); }
static void alarm_log(const char* what, ppc_ctx* c, uint32_t handler) {
    static int n; if (n++ < 80) hle_log("[alarm] %s %08X handler=%08X lr=%08X\n", what, c->r[3], handler, c->lr);
}
HLE(OSSetAlarm) {
    alarm_log("set", c, ARG(4));
    /* EABI : un entier 64 bits occupe une paire de registres commençant à un registre impair : alarme = r3, OSTime = r5:r6, handler = r7 */
    uint32_t a = ARG(0); uint64_t ticks = ((uint64_t)ARG(2) << 32) | ARG(3);
    sched_unpost(alarm_fire, (void*)(uintptr_t)a);
    wr32(a + AL_HANDLER, ARG(4)); wr32(a + AL_PERIOD, 0); wr32(a + AL_PERIOD + 4, 0);
    sched_post(host_now_us() + ticks_to_us(ticks), alarm_fire, (void*)(uintptr_t)a);
}
HLE(OSSetPeriodicAlarm) {
    alarm_log("periodique", c, ARG(6));
    if (PBR_ENVF("PBR_NOALARM")) return;
    uint32_t a = ARG(0);
    /* alarme = r3, start = r5:r6, period = r7:r8, handler = r9 */
    uint64_t start = ((uint64_t)ARG(2) << 32) | ARG(3), period = ((uint64_t)ARG(4) << 32) | ARG(5);
    uint64_t nowt = ppc_timebase();
    uint64_t delay = start > nowt ? start - nowt : 0;
    { static int n; if (n++ < 20) hle_log("[alarm] start=%llu now=%llu periode=%llu delai(ticks)=%llu\n", (unsigned long long)start, (unsigned long long)nowt, (unsigned long long)period, (unsigned long long)delay); }
    sched_unpost(alarm_fire, (void*)(uintptr_t)a);
    wr32(a + AL_HANDLER, ARG(6)); wr32(a + AL_PERIOD, (uint32_t)(period >> 32)); wr32(a + AL_PERIOD + 4, (uint32_t)period);
    sched_post(host_now_us() + ticks_to_us(delay), alarm_fire, (void*)(uintptr_t)a);
}
HLE(OSCancelAlarm) { alarm_log("annule", c, 0); uint32_t a = ARG(0); sched_unpost(alarm_fire, (void*)(uintptr_t)a); wr32(a + AL_HANDLER, 0); }
