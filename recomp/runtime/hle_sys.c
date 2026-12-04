/* HLE : initialisation OS, journal (OSReport/OSPanic), VI, DVD. */
#define _CRT_SECURE_NO_WARNINGS
#include "pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "gx.h"
#include "menu.h"

/* ------------------------------------------------------------------ OS */

extern uint32_t g_arena_lo;  /* fourni par boot.c : fin de l'image DOL */

HLE(OSInit) {
    (void)c;
    static int done;
    if (done) return;
    done = 1;
    /* variables de l'arène (SDA : r13 = 0x806452C0 dans ce jeu) */
    wr32(0x8063DA70u, g_arena_lo);        /* __OSArenaLo   (MEM1 bas) */
    wr32(0x8063DA74u, 0x90002000u);       /* MEM2 bas */
    wr32(0x8063FA80u, 0x81700000u);       /* __OSArenaHi   (MEM1 haut) */
    wr32(0x8063FA84u, 0x933E0000u);       /* MEM2 haut */
    wr32(0x8063FAC8u, 0x80003040u);       /* InterruptHandlerTable */
    wr32(0x800000F8u, 243000000u);        /* horloge du bus */
    wr32(0x800000FCu, 729000000u);        /* horloge du CPU */
    hle_log("[lowmem] OSInit : 0xF8=%u\n", rd32(0x800000F8u));
    hle_log("[os] OSInit : arene MEM1 %08X..%08X, MEM2 90002000..933E0000\n", g_arena_lo, 0x81700000u);
}

/* Formateur printf pour les arguments variadiques PowerPC (r4.. puis f1..). */
static void ppc_vformat(ppc_ctx* c, uint32_t fmt, int first_gpr, char* out, size_t cap) {
    int gi = first_gpr, fi = 1;
    uint32_t stack = c->r[1] + 8;
    size_t o = 0;
#define EMIT(...) do { if (o < cap) o += (size_t)snprintf(out + o, cap - o, __VA_ARGS__); } while (0)
#define NEXT_INT() (gi <= 10 ? c->r[gi++] : (stack += 4, rd32(stack - 4)))
    for (uint32_t p = fmt;;) {
        uint8_t ch = rd8(p++);
        if (!ch) break;
        if (ch != '%') { if (o + 1 < cap) out[o++] = (char)ch; continue; }
        char spec[32]; int n = 0; spec[n++] = '%';
        uint8_t k;
        while ((k = rd8(p)) && strchr("-+ #0123456789.*lhzjt", k) && n < 28) { if (k == '*') { n += snprintf(spec + n, 8, "%d", (int)NEXT_INT()); } else if (k != 'l' && k != 'h' && k != 'z' && k != 'j' && k != 't') spec[n++] = (char)k; p++; }
        uint8_t t = rd8(p++);
        if (!t) break;
        char buf[512];
        switch (t) {
        case 'd': case 'i': spec[n++] = 'd'; spec[n] = 0; snprintf(buf, sizeof buf, spec, (int)NEXT_INT()); EMIT("%s", buf); break;
        case 'u': spec[n++] = 'u'; spec[n] = 0; snprintf(buf, sizeof buf, spec, NEXT_INT()); EMIT("%s", buf); break;
        case 'x': case 'X': case 'o': spec[n++] = (char)t; spec[n] = 0; snprintf(buf, sizeof buf, spec, NEXT_INT()); EMIT("%s", buf); break;
        case 'c': EMIT("%c", (int)NEXT_INT()); break;
        case 'p': EMIT("%08X", NEXT_INT()); break;
        case 's': { uint32_t s = NEXT_INT(); char tmp[400]; size_t i = 0; if (!s) { strcpy(tmp, "(null)"); i = 6; } else while (i < sizeof tmp - 1 && rd8(s + (uint32_t)i)) { tmp[i] = (char)rd8(s + (uint32_t)i); i++; } tmp[i] = 0; spec[n++] = 's'; spec[n] = 0; snprintf(buf, sizeof buf, spec, tmp); EMIT("%s", buf); } break;
        case 'f': case 'g': case 'e': case 'G': case 'E': spec[n++] = (char)t; spec[n] = 0; snprintf(buf, sizeof buf, spec, fi <= 8 ? F(fi) : 0.0); fi++; EMIT("%s", buf); break;
        case '%': EMIT("%%"); break;
        default: EMIT("%%%c", t); break;
        }
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
#undef EMIT
#undef NEXT_INT
}

HLE(OSReport) {
    char buf[1024];
    ppc_vformat(c, ARG(0), 4, buf, sizeof buf);
    hle_log("[OSReport] %s", buf);
    size_t n = strlen(buf);
    if (!n || buf[n - 1] != '\n') hle_log("\n");
}

HLE(OSPanic) {
    char buf[1024];
    ppc_vformat(c, ARG(2), 6, buf, sizeof buf);
    char file[260]; size_t i = 0; uint32_t f = ARG(0); while (f && i < 259 && rd8(f + (uint32_t)i)) { file[i] = (char)rd8(f + (uint32_t)i); i++; } file[i] = 0;
    hle_log("[OSPanic] %s:%u : %s\n", file, ARG(1), buf);
    hle_log("          lr=%08X r1=%08X\n", c->lr, c->r[1]);
    hle_log_flush();
    abort();
}
HLE(OSFatal) { hle_log("[OSFatal] message fatal du jeu (lr=%08X)\n", c->lr); hle_log_flush(); abort(); }

/* Retour au menu Wii / extinction / réinitialisation (appelés par le menu HOME de la console) :
 * le code Wii d'origine termine sur PPCHalt() et gelait le jeu définitivement. */
void sched_quit(void);
HLE(OSReturnToMenu) { (void)c; hle_log("[os] OSReturnToMenu -> fermeture propre\n"); sched_quit(); }
HLE(OSShutdownSystem) { (void)c; hle_log("[os] OSShutdownSystem -> fermeture propre\n"); sched_quit(); }
HLE(OSResetSystem) { (void)c; hle_log("[os] OSResetSystem -> fermeture propre\n"); sched_quit(); }
HLE(OSRestart) {
    (void)c;
    extern int g_det, g_show_window;
    hle_log("[os] OSRestart -> redemarrage du jeu\n");
#ifdef _WIN32
    if (!g_det && g_show_window) {
        char exe[MAX_PATH];
        if (GetModuleFileNameA(NULL, exe, MAX_PATH) > 0) {
            char* cmd = _strdup(GetCommandLineA());
            STARTUPINFOA si; PROCESS_INFORMATION pi;
            memset(&si, 0, sizeof si); si.cb = sizeof si;
            memset(&pi, 0, sizeof pi);
            if (cmd && CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            }
            free(cmd);
        }
    }
#endif
    sched_quit();
}

/* ------------------------------------------------------------------ VI */

int g_uncapped;
#define VI_KEY 0xFFFF0001u
static uint32_t vi_pre_cb, vi_post_cb, vi_next_fb;
static uint32_t vi_retraces;
static uint64_t vi_due;
unsigned g_vi_behind_n, g_drawdone_n;   /* retraces retardés (GP en retard), jetons « draw done » : journal [perf] */
static int vi_running;

extern volatile int g_paused;
/* Un seul retrace en attente à la fois, repéré par une génération : un retrace devenu caduc (remplacé par un autre) est ignoré. Quand le GP a
 * une image de retard, le retrace n'est plus reprogrammé toutes les 500 µs (attente active du planificateur, qui ralentissait le fil GP sur
 * un cœur partagé) : le fil GP le relance dès qu'il termine une image (vi_gp_frame_done), avec un repli à 4 ms. */
static volatile int32_t rt_gen, rt_armed;
static void retrace_tick(void* arg);
static void rt_post(uint64_t when) { int32_t g = __atomic_add_fetch(&rt_gen, 1, __ATOMIC_SEQ_CST); sched_post(when, retrace_tick, (void*)(intptr_t)g); }
void vi_gp_frame_done(void) { if (rt_armed && __atomic_exchange_n(&rt_armed, 0, __ATOMIC_SEQ_CST)) rt_post(host_now_us()); }   /* fil GP */
static void retrace_tick(void* arg) {
    if ((int32_t)(intptr_t)arg != rt_gen) return;   /* caduc */
    extern volatile int g_bg_paused;
    extern int g_det;
    extern int platform_vsync_locked(void);
    extern void platform_vsync_unlock(void);
    if (g_paused || g_bg_paused) { platform_vsync_unlock(); gp_present(); rt_post(host_now_us() + 16667); vi_due = host_now_us(); return; }   /* menu en jeu : pas de retrace pour le jeu, l'image figée reste affichée */
    if (gp_behind()) {   /* le GP a une image de retard : le retrace attend (le jeu ralentit au rythme du GPU) */
        if (!platform_vsync_locked()) g_vi_behind_n++;
        if (PBR_ENVF("PBR_OLDBEHIND")) { rt_post(host_now_us() + 500); return; }   /* ancien comportement (comparaison) */
        rt_post(host_now_us() + (platform_vsync_locked() ? 25000 : 4000));         /* repli */
        __atomic_store_n(&rt_armed, 1, __ATOMIC_SEQ_CST);
        if (!gp_behind() && __atomic_exchange_n(&rt_armed, 0, __ATOMIC_SEQ_CST)) rt_post(host_now_us());   /* image terminée entre-temps */
        return;
    }
    vi_retraces++;
    /* Horloges du bus et du CPU : le jeu les remet à zéro peu après OSInit. Rétablies, elles rendent réel le temps calculé par le jeu
     * (conversions ticks -> ms) et le démarrage devient ~80 s plus long avec un écran noir (comportement à étudier) ; on garde donc
     * le comportement validé (valeurs à zéro) par défaut. PBR_BUSFIX=1 les rétablit à chaque retrace (essais). */
    if (PBR_ENVF("PBR_BUSFIX")) { if (rd32(0x800000F8u) != 243000000u) wr32(0x800000F8u, 243000000u); if (rd32(0x800000FCu) != 729000000u) wr32(0x800000FCu, 729000000u); }
    if (vi_retraces <= 4) hle_log("[vi] retrace %u pre=%08X post=%08X fb=%08X\n", vi_retraces, vi_pre_cb, vi_post_cb, vi_next_fb);
    irq_call(vi_pre_cb, vi_retraces, 0, 0);
    gp_present();
    irq_call(vi_post_cb, vi_retraces, 0, 0);
    sched_wake_key(VI_KEY);
    if (vi_retraces % 60 == 0) {
        static uint64_t last; uint64_t now = host_now_us();
        hle_log("[perf] 60 retraces en %.0f ms ; images presentees depuis le dernier point : %u\n", (now - last) / 1000.0, platform_presented_count());
        last = now;
        { extern unsigned ax_ticks; static unsigned last_ax; extern unsigned ax_mix_frames; static unsigned last_mix; extern unsigned ax_fill_frames; static unsigned last_fill; hle_log("[perf] ticks AX : %u, trames melangees : %u, rattrapees : %u\n", ax_ticks - last_ax, ax_mix_frames - last_mix, ax_fill_frames - last_fill); last_fill = ax_fill_frames; last_ax = ax_ticks; last_mix = ax_mix_frames; }
        { extern int input_reads_count(void); static int last_rd; int rd = input_reads_count(); hle_log("[perf] lectures KPAD : %d\n", rd - last_rd); last_rd = rd; }
        gx_stats_log(); gxr_perf_log();
        {   /* rythme du fil CPU : inactivité du planificateur, sommeil des boucles d'attente du jeu, retraces retardés par le GP, jetons draw done */
            extern unsigned long long g_sched_idle_tsc, g_spin_tsc; static unsigned long long lt; static uint64_t lq; unsigned long long t = pbr_rdtsc();
            double r = (lq && now > lq) ? (double)(t - lt) / ((double)(now - lq) / 1000.0) : 0; lt = t; lq = now;
            if (r > 0) hle_log("[perf] fil CPU : inactif %.0f ms, attente active endormie %.0f ms ; retraces retardes %u, draw done %u\n", g_sched_idle_tsc / r, g_spin_tsc / r, g_vi_behind_n, g_drawdone_n);
            g_sched_idle_tsc = g_spin_tsc = 0; g_vi_behind_n = g_drawdone_n = 0;
        }
    }
    uint64_t now = host_now_us();
    extern volatile int g_fastfwd;
    if (!g_det && !g_uncapped && !g_fastfwd && gp_active() && platform_vsync_locked()) {
        /* Cadence verrouillée sur VSync (écran ~60 Hz) : garde 1 image en pipeline CPU/GPU,
         * réveil exact au retour de SwapBuffers (vi_gp_frame_done) sans dérive entre l'horloge hôte et le VBlank. */
        vi_due = now + 16667;
        if (gp_in_flight() >= 2) {
            rt_post(now + 25000);   /* filet de sécurité si aucun échange n'a lieu */
            __atomic_store_n(&rt_armed, 1, __ATOMIC_SEQ_CST);
            if (gp_in_flight() < 2 && __atomic_exchange_n(&rt_armed, 0, __ATOMIC_SEQ_CST)) rt_post(host_now_us());
        } else {
            rt_post(now + 12000);   /* verrouille le pipeline à 1 image d'avance sur le VBlank suivant */
        }
    } else {
        extern Settings g_set;
        if (!g_det && g_fastfwd) {
            int fs = g_set.ffspeed;
            if (fs == 0) vi_due = now;
            else vi_due += (uint64_t)(16667 / (fs >= 2 && fs <= 4 ? fs : 2));
        } else {
            vi_due += 16667;
        }
        if (g_uncapped) vi_due = now;   /* --uncapped : pas de limiteur a 60 Hz (le jeu avance aussi vite que la machine le permet) */
        if (vi_due + 100000 < now) vi_due = now;  /* rattrapage borné */
        rt_post(vi_due);
    }
}

HLE(VIInit) {
    (void)c;
    if (vi_running) return;
    vi_running = 1;
    vi_due = host_now_us() + 16667;
    rt_post(vi_due);
}
/* Attente du prochain retrace pour le thread courant (utilisée pour calmer les boucles d'attente active du jeu). */
uint32_t vi_retrace_count(void) { return vi_retraces; }
void vi_wait_next_retrace(void) { uint32_t n = vi_retraces; while (vi_retraces == n) sched_wait_key(VI_KEY); }
HLE(VIWaitForRetrace) { (void)c; uint32_t n = vi_retraces; while (vi_retraces == n) sched_wait_key(VI_KEY); }
HLE(VISetPreRetraceCallback) { uint32_t old = vi_pre_cb; vi_pre_cb = ARG(0); RET(old); }
HLE(VISetPostRetraceCallback) { uint32_t old = vi_post_cb; vi_post_cb = ARG(0); RET(old); }
HLE(VISetNextFrameBuffer) { vi_next_fb = ARG(0); static int n; if (n++ < 6) hle_log("[vi] VISetNextFrameBuffer(%08X)\n", ARG(0)); }
HLE(VIGetRetraceCount) { RET(vi_retraces); }
HLE(VIGetNextField) { RET(vi_retraces & 1); }
HLE(VIGetCurrentLine) { RET(0); }
HLE(VIGetTvFormat) { RET(1); }
HLE(VIGetScanMode) { RET(0); }
HLE(VIGetDTVStatus) { RET(0); }
HLE(VIConfigure) { (void)c; }
HLE(VIConfigurePan) { (void)c; }
HLE(VIFlush) { (void)c; }
HLE(VISetBlack) { (void)c; }
HLE(VIEnableDimming) { (void)c; }
HLE(VISetTimeToDimming) { (void)c; }
HLE(VISetRGBModeImm) { (void)c; }

/* ------------------------------------------------------------------ DVD */

#define DVD_MAX_ENTRIES 4096
static struct { char path[400]; uint32_t size; int dir; } dvd_entries[DVD_MAX_ENTRIES];
static int dvd_count = 1;

static int read_cstr(uint32_t addr, char* out, size_t cap) {
    size_t i = 0;
    while (i + 1 < cap) { uint8_t ch = rd8(addr + (uint32_t)i); if (!ch) break; out[i++] = (char)ch; }
    out[i] = 0;
    return (int)i;
}

static int dvd_verbose(void) { static int v = -1; if (v < 0) v = getenv("PBR_DVDLOG") != NULL; return v; }   /* PBR_DVDLOG=1 : journalise toutes les opérations disque */
static int dvd_lookup(const char* guest) {
    while (*guest == '/') guest++;
    char host[400];
    snprintf(host, sizeof host, "%s\\%s", g_files_root, guest);
    for (char* p = host; *p; p++) if (*p == '/') *p = '\\';
    for (int i = 1; i < dvd_count; i++) if (_stricmp(dvd_entries[i].path, host) == 0) return i;
    int is_dir = 0; uint32_t sz = 0;
    if (!pbr_file_info(host, &is_dir, &sz)) return -1;
    if (dvd_count >= DVD_MAX_ENTRIES) return -1;
    int id = dvd_count++;
    strcpy(dvd_entries[id].path, host);
    dvd_entries[id].dir = is_dir;
    dvd_entries[id].size = sz;
    return id;
}

HLE(DVDInit) { (void)c; }
HLE(DVDConvertPathToEntrynum) {
    char path[400]; read_cstr(ARG(0), path, sizeof path);
    int id = dvd_lookup(path);
    static int n;
    if (id < 0 || n++ < 40 || dvd_verbose()) hle_log("[dvd] ConvertPathToEntrynum(%s) -> %d\n", path, id);
    RET(id);
}
static void dvd_fill(uint32_t fi, int id) {
    memset(PPC_MEM(fi), 0, 0x3C);
    wr32(fi + 0x30, (uint32_t)id);
    wr32(fi + 0x34, dvd_entries[id].size);
}
HLE(DVDFastOpen) {
    int id = (int)ARG(0);
    if (id <= 0 || id >= dvd_count) { RET(0); return; }
    dvd_fill(ARG(1), id); RET(1);
}
HLE(DVDOpen) {
    char path[400]; read_cstr(ARG(0), path, sizeof path);
    int id = dvd_lookup(path);
    static int n;
    if (id <= 0 || dvd_entries[id].dir || n++ < 40 || dvd_verbose()) hle_log("[dvd] Open(%s) -> %d\n", path, id);
    if (id <= 0 || dvd_entries[id].dir) { RET(0); return; }
    dvd_fill(ARG(1), id); RET(1);
}
HLE(DVDClose) { RET(1); }

static int dvd_read(uint32_t fi, uint32_t buf, uint32_t len, uint32_t off) {
    int id = (int)rd32(fi + 0x30);
    static int n;
    if (n++ < 400 || dvd_verbose()) hle_log("[dvd] lecture entree=%d (%s) len=%u off=%u -> %08X\n", id, (id > 0 && id < dvd_count) ? dvd_entries[id].path : "?", len, off, buf);
    if (id <= 0 || id >= dvd_count) return -1;
    FILE* f = pbr_fopen(dvd_entries[id].path, "rb");
    if (!f) return -1;
    int got = 0;
#ifdef _WIN32
    if (_fseeki64(f, (long long)off, SEEK_SET) == 0) got = (int)fread(PPC_MEM(buf), 1, len, f);
#else
    if (fseeko(f, (off_t)off, SEEK_SET) == 0) got = (int)fread(PPC_MEM(buf), 1, len, f);
#endif
    fclose(f);
    if (got < (int)len && got >= 0) memset(PPC_MEM(buf) + got, 0, len - (uint32_t)got);
    return (int)len < got ? (int)len : (got > 0 ? (int)len : got);
}
HLE(DVDReadPrio) { RET(dvd_read(ARG(0), ARG(1), ARG(2), ARG(3))); }

typedef struct { uint32_t cb, fi; int result; } dvd_done;
static dvd_done dvd_pending[256];
static void dvd_complete(void* p) {
    dvd_done* d = (dvd_done*)p;
    static int nc;
    if (nc++ < 80 || dvd_verbose()) hle_log("[dvd] fin de lecture asynchrone fi=%08X result=%d callback=%08X\n", d->fi, d->result, d->cb);
    wr32(d->fi + 0x0C, 0);       /* DVD_STATE_END */
    uint32_t cb = d->cb, fi = d->fi; int r = d->result;
    d->cb = 0; d->fi = 0;
    if (cb) irq_call(cb, (uint32_t)r, fi, 0);
}
HLE(DVDReadAsyncPrio) {
    uint32_t fi = ARG(0), cb = ARG(4);
    int r = dvd_read(fi, ARG(1), ARG(2), ARG(3));
    wr32(fi + 0x0C, 1);          /* DVD_STATE_BUSY jusqu'au callback */
    wr32(fi + 0x38, cb);
    for (int i = 0; i < 256; i++) if (!dvd_pending[i].fi) {
        dvd_pending[i] = (dvd_done){ cb, fi, r };
        sched_post(host_now_us() + 300, dvd_complete, &dvd_pending[i]);
        RET(1); return;
    }
    hle_log("[dvd] trop de lectures asynchrones\n"); abort();
}
HLE(DVDGetCommandBlockStatus) { RET(rd32(ARG(0) + 0x0C)); }
HLE(DVDGetDriveStatus) { RET(0); }
static void dvd_cancel_complete(void* p) {
    dvd_done* d = (dvd_done*)p;
    uint32_t cb = d->cb, fi = d->fi;
    d->cb = 0; d->fi = 0;
    if (cb) irq_call(cb, 0, fi, 0);
}
static void dvd_cancel_block(uint32_t fi) {
    if (!fi) return;
    for (int i = 0; i < 256; i++) if (dvd_pending[i].fi == fi) {
        sched_unpost(dvd_complete, &dvd_pending[i]);
        dvd_pending[i].cb = 0; dvd_pending[i].fi = 0;
    }
    wr32(fi + 0x0C, 10);         /* DVD_STATE_CANCELED */
}
HLE(DVDCancel) { dvd_cancel_block(ARG(0)); RET(0); }
HLE(DVDCancelAsync) {
    uint32_t fi = ARG(0), cb = ARG(1);
    dvd_cancel_block(fi);
    if (cb) {
        for (int i = 0; i < 256; i++) if (!dvd_pending[i].fi) {
            dvd_pending[i] = (dvd_done){ cb, fi, 0 };
            sched_post(host_now_us() + 100, dvd_cancel_complete, &dvd_pending[i]);
            break;
        }
    }
    RET(1);
}
HLE(DVDSetAutoInvalidation) { RET(1); }
HLE(DVDResume) { RET(1); }
HLE(DVDGetCurrentDiskID) { RET(0x80000000u); }
HLE(DVDSetAutoFatalMessaging) { RET(1); }
HLE(DVDCompareDiskID) { RET(1); }
