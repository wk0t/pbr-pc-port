/* Chargeur : image DOL -> mémoire Wii, données basses de l'OS, puis __start dans le thread principal. */
#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "gx.h"
#include "menu.h"

#ifdef _WIN32
/* Conversions UTF-8 -> UTF-16 avec repli CP_ACP pour ouvrir les fichiers dans tout dossier Windows (accents, CJK, cyrillique...). */
static int pbr_to_wide(const char* s, wchar_t* out, int cap) {
    if (!s || !out || cap <= 0) return 0;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, cap);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s, -1, out, cap);
    return n > 0;
}
FILE* pbr_fopen(const char* path, const char* mode) {
    wchar_t wp[1024], wm[32];
    if (!pbr_to_wide(path, wp, 1024) || !pbr_to_wide(mode, wm, 32)) return fopen(path, mode);
    return _wfopen(wp, wm);
}
int pbr_mkdir(const char* path) {
    wchar_t wp[1024];
    if (!pbr_to_wide(path, wp, 1024)) return CreateDirectoryA(path, NULL) != 0;
    return CreateDirectoryW(wp, NULL) != 0;
}
int pbr_file_info(const char* path, int* is_dir, uint32_t* size_low) {
    wchar_t wp[1024];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!pbr_to_wide(path, wp, 1024)) return 0;
    if (!GetFileAttributesExW(wp, GetFileExInfoStandard, &a)) return 0;
    if (is_dir) *is_dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (size_low) *size_low = a.nFileSizeLow;
    return 1;
}
int pbr_remove_file(const char* path) {
    wchar_t wp[1024];
    return pbr_to_wide(path, wp, 1024) ? (DeleteFileW(wp) != 0) : (DeleteFileA(path) != 0);
}
int pbr_remove_dir(const char* path) {
    wchar_t wp[1024];
    return pbr_to_wide(path, wp, 1024) ? (RemoveDirectoryW(wp) != 0) : (RemoveDirectoryA(path) != 0);
}

static void get_utf8_argv(int* argc_io, char*** argv_io) {
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (!wargv || wargc <= 0) return;
    char** uargv = (char**)calloc((size_t)wargc + 1, sizeof(char*));
    if (!uargv) { LocalFree(wargv); return; }
    for (int i = 0; i < wargc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0) n = 1;
        uargv[i] = (char*)malloc((size_t)n);
        if (uargv[i]) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, uargv[i], n, NULL, NULL);
    }
    LocalFree(wargv);
    *argc_io = wargc;
    *argv_io = uargv;
}
#else
FILE* pbr_fopen(const char* path, const char* mode) { return fopen(path, mode); }
int pbr_mkdir(const char* path) { return mkdir(path, 0755) == 0; }
int pbr_file_info(const char* path, int* is_dir, uint32_t* size_low) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (is_dir) *is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    if (size_low) *size_low = (uint32_t)st.st_size;
    return 1;
}
int pbr_remove_file(const char* path) { return unlink(path) == 0; }
int pbr_remove_dir(const char* path) { return rmdir(path) == 0; }
static void get_utf8_argv(int* argc_io, char*** argv_io) { (void)argc_io; (void)argv_io; }
#endif

int ppc_rt_init(void);
void input_set_script(const char* spec);
extern const char* g_nand_root;
uint32_t g_arena_lo;

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static int load_dol(const char* path, uint32_t* entry) {
    FILE* f = pbr_fopen(path, "rb");
    if (!f) { fprintf(stderr, "DOL introuvable : %s\n", path); return -1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* d = (uint8_t*)malloc((size_t)n);
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); return -1; }
    fclose(f);
    uint32_t end = 0;
    /* Le BSS de l'en-tête DOL recouvre .sdata/.sdata2 : il doit être effacé AVANT le chargement des sections. */
    memset(PPC_MEM(be32(d + 0xD8)), 0, be32(d + 0xDC));
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(d + 4 * i), addr = be32(d + 0x48 + 4 * i), size = be32(d + 0x90 + 4 * i);
        if (!size) continue;
        memcpy(PPC_MEM(addr), d + off, size);
        if (addr + size > end) end = addr + size;
    }
    uint32_t bss = be32(d + 0xD8), bsz = be32(d + 0xDC);
    if (bss + bsz > end) end = bss + bsz;
    *entry = be32(d + 0xE0);
    /* La pile du thread principal (r1 = 0x80653050 d'après __init_registers) occupe les 64 Kio qui suivent le BSS :
     * l'arène MEM1 doit commencer au-dessus, sinon le tas écrase la pile. */
    if (end < 0x80653050u) end = 0x80653050u;
    g_arena_lo = (end + 0x1F) & ~0x1Fu;
    free(d);
    return 0;
}

static void lowmem_init(void) {
    memcpy(PPC_MEM(0x80000000u), "RPBP01", 6);
    wr32(0x80000018u, 0x5D1C9EA3u);   /* signature disque Wii */
    wr32(0x80000020u, 0x0D15EA5Eu);   /* démarrage normal */
    wr32(0x80000024u, 1);
    wr32(0x80000028u, 0x01800000u);   /* taille MEM1 */
    wr32(0x8000002Cu, 0x00000023u);   /* console Wii retail */
    wr32(0x800000CCu, 1);             /* PAL */
    wr32(0x800000F0u, 0x01800000u);
    wr32(0x800000F8u, 243000000u);
    wr32(0x800000FCu, 729000000u);
    wr32(0x80003100u, 0x01800000u); wr32(0x80003104u, 0x01800000u);
    wr32(0x80003108u, 0x81800000u);
    wr32(0x80003118u, 0x04000000u); wr32(0x8000311Cu, 0x04000000u);
    wr32(0x80003120u, 0x93400000u);
    wr32(0x80003124u, 0x90002000u); wr32(0x80003128u, 0x933E0000u);
    wr32(0x80003130u, 0x933E0000u); wr32(0x80003134u, 0x93400000u);
    wr32(0x80003138u, 0x00000011u);   /* Hollywood */
    wr32(0x80003140u, 0x00150204u);   /* IOS21 v2.4 (attendu par NWC24Config) */
    wr32(0x80003144u, 0x00070309u);   /* date de build IOS (09/03/2007 BCD) */
}

int g_cfg_scale = 1, g_cfg_aniso = 0;
int input_reads(void);
/* Diagnostic de l'interpréteur de séquences (fn_8022B4BC) : PBR_VMJOB=adresse du job, PBR_HOOKFROM=image, PBR_HOOKN=lignes */
void ppc_vmdbg(ppc_ctx* c, uint32_t job, uint32_t curp) {
    static int init, left, from; static uint32_t want;
    (void)c;
    if (!init) { init = 1; const char* e = getenv("PBR_VMJOB"); want = e ? (uint32_t)strtoul(e, NULL, 16) : 0; e = getenv("PBR_HOOKFROM"); from = e ? atoi(e) : 0; e = getenv("PBR_HOOKN"); left = e ? atoi(e) : 300; }
    if (!want || job != want || left <= 0 || input_reads() < from) return;
    left--;
    uint32_t cur = rd32(curp), sp = rd32(job + 0x14);
    hle_log("[vm] img %d cur=%08X ins=%08X sp=%08X lim=%08X top=%04X/%08X x150=%X\n", input_reads(), cur, rd32(cur), sp, rd32(job + 0x154), rd16(sp), rd32(sp + 4), rd32(job + 0x150));
}
void ppc_dbgv(uint32_t tag, uint32_t v, uint32_t x) {
    static int init, left, from;
    if (!init) { init = 1; const char* e = getenv("PBR_DBGVFROM"); from = e ? atoi(e) : -1; left = 300; }
    if (from < 0 || left <= 0 || input_reads() < from) return;
    left--; hle_log("[dbgv] img %d tag=%02X v=%08X x=%08X\n", input_reads(), tag, v, x);
    if (tag == 0xA1 && v == 0) {   /* échec d'allocation : état de la liste libre du tas MEM2 (EXPH 0x91552000) */
        uint32_t h = 0x91552000u, n = rd32(h + 0x40), tot = 0, mx = 0; int k = 0;
        hle_log("[dbgv] tas : tag=%08X libres tete=%08X queue=%08X\n", rd32(h), rd32(h + 0x3C), rd32(h + 0x40));
        while (n >= 0x90000000u && n < 0x94000000u && k < 4000) { uint32_t sz = rd32(n + 4); tot += sz; if (sz > mx) mx = sz; if (k < 24) hle_log("   libre %08X taille %X\n", n, sz); k++; n = rd32(n + 8); }
        hle_log("[dbgv] %d blocs libres, total %X, plus grand %X\n", k, tot, mx);
    }
}
static int vmc_on(void) {
    static int init, left, from;
    if (!init) { init = 1; const char* e = getenv("PBR_VMCALLFROM"); from = e ? atoi(e) : -1; e = getenv("PBR_VMCALLN"); left = e ? atoi(e) : 600; }
    if (from < 0 || left <= 0 || input_reads() < from) return 0;
    left--; return 1;
}
void ppc_vmcall(uint32_t job, uint32_t type, uint32_t id) {
    if (vmc_on()) hle_log("[call] img %d job=%08X(id %X) type=%u fn=%04X\n", input_reads(), job, rd32(job + 0x178), type, id & 0xFFFFu);
}
void ppc_vmres(uint32_t job, uint32_t r3) {
    if (vmc_on()) hle_log("[res]  ret=%u val=%04X/%08X\n", r3, rd16(job + 0x1C), rd32(job + 0x20));
}
#if defined(PPC_TRACE) && defined(_WIN32)
#include <windows.h>
uint32_t ppc_trace_ring[1024], ppc_trace_lr[1024];
void ppc_trace_dump(void);
int input_reads(void);
void ppc_hook(uint32_t a, ppc_ctx* c) {
    static uint8_t mask[0x100000]; static int init, from, left;
    if (!init) {
        init = 1; const char* wf = getenv("PBR_HOOKFN");
        const char* e1 = getenv("PBR_HOOKFROM"); const char* e2 = getenv("PBR_HOOKN");
        from = e1 ? atoi(e1) : 0; left = e2 ? atoi(e2) : 200;
        while (wf && *wf) { char* e; uint32_t x = (uint32_t)strtoul(wf, &e, 16); if (e == wf) break; if (((x - 0x80004000u) >> 2) < 0x100000) mask[(x - 0x80004000u) >> 2] = 1; wf = (*e == ',') ? e + 1 : e; }
    }
    if (!mask[(a - 0x80004000u) >> 2] || left <= 0 || input_reads() < from) return;
    left--;
    uint32_t o = (a == 0x8022B4BCu) ? c->r[4] : c->r[3];   /* job */
    if (o < 0x80000000u || o >= 0x94000000u) { hle_log("[hook] img %d %08X r3=%08X r4=%08X r5=%08X r6=%08X lr=%08X\n", input_reads(), a, c->r[3], c->r[4], c->r[5], c->r[6], c->lr); return; }
    hle_log("[hook] img %d %08X r3=%08X r4=%08X r5=%08X lr=%08X job: flags=%X timer=%08X cnt=%u id=%X\n", input_reads(), a, c->r[3], c->r[4], c->r[5], c->lr, rd32(o), rd32(o + 4), rd32(o + 8), rd32(o + 0x178));
}
void ppc_clk_check(uint32_t a) {
    static int done, armed; if (done) return;
    uint32_t id = rd32(0x80000000u);
    if (!armed) { if (id == 0x52504250u /* "RBP0" */) armed = 1; return; }
    if (id != 0x52504250u) {   /* le début de la mémoire basse (identifiant du jeu) a été écrasé */
        done = 1; hle_log("[clk] 0x80000000 ecrase (%08X, 0xF8=%u) ; premiere fonction vue apres : %08X\n", id, rd32(0x800000F8u), a); ppc_trace_dump();
    }
}
volatile uint32_t ppc_trace_pos;
uint32_t ppc_enter_counts[0x100000];
static uint32_t snaps[2][0x100000];
void ppc_snap(int k) { memcpy(snaps[k], ppc_enter_counts, sizeof ppc_enter_counts); if (k == 0) memset(snaps[1], 0, sizeof snaps[1]); }
/* Fonctions appelées entre les instantanés 1 et 2 mais pas entre 0 et 1 (fenêtres de même durée). */
void ppc_snap_report(void) {
    static uint32_t base[0x100000];
    hle_log("[diff] fonctions les plus appelees pendant la fenetre 2 :\n");
    (void)base;
    static uint32_t w2c[0x100000];
    for (uint32_t i = 0; i < 0x100000; i++) {
        uint32_t w2 = ppc_enter_counts[i] - snaps[1][i], w1 = snaps[1][i] - snaps[0][i];
        w2c[i] = w2 > w1 ? w2 - w1 : 0;     /* augmentation d'appels pendant la fenêtre 2 */
    }
    for (int k = 0; k < 120; k++) {
        uint32_t best = 0, bi = 0;
        for (uint32_t i = 0; i < 0x100000; i++) if (w2c[i] > best) { best = w2c[i]; bi = i; }
        if (!best) break;
        hle_log("  %08X x%u (fenetre 1 : %u)\n", 0x80004000u + bi * 4, best, snaps[1][bi] - snaps[0][bi]);
        w2c[bi] = 0;
    }
    {   /* PBR_WATCHFN=adresse,adresse,... : compteurs d'appels (fenêtre 1 et fenêtre 2) de fonctions précises */
        const char* wf = getenv("PBR_WATCHFN");
        while (wf && *wf) {
            char* e; uint32_t a = (uint32_t)strtoul(wf, &e, 16);
            if (e == wf) break;
            uint32_t i = (a - 0x80004000u) >> 2;
            if (i < 0x100000) hle_log("  [watch] %08X fenetre 1 : %u  fenetre 2 : %u\n", a, snaps[1][i] - snaps[0][i], ppc_enter_counts[i] - snaps[1][i]);
            wf = (*e == ',') ? e + 1 : e;
        }
    }
    /* fonctions les plus appelées pendant la fenêtre 2 (boucle d'attente éventuelle) */
    hle_log("[diff] fonctions les plus appelees pendant la fenetre 2 (absolu) :\n");
    for (uint32_t i = 0; i < 0x100000; i++) w2c[i] = ppc_enter_counts[i] - snaps[1][i];
    for (int k = 0; k < 40; k++) {
        uint32_t best = 0, bi = 0;
        for (uint32_t i = 0; i < 0x100000; i++) if (w2c[i] > best) { best = w2c[i]; bi = i; }
        if (!best) break;
        hle_log("  %08X x%u\n", 0x80004000u + bi * 4, best);
        w2c[bi] = 0;
    }
}

/* Échantillonneur : toutes les ms, on note la dernière fonction entrée (approximation de la fonction courante). */
static uint32_t prof_counts[(0x00400000u) / 4];
static volatile int prof_run;
static DWORD WINAPI sampler(LPVOID p) {
    (void)p;
    while (prof_run) {
        /* on remonte dans la trace jusqu'à une fonction « utile » (hors utilitaires de sauvegarde de registres et de mémoire) */
        uint32_t a = 0;
        for (uint32_t k = 1; k <= 12; k++) { a = ppc_trace_ring[(ppc_trace_pos - k) & 1023u]; if (!((a >= 0x801C7000u && a < 0x801C7200u) || (a >= 0x80004000u && a < 0x80004400u))) break; }
        uint32_t i = (a - 0x80004000u) >> 2;
        if (i < sizeof prof_counts / 4) prof_counts[i]++;
        Sleep(1);
    }
    return 0;
}
static void prof_report(void) {
    hle_log("[profil] fonctions les plus echantillonnees :\n");
    for (int k = 0; k < 30; k++) {
        uint32_t best = 0, bi = 0;
        for (uint32_t i = 0; i < sizeof prof_counts / 4; i++) if (prof_counts[i] > best) { best = prof_counts[i]; bi = i; }
        if (!best) break;
        hle_log("  %08X %u\n", 0x80004000u + bi * 4, best);
        prof_counts[bi] = 0;
    }
}
void ppc_trace_dump(void) {
    uint32_t pos = ppc_trace_pos;
    hle_log("[trace] dernieres fonctions (fonction <- lr) :\n");
    for (uint32_t i = pos - 24; i != pos; i++) hle_log("  %08X <- %08X\n", ppc_trace_ring[i & 1023u], ppc_trace_lr[i & 1023u]);
}
static DWORD WINAPI watchdog(LPVOID p) {
    Sleep((DWORD)(intptr_t)p * 1000);
    { extern void sched_dump(void); sched_dump(); }
    {   /* fonctions les plus appelées depuis le démarrage (compteurs d'entrée) */
        static uint32_t tmp[0x100000]; memcpy(tmp, ppc_enter_counts, sizeof tmp);
        hle_log("[appels] fonctions les plus appelees :\n");
        for (int k = 0; k < 70; k++) {
            uint32_t best = 0, bi = 0; for (uint32_t i = 0; i < 0x100000; i++) if (tmp[i] > best) { best = tmp[i]; bi = i; }
            if (!best) break;
            hle_log("  %08X %u\n", 0x80004000u + bi * 4, best); tmp[bi] = 0;
        }
    }
    if (prof_run) { prof_run = 0; prof_report(); }
    uint32_t pos = ppc_trace_pos;
    hle_log("[watchdog] dernieres fonctions appelees (fonction <- lr ; la plus recente en dernier) :\n");
    for (uint32_t i = pos - 40; i != pos; i++) hle_log("  %08X <- %08X\n", ppc_trace_ring[i & 1023u], ppc_trace_lr[i & 1023u]);
    fflush(NULL); ExitProcess(3);
    return 0;
}
#endif

#ifdef PPC_TRACE
static LONG WINAPI crash_handler(EXCEPTION_POINTERS* e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    uint32_t pos = ppc_trace_pos;
    hle_log("[crash] exception %08lX a l'adresse hote %p", code, e->ExceptionRecord->ExceptionAddress);
    if (code == EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters >= 2)
        hle_log(" (acces %s %p ; base memoire Wii %p)", e->ExceptionRecord->ExceptionInformation[0] ? "ecriture" : "lecture", (void*)e->ExceptionRecord->ExceptionInformation[1], (void*)ppc_mem);
    {
        ppc_ctx* c = sched_current_ctx();
        hle_log("\n[crash] r1=%08X r3=%08X r4=%08X r5=%08X r6=%08X r11=%08X r12=%08X r31=%08X lr=%08X\n", c->r[1], c->r[3], c->r[4], c->r[5], c->r[6], c->r[11], c->r[12], c->r[31], c->lr);
    }
    hle_log("[crash] dernieres fonctions (fonction <- lr) :\n");
    for (uint32_t i = pos - 24; i != pos; i++) hle_log("  %08X <- %08X\n", ppc_trace_ring[i & 1023u], ppc_trace_lr[i & 1023u]);
    fflush(NULL); ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

/* --hostprof fichier : échantillonne l'adresse d'instruction hôte du fil principal (1 ms) et écrit l'histogramme « adresse relative au module,
 * échantillons » toutes les 5 s (résolution des symboles hors ligne avec nm). Disponible dans toutes les versions. */
#ifdef _WIN32
#include <windows.h>
/* Chien de garde (toujours actif hors --det) : si le jeu ne lit plus les manettes pendant 5 s alors qu'il n'est pas en pause, le journal
 * reçoit l'état des threads du jeu (pile d'appels invitée) et l'adresse hôte où se trouvent le fil CPU et le fil GP, puis recommence
 * toutes les 10 s tant que le blocage dure. Sert à diagnostiquer les gels signalés en jeu (aléatoires, non reproduits en --det). */
static HANDLE wd_cpu;
static DWORD WINAPI watchdog_main(LPVOID p) {
    (void)p;
    extern int input_reads_count(void); extern volatile int g_paused, g_menu_open, g_bg_paused; extern HANDLE gp_thread_handle(void); extern void sched_dump(void);
    int last = -1, still = 0;
    for (;;) {
        Sleep(1000);
        int r = input_reads_count();
        if (r != last || g_paused || g_bg_paused || g_menu_open || r < 120) { last = r; still = 0; continue; }
        if (++still != 5 && (still < 5 || (still - 5) % 10)) continue;
        hle_log("[watchdog] le jeu ne lit plus les manettes depuis %d s (lecture %d)\n", still, r);
        HANDLE th[2] = { wd_cpu, gp_thread_handle() };
        for (int k = 0; k < 2; k++) {
            if (!th[k]) continue;
            CONTEXT ctx; memset(&ctx, 0, sizeof ctx); ctx.ContextFlags = CONTEXT_CONTROL;
            if (SuspendThread(th[k]) != (DWORD)-1) {
                if (GetThreadContext(th[k], &ctx)) hle_log("[watchdog] fil %s : RIP=%p (module %p)\n", k ? "GP" : "CPU", (void*)ctx.Rip, (void*)GetModuleHandleA(NULL));
                ResumeThread(th[k]);
            }
        }
        sched_dump();
        hle_log_flush();
    }
    return 0;
}

static HANDLE hp_thread, hp_target; static const char* hp_path;   /* PBR_PROFGP=1 : échantillonne le fil GP au lieu du fil CPU */
static struct { uintptr_t rip; unsigned n; } hp_tab[1 << 16];
static DWORD WINAPI hostprof(LPVOID p) {
    (void)p; DWORD last = GetTickCount(); uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    for (;;) {
        Sleep(1);
        { extern HANDLE gp_thread_handle(void); hp_target = (getenv("PBR_PROFGP") && gp_thread_handle()) ? gp_thread_handle() : hp_thread; }
        CONTEXT cx; cx.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(hp_target) == (DWORD)-1) continue;
        int ok = GetThreadContext(hp_target, &cx);
        ResumeThread(hp_target);
        if (ok) { uintptr_t r = (uintptr_t)cx.Rip; uint32_t h = (uint32_t)((r >> 2) * 2654435761u) & 0xFFFF; for (int k = 0; k < 64; k++, h = (h + 1) & 0xFFFF) if (!hp_tab[h].rip || hp_tab[h].rip == r) { hp_tab[h].rip = r; hp_tab[h].n++; break; } }
        if (GetTickCount() - last > 5000) {
            last = GetTickCount(); FILE* f = fopen(hp_path, "w");
            if (f) {
                for (int i = 0; i < (1 << 16); i++) if (hp_tab[i].rip) {
                    HMODULE m = NULL; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)hp_tab[i].rip, &m);
                    if ((uintptr_t)m == base || !m) fprintf(f, "%llx %u\n", (unsigned long long)(hp_tab[i].rip - base), hp_tab[i].n);
                    else { char nm[260] = "?"; GetModuleFileNameA(m, nm, sizeof nm); fprintf(f, "MOD %s %llx %u\n", nm, (unsigned long long)(hp_tab[i].rip - (uintptr_t)m), hp_tab[i].n); }
                }
                fclose(f);
            }
        }
    }
    return 0;
}
#endif /* _WIN32 */

/* Erreur bloquante au démarrage : journal + boîte de dialogue (sauf essais sans fenêtre), pour que l'utilisateur sache quoi faire
 * au lieu d'un jeu qui se ferme sans rien dire. Le lanceur reconnaît aussi les codes de sortie (2 : disque, 3 : OpenGL). */
static void fatal_box(const wchar_t* title, const wchar_t* text, const char* logline) {
    fprintf(stderr, "%s\n", logline); fflush(stderr);
#ifdef _WIN32
    if (g_show_window) MessageBoxW(NULL, text, title, MB_OK | MB_ICONERROR);
#else
    (void)title; (void)text;
#endif
}

#ifdef __ANDROID__
#include <SDL_main.h>
int SDL_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    get_utf8_argv(&argc, &argv);
#if defined(PPC_TRACE) && defined(_WIN32)
    AddVectoredExceptionHandler(1, crash_handler);
#endif
    if (argc > 1 && !strcmp(argv[1], "--padlist")) { extern void input_padlist(void); input_padlist(); return 0; }
#ifdef _WIN32
    for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--hostprof")) {
        hp_path = argv[i + 1]; DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &hp_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CreateThread(NULL, 0, hostprof, NULL, 0, NULL);
    }
#endif
    {   /* pbr-settings.cfg (écrit par le menu en jeu et par le lanceur) ; les options de la ligne de commande ci-dessous le surchargent */
        extern void settings_load(void); extern void settings_apply_startup(void); extern void gxr_set_quality(int, int); extern int g_start_fullscreen; extern Settings g_set;
        int use_cfg = getenv("PBR_NOSETTINGS") == NULL;   /* essais automatiques (--det, --hidden) : jamais de reglages utilisateur, pour des resultats reproductibles */
        for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--det") || !strcmp(argv[i], "--hidden")) use_cfg = 0;
        if (use_cfg) settings_load();
        g_cfg_scale = g_set.scale; g_cfg_aniso = g_set.aniso; gxr_set_quality(g_cfg_scale, g_cfg_aniso); g_start_fullscreen = g_set.fullscreen; settings_apply_startup();
        g_widescreen = g_set.widescreen;
    }
#ifdef _WIN32
    const char* dol = "research\\extracted\\RPBP01\\sys\\main.dol";
    g_files_root = "research\\extracted\\RPBP01\\files";
#else
    const char* dol = "research/extracted/RPBP01/sys/main.dol";
    g_files_root = "research/extracted/RPBP01/files";
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dol") && i + 1 < argc) dol = argv[++i];
        else if (!strcmp(argv[i], "--files") && i + 1 < argc) g_files_root = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc) { g_shot_frame = atoi(argv[i + 1]); g_shot_path = argv[i + 2]; i += 2; }
        else if (!strcmp(argv[i], "--shot-every") && i + 2 < argc) { g_shot_every = atoi(argv[i + 1]); g_shot_dir = argv[i + 2]; i += 2; }
        else if (!strcmp(argv[i], "--exit-after-shot")) g_exit_after_shot = 1;
        else if (!strcmp(argv[i], "--hidden")) g_show_window = 0;
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) input_set_script(argv[++i]);
        else if (!strcmp(argv[i], "--pointer") && i + 2 < argc) { extern float fixed_px, fixed_py; fixed_px = (float)atof(argv[i + 1]); fixed_py = (float)atof(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--path") && i + 1 < argc) { extern void input_set_path(const char*); input_set_path(argv[++i]); }
        else if (!strcmp(argv[i], "--diff") && i + 1 < argc) { extern int diff_at; diff_at = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--nand") && i + 1 < argc) g_nand_root = argv[++i];
        else if (!strcmp(argv[i], "--mute")) { extern int g_audio_mute; g_audio_mute = 1; }
        else if (!strcmp(argv[i], "--hostprof") && i + 1 < argc) i++;
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) { extern void input_set_auto(const char*); input_set_auto(argv[++i]); }
        else if (!strcmp(argv[i], "--det")) { extern int g_det; g_det = 1; }
        else if (!strcmp(argv[i], "--upscale") && i + 1 < argc) { extern void gxr_set_upscale(int, int); int u = atoi(argv[++i]); g_set.upscale = u < 0 ? 0 : u > 6 ? 6 : u; gxr_set_upscale(g_set.upscale, g_set.sharp); }   /* 1 FSR1, 2 NIS, 3 CAS, 4 SGSR, 5 TSR, 6 Lanczos-3 */
        else if (!strcmp(argv[i], "--sharp") && i + 1 < argc) { extern void gxr_set_upscale(int, int); g_set.sharp = atoi(argv[++i]); gxr_set_upscale(g_set.upscale, g_set.sharp); }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) { extern void gxr_set_quality(int, int); extern int g_cfg_aniso; g_cfg_scale = atoi(argv[++i]); g_set.scale = g_cfg_scale; gxr_set_quality(g_cfg_scale, g_cfg_aniso); }
        else if (!strcmp(argv[i], "--aniso") && i + 1 < argc) { extern void gxr_set_quality(int, int); g_cfg_aniso = atoi(argv[++i]); g_set.aniso = g_cfg_aniso; gxr_set_quality(g_cfg_scale, g_cfg_aniso); }
        else if (!strcmp(argv[i], "--msaa") && i + 1 < argc) { int m = atoi(argv[++i]); g_set.msaa = (m == 2 || m == 4 || m == 8) ? m : 0; gxr_set_msaa(g_set.msaa); }
        else if (!strcmp(argv[i], "--aa") && i + 1 < argc) { int a = atoi(argv[++i]); g_set.aa = a < 0 ? 0 : a > 3 ? 3 : a; }
        else if (!strcmp(argv[i], "--fpscap") && i + 1 < argc) { int f = atoi(argv[++i]); g_set.fpscap = (f == -1 || f == 0 || f == 60 || f == 90 || f == 120 || f == 144 || f == 165 || f == 240) ? f : 60; }
        else if (!strcmp(argv[i], "--framegen") && i + 1 < argc) { int g = atoi(argv[++i]); g_set.framegen = g < 0 ? 0 : g > 2 ? 2 : g; }
        else if (!strcmp(argv[i], "--ssao") && i + 1 < argc) { int s = atoi(argv[++i]); g_set.ssao = s < 0 ? 0 : s > 2 ? 2 : s; }
        else if (!strcmp(argv[i], "--bloom") && i + 1 < argc) { int b2 = atoi(argv[++i]); g_set.bloom = b2 < 0 ? 0 : b2 > 2 ? 2 : b2; }
        else if (!strcmp(argv[i], "--tonemap") && i + 1 < argc) { int t = atoi(argv[++i]); g_set.tonemap = t < 0 ? 0 : t > 3 ? 3 : t; }
        else if (!strcmp(argv[i], "--vibrance") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.vibrance = v < 0 ? 0 : v > 200 ? 200 : v; }
        else if (!strcmp(argv[i], "--crt") && i + 1 < argc) { int c2 = atoi(argv[++i]); g_set.crt = c2 < 0 ? 0 : c2 > 2 ? 2 : c2; }
        else if (!strcmp(argv[i], "--overscan") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.overscan = v < 0 ? 0 : v > 8 ? 8 : v; }
        else if (!strcmp(argv[i], "--texfilter") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.texfilter = v < 0 ? 0 : v > 2 ? 2 : v; }
        else if (!strcmp(argv[i], "--lodbias") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.lodbias = v < -8 ? -8 : v > 8 ? 8 : v; }
        else if (!strcmp(argv[i], "--deband")) g_set.deband = 1;
        else if (!strcmp(argv[i], "--colorblind") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.colorblind = v < 0 ? 0 : v > 3 ? 3 : v; }
        else if (!strcmp(argv[i], "--vignette") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.vignette = v < 0 ? 0 : v > 100 ? 100 : v; }
        else if (!strcmp(argv[i], "--grain") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.grain = v < 0 ? 0 : v > 100 ? 100 : v; }
        else if (!strcmp(argv[i], "--aspect") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.aspect = v < 0 ? 0 : v > 4 ? 4 : v; }
        else if (!strcmp(argv[i], "--monitor") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.monitor = v < 0 ? 0 : v > 8 ? 8 : v; }
        else if (!strcmp(argv[i], "--clipcursor")) g_set.clipcursor = 1;
        else if (!strcmp(argv[i], "--hud-pos") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.hud_pos = v < 0 ? 0 : v > 3 ? 3 : v; }
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.show_fps = v < 0 ? 0 : v > 2 ? 2 : v; }
        else if (!strcmp(argv[i], "--ffspeed") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.ffspeed = (v == 0 || (v >= 2 && v <= 4)) ? v : 2; }
        else if (!strcmp(argv[i], "--bgmute")) g_set.bgmute = 1;
        else if (!strcmp(argv[i], "--lowlat")) g_set.lowlat = 1;
        else if (!strcmp(argv[i], "--audiobuf") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.audiobuf = v < 0 ? 0 : v > 2 ? 2 : v; }
        else if (!strcmp(argv[i], "--stereowidth") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.stereowidth = v < 0 ? 0 : v > 200 ? 200 : v; }
        else if (!strcmp(argv[i], "--no-limiter")) g_set.limiter = 0;
        else if (!strcmp(argv[i], "--ptrsens") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.ptrsens = v < 50 ? 50 : v > 200 ? 200 : v; }
        else if (!strcmp(argv[i], "--deadzone") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.deadzone = v < 5 ? 5 : v > 40 ? 40 : v; }
        else if (!strcmp(argv[i], "--rumble-str") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.rumble_str = (v == 25 || v == 50 || v == 75 || v == 100) ? v : 100; }
        else if (!strcmp(argv[i], "--invy")) g_set.invy = 1;
        else if (!strcmp(argv[i], "--no-rumble")) g_set.rumble = 0;
        else if (!strcmp(argv[i], "--window") && i + 2 < argc) { extern void platform_set_window(int, int); platform_set_window(atoi(argv[i + 1]), atoi(argv[i + 2])); i += 2; }
        else if (!strcmp(argv[i], "--fullscreen")) { extern int g_start_fullscreen; g_start_fullscreen = 1; }
        else if (!strcmp(argv[i], "--wide")) { g_widescreen = 1; g_set.widescreen = 1; }      /* écran large 16:9 (rendu natif du jeu) */
        else if (!strcmp(argv[i], "--no-wide")) { g_widescreen = 0; g_set.widescreen = 0; }
        else if (!strcmp(argv[i], "--uncapped")) { extern int g_uncapped; g_uncapped = 1; g_set.limit60 = 0; }
        else if (!strcmp(argv[i], "--lang") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.language = v < 1 ? 1 : v > 6 ? 6 : v; }        /* langue de la console (SCGetLanguage) */
        else if (!strcmp(argv[i], "--soundmode") && i + 1 < argc) { int v = atoi(argv[++i]); g_set.soundmode = v < 0 ? 0 : v > 2 ? 2 : v; }
        else if (!strcmp(argv[i], "--clock") && i + 1 < argc) g_set.clock = strtoll(argv[++i], NULL, 10);                                      /* AAAAMMJJHHMM ; 0 = horloge du PC */
        else if (!strcmp(argv[i], "--speed") && i + 1 < argc) { extern double g_speed; g_speed = atof(argv[++i]); if (g_speed < 0.1) g_speed = 1.0; }
        else if (!strcmp(argv[i], "--net")) { extern int g_net_enable; g_net_enable = 1; }
        else if (!strcmp(argv[i], "--net-port") && i + 1 < argc) { extern int g_net_port; g_net_port = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--net-peer") && i + 1 < argc) { extern const char* g_net_peer; g_net_peer = argv[++i]; }
        else if (!strcmp(argv[i], "--ds-save") && i + 1 < argc) { extern const char* g_ds_save_path; g_ds_save_path = argv[++i]; }
#if defined(PPC_TRACE) && defined(_WIN32)
        else if (!strcmp(argv[i], "--profile")) { prof_run = 1; CreateThread(NULL, 0, sampler, NULL, 0, NULL); }
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) CreateThread(NULL, 0, watchdog, (LPVOID)(intptr_t)atoi(argv[++i]), 0, NULL);
#endif
    }
    if (g_widescreen) hle_log("[video] ecran large 16:9 (SCGetAspectRatio = 1)\n");
    {   /* essais --det : NAND séparée (sans la sauvegarde du joueur), sauf --nand explicite ; les scénarios partent d'une nouvelle partie */
        extern int g_det; int has_nand = 0;
        for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--nand")) has_nand = 1;
#ifdef _WIN32
        if (g_det && !has_nand) g_nand_root = "build\\recomp\\nand_det";
#else
        if (g_det && !has_nand) g_nand_root = "build/recomp/nand_det";
#endif
    }
    {   /* réglages de la console Wii, lus par le jeu au démarrage ; en --det la base de temps reste déterministe */
        extern int g_sys_language, g_sys_soundmode, g_det; extern void ppc_set_clock(long long);
        g_sys_language = g_set.language; g_sys_soundmode = g_set.soundmode;
        if (!g_det) ppc_set_clock(g_set.clock);
        hle_log("[console] langue %d, son %d, horloge %s %lld (base de temps : %llu s depuis le 01/01/2000)\n", g_sys_language, g_sys_soundmode, g_set.clock ? "fixee" : "du PC", g_set.clock,
                (unsigned long long)(ppc_timebase() / 60750000ULL));
    }
    if (ppc_rt_init()) { fprintf(stderr, "memoire Wii indisponible\n"); return 2; }
#ifdef _WIN32
    { extern int g_det; if (!g_det && !getenv("PBR_NOWATCHDOG")) { DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &wd_cpu, 0, FALSE, DUPLICATE_SAME_ACCESS); CreateThread(NULL, 0, watchdog_main, NULL, 0, NULL); } }
#endif
    uint32_t entry;
    if (load_dol(dol, &entry)) {
        fatal_box(L"Pokémon Battle Revolution — disque introuvable",
                  L"Le programme du jeu (sys\\main.dol) est introuvable ou illisible.\n\nPréparez le jeu depuis le lanceur avec l'image de votre disque, ou indiquez --dol et --files.",
                  "main.dol introuvable ou illisible");
        return 2;
    }
    lowmem_init();
    gx_init_state();
    if (!g_show_window && !getenv("PBR_AUDIO_NULL")) { extern int g_audio_mute; g_audio_mute = 1; }   /* essais sans fenêtre : pas de sortie audio */
    { extern int audio_out_init(void); audio_out_init(); }
    if (platform_init() || gxr_init()) {
        fatal_box(L"Pokémon Battle Revolution — OpenGL 3.3 indisponible",
                  L"Impossible de créer l'affichage OpenGL 3.3 nécessaire au jeu.\n\n"
                  L"• Installez ou mettez à jour le pilote de votre carte graphique (NVIDIA, AMD ou Intel) : le pilote « Carte vidéo de base Microsoft » ne suffit pas.\n"
                  L"• Branchez l'écran sur la carte graphique qui doit afficher le jeu.\n"
                  L"• En Bureau à distance, l'affichage peut être refusé ou limité : lancez le jeu directement sur le PC.",
                  "fenetre / OpenGL indisponibles (voir le journal)");
        return 3;
    }
    { extern int g_det; const char* e = getenv("PBR_GXTHREAD"); int want = e ? atoi(e) : !g_det; if (want) gp_start(); }   /* fil GP : actif par défaut, sauf en mode déterministe (--det) ou PBR_GXTHREAD=0 */
#ifdef _WIN32
    {   /* MMCSS Windows « Games » sur le fil CPU principal (chargement dynamique avrt.dll). */
        extern int g_det;
        if (!g_det) {
            typedef HANDLE (WINAPI* PFN_AvSetMm)(LPCWSTR, LPDWORD);
            HMODULE av = LoadLibraryA("avrt.dll");
            PFN_AvSetMm fn = av ? (PFN_AvSetMm)(void*)GetProcAddress(av, "AvSetMmThreadCharacteristicsW") : NULL;
            DWORD tidx = 0;
            if (fn) fn(L"Games", &tidx);
        }
    }
#endif
    hle_log("[boot] DOL charge, entree %08X, arene MEM1 basse %08X\n", entry, g_arena_lo);
    sched_run(entry, 0x805147D8u, 0x80500000u);
    hle_log("[boot] fin du planificateur\n");
    return 0;
}
