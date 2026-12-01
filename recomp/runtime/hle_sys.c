/* HLE : initialisation OS, journal (OSReport/OSPanic), VI, DVD. */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "gx.h"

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
    abort();
}
HLE(OSFatal) { hle_log("[OSFatal] message fatal du jeu (lr=%08X)\n", c->lr); abort(); }

/* ------------------------------------------------------------------ VI */

int g_uncapped;
#define VI_KEY 0xFFFF0001u
static uint32_t vi_pre_cb, vi_post_cb, vi_next_fb;
static uint32_t vi_retraces;
static uint64_t vi_due;
unsigned g_vi_behind_n, g_drawdone_n;   /* retraces retardés (GP en retard), jetons « draw done » : journal [perf] */
static int vi_running;

extern int g_paused;
/* Un seul retrace en attente à la fois, repéré par une génération : un retrace devenu caduc (remplacé par un autre) est ignoré. Quand le GP a
 * une image de retard, le retrace n'est plus reprogrammé toutes les 500 µs (attente active du planificateur, qui ralentissait le fil GP sur
 * un cœur partagé) : le fil GP le relance dès qu'il termine une image (vi_gp_frame_done), avec un repli à 4 ms. */
static volatile LONG rt_gen, rt_armed;
/* Crochet d'entrée de FieldBattleDTO_New (0x803DA174, hle.txt) : PBR_FORCE_BT=val réécrit le type de
 * combat (r3 -> DTO[0]) AVANT la construction du BattleSystem, pour exercer le setup complet 2v2.
 * Inactif par défaut. */
int force_dto_bt(ppc_ctx* c) {
    static int bt = -1;
    if (bt < 0) { const char* e = getenv("PBR_FORCE_BT"); bt = e ? atoi(e) : 0; }
    if (bt) { static int n; if (n++ < 4) hle_log("[force_bt] DTO_New r3=%08X r4=%08X -> %d\n", c->r[3], c->r[4], bt); c->r[4] = (uint32_t)bt; }
    return 0;   /* laisser le corps s'exécuter */
}
/* Crochet d'entrée du constructeur du BattleSystem (fn_803AB534, hle.txt) : ApplicationManager_Args
 * renvoie le global 0x80630018 (le DTO courant) ; DTO[0] = battleType, lu au case 3 pour créer les
 * battlers. Le réécrire ici force le type AVANT le dimensionnement (setup 2v2 complet). */
static int g_force_bt_ctor_logged;
int force_battle_sys_type(ppc_ctx* c) {
    static int bt = -1;
    if (bt < 0) { const char* e = getenv("PBR_FORCE_BT"); bt = e ? atoi(e) : 0; }
    if (bt) {
        /* Le DTO du combat se lit via le global lbl_806405F4 (struct Unk806405F4 : +0 battleType, +4 dto),
         * PAS via 0x80630018. fn_803D9D1C copie sUnk806405F4->battleType dans dto->battleType (DSbridge.cpp:461)
         * AVANT d'appeler ce crochet : on réécrit les deux ici, avant que BattleSys_New (inliné dans le corps)
         * ne dimensionne les battlers depuis dto->battleType. Ce crochet tourne à chaque frame de combat :
         * journalisation unique (un log par frame noierait le journal). */
        uint32_t s = rd32(0x806405F4u);
        if (s >= 0x80000000u && s < 0x94000000u) {
            uint32_t dto = rd32(s + 4);
            if (!g_force_bt_ctor_logged) {
                g_force_bt_ctor_logged = 1;
                hle_log("[force_bt] ctor struct=%08X battleType=%u dto=%08X dtoType=%u -> %d\n",
                        s, rd32(s), dto, dto >= 0x80000000u && dto < 0x94000000u ? rd32(dto) : 0, bt);
            }
            wr32(s, (uint32_t)bt);
            if (dto >= 0x80000000u && dto < 0x94000000u) wr32(dto, (uint32_t)bt);
        }
    }
    return 0;
}
static void retrace_tick(void* arg);
static void rt_post(uint64_t when) { LONG g = InterlockedIncrement(&rt_gen); sched_post(when, retrace_tick, (void*)(intptr_t)g); }
void vi_gp_frame_done(void) { if (rt_armed && InterlockedExchange(&rt_armed, 0)) rt_post(host_now_us()); }   /* fil GP */
static void retrace_tick(void* arg) {
    if ((LONG)(intptr_t)arg != rt_gen) return;   /* caduc */
    extern volatile int g_bg_paused;
    if (g_paused || g_bg_paused) { gp_present(); rt_post(host_now_us() + 16667); vi_due = host_now_us(); return; }   /* menu en jeu : pas de retrace pour le jeu, l'image figée reste affichée */
    if (gp_behind()) {   /* le GP a une image de retard : le retrace attend (le jeu ralentit au rythme du GPU) */
        g_vi_behind_n++;
        if (PBR_ENVF("PBR_OLDBEHIND")) { rt_post(host_now_us() + 500); return; }   /* ancien comportement (comparaison) */
        rt_post(host_now_us() + 4000);                                       /* repli */
        InterlockedExchange(&rt_armed, 1);
        if (!gp_behind() && InterlockedExchange(&rt_armed, 0)) rt_post(host_now_us());   /* image terminée entre-temps */
        return;
    }   /* le GP a plus de 2 images de retard : le retrace attend (le jeu ralentit au rythme du GPU) */
    vi_retraces++;
    /* Horloges du bus et du CPU : le jeu les remet à zéro peu après OSInit. Rétablies, elles rendent réel le temps calculé par le jeu
     * (conversions ticks -> ms) et le démarrage devient ~80 s plus long avec un écran noir (comportement à étudier) ; on garde donc
     * le comportement validé (valeurs à zéro) par défaut. PBR_BUSFIX=1 les rétablit à chaque retrace (essais). */
    if (PBR_ENVF("PBR_BUSFIX")) { if (rd32(0x800000F8u) != 243000000u) wr32(0x800000F8u, 243000000u); if (rd32(0x800000FCu) != 729000000u) wr32(0x800000FCu, 729000000u); }
    {   /* PBR_FORCE_BT=val : crochet de TEST (inactif par défaut) — force battleSys->battleType (champ 0x2C du
         * BattleSystem pointé par le global lbl_806405C0) à chaque retrace, pour exercer le rendu/logique des
         * combats doubles (val=3 = BATTLE_TYPE_TRAINER_DOUBLES) sans carte double débloquée dans la sauvegarde. */
        static int bt = -1;
        if (bt < 0) { const char* e = getenv("PBR_FORCE_BT"); bt = e ? atoi(e) : 0; }
        if (bt) {
            uint32_t bs = rd32(0x806405C0u);
            if (bs >= 0x80000000u && bs < 0x94000000u && rd32(bs + 0x23C0u) != 0)   /* battleInitialized */
                wr32(bs + 0x2C, (uint32_t)bt);
            /* Ne PAS forcer le compteur de battlers (0x44) après init : le tableau n'a que 2 entrées
             * en solo, forcer 4 plante la logique (gel observé, run bt7). Le setup 2v2 complet exige
             * de patcher le DTO AVANT le constructeur (voir force_battle_sys_type / force_dto_bt). */
        }
    }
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
            extern unsigned long long g_sched_idle_tsc, g_spin_tsc; static unsigned long long lt; static uint64_t lq; unsigned long long t = __builtin_ia32_rdtsc();
            double r = (lq && now > lq) ? (double)(t - lt) / ((double)(now - lq) / 1000.0) : 0; lt = t; lq = now;
            if (r > 0) hle_log("[perf] fil CPU : inactif %.0f ms, attente active endormie %.0f ms ; retraces retardes %u, draw done %u\n", g_sched_idle_tsc / r, g_spin_tsc / r, g_vi_behind_n, g_drawdone_n);
            g_sched_idle_tsc = g_spin_tsc = 0; g_vi_behind_n = g_drawdone_n = 0;
        }
    }
    vi_due += 16667;
    if (g_uncapped) vi_due = host_now_us();   /* --uncapped : pas de limiteur a 60 Hz (le jeu avance aussi vite que la machine le permet) */
    uint64_t now = host_now_us();
    if (vi_due + 100000 < now) vi_due = now;  /* rattrapage borné */
    rt_post(vi_due);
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
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(host, GetFileExInfoStandard, &a)) return -1;
    if (dvd_count >= DVD_MAX_ENTRIES) return -1;
    int id = dvd_count++;
    strcpy(dvd_entries[id].path, host);
    dvd_entries[id].dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    dvd_entries[id].size = a.nFileSizeLow;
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
    FILE* f = fopen(dvd_entries[id].path, "rb");
    if (!f) return -1;
    int got = 0;
    if (fseek(f, (long)off, SEEK_SET) == 0) got = (int)fread(PPC_MEM(buf), 1, len, f);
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
HLE(DVDCancel) { RET(0); }
HLE(DVDCancelAsync) { RET(1); }
HLE(DVDSetAutoInvalidation) { RET(1); }
HLE(DVDResume) { RET(1); }
HLE(DVDGetCurrentDiskID) { RET(0x80000000u); }
HLE(DVDSetAutoFatalMessaging) { RET(1); }
HLE(DVDCompareDiskID) { RET(1); }
