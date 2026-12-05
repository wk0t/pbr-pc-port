/* Runtime minimal : mémoire Wii, table des fonctions recompilées, appels dynamiques. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"

#define PPC_MEM_SIZE 0x20000000u
#define PPC_TEXT_BASE 0x80000000u
#define PPC_TEXT_WORDS (0x00800000u / 4)   /* 0x80000000..0x80800000 (borne maximale) */

uint8_t* ppc_mem;
static ppc_fn* ppc_table;
static uint32_t ppc_table_len;
extern const struct { uint32_t addr; ppc_fn fn; } ppc_fn_list[];
extern const size_t ppc_fn_count;

#ifdef _WIN32
/* Commit paresseux dans l'espace réservé 512 Mo de ppc_mem : les 4 plages Wii réelles (MEM1 24 Mo,
 * cache verrouillé 64 Ko, registres HW 1 Mo, MEM2 64 Mo = ~89 Mo) sont engagées au démarrage ;
 * tout accès hors de ces plages dans les 512 Mo est engagé à la volée par blocs de 64 Ko.
 * Économise ~423 Mo de mémoire engagée (Private Commit) dès le lancement sans impacter les performances. */
static LONG WINAPI ppc_mem_veh(EXCEPTION_POINTERS* ex) {
    if (ex->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || ex->ExceptionRecord->NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)ex->ExceptionRecord->ExceptionInformation[1];
    uintptr_t base = (uintptr_t)ppc_mem;
    if (!base || a < base || a >= base + PPC_MEM_SIZE) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t off = (a - base) & ~(uintptr_t)0xFFFFu;
    size_t sz = (off + 0x10000u <= PPC_MEM_SIZE) ? 0x10000u : (size_t)(PPC_MEM_SIZE - off);
    if (VirtualAlloc(ppc_mem + off, sz, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_EXECUTION;
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

int ppc_rt_init(void) {
    if (ppc_mem) return 0;
#ifdef _WIN32
    ppc_mem = (uint8_t*)VirtualAlloc(NULL, PPC_MEM_SIZE, MEM_RESERVE, PAGE_NOACCESS);
    if (!ppc_mem) return -1;
    /* Plages Wii physiques réelles : MEM1 (24 Mo), Locked Cache (64 Ko @ 0x04000000), HW (1 Mo @ 0x0C000000), MEM2 (64 Mo @ 0x10000000). */
    static const struct { uint32_t off, sz; } wii_ranges[4] = {
        { 0x00000000u, 0x01800000u },
        { 0x04000000u, 0x00010000u },
        { 0x0C000000u, 0x00100000u },
        { 0x10000000u, 0x04000000u },
    };
    for (int i = 0; i < 4; i++) {
        if (!VirtualAlloc(ppc_mem + wii_ranges[i].off, wii_ranges[i].sz, MEM_COMMIT, PAGE_READWRITE)) return -1;
    }
    AddVectoredExceptionHandler(0, ppc_mem_veh);
#else
    void* m = mmap(NULL, PPC_MEM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ppc_mem = (m == MAP_FAILED) ? NULL : (uint8_t*)m;
    if (!ppc_mem) return -1;
#endif
    uint32_t max_idx = 0;
    for (size_t i = 0; i < ppc_fn_count; i++) {
        uint32_t idx = (ppc_fn_list[i].addr - PPC_TEXT_BASE) >> 2;
        if (idx < PPC_TEXT_WORDS && idx + 1u > max_idx) max_idx = idx + 1u;
    }
    if (max_idx < 1024u) max_idx = 1024u;
    ppc_table_len = max_idx;
    ppc_table = (ppc_fn*)calloc(ppc_table_len, sizeof(ppc_fn));
    if (!ppc_table) return -1;
    for (size_t i = 0; i < ppc_fn_count; i++) {
        uint32_t idx = (ppc_fn_list[i].addr - PPC_TEXT_BASE) >> 2;
        if (idx < ppc_table_len) ppc_table[idx] = ppc_fn_list[i].fn;
    }
    return 0;
}

ppc_fn ppc_lookup(uint32_t addr) {
    uint32_t idx = (addr - PPC_TEXT_BASE) >> 2;
    return (addr & 3) == 0 && idx < ppc_table_len ? ppc_table[idx] : NULL;
}

void hle_log_flush(void);

static __attribute__((noinline, cold)) void ppc_call_missing(ppc_ctx* c, uint32_t addr) {
    fprintf(stderr, "ppc: appel vers une adresse sans fonction recompilee : 0x%08X (lr=0x%08X)\n", addr, c->lr); fflush(stderr);
    { extern uint32_t g_last_irq_fn, g_last_irq_a0; fprintf(stderr, "ppc: dernier irq_call fn=%08X a0=%08X\n", g_last_irq_fn, g_last_irq_a0);
      if (g_last_irq_a0 >= 0x80000000u && g_last_irq_a0 < 0x94000000u) { for (int i = 0; i < 12; i++) fprintf(stderr, " %08X", rd32(g_last_irq_a0 + 4u * (uint32_t)i)); fprintf(stderr, "\n"); } }
#ifdef PPC_TRACE
    { extern void ppc_trace_dump(void); ppc_trace_dump(); }
#endif
    hle_log_flush();
    abort();
}

void ppc_call_addr(ppc_ctx* c, uint32_t addr) {
    uint32_t idx = (addr - PPC_TEXT_BASE) >> 2;
    ppc_fn fn = __builtin_expect((addr & 3) == 0 && idx < ppc_table_len, 1) ? ppc_table[idx] : NULL;
    if (__builtin_expect(fn != NULL, 1)) { fn(c); return; }
    ppc_call_missing(c, addr);
}

void ppc_jump_addr(ppc_ctx* c, uint32_t addr) { ppc_call_addr(c, addr); }

/* Fin immédiate du processus (fermeture de la fenêtre, fin de capture) : les fibres du jeu ne sont pas arrêtables proprement. */
void hle_log_flush(void);
void ppc_exit_now(void) {
    hle_log_flush(); fflush(NULL);
#ifdef PBR_PGO_GEN
    { extern void __gcov_dump(void); __gcov_dump(); }
#endif
#ifdef _WIN32
    ExitProcess(0);
#else
    _exit(0);
#endif
}

/* sc : dans ce jeu uniquement PPCSync / DCFlushRange / DCStoreRange (vidage de cache) : sans effet sur l'hôte. */
void ppc_syscall(ppc_ctx* c) { (void)c; }

void ppc_unimplemented(ppc_ctx* c, uint32_t addr, uint32_t raw) {
    (void)c; fprintf(stderr, "ppc: instruction non implementee a 0x%08X (0x%08X)\n", addr, raw); fflush(stderr); abort();
}

extern int g_det; uint64_t det_ticks(void);
static uint64_t tb_offset;   /* horloge de la console : base de temps = secondes depuis le 1er janvier 2000 (heure locale), comme le règle l'IPL */
static uint64_t tb_raw(void) {
#ifdef _WIN32
    static double scale;
    LARGE_INTEGER t;
    if (__builtin_expect(scale == 0.0, 0)) { LARGE_INTEGER freq; QueryPerformanceFrequency(&freq); scale = 60750000.0 / (double)freq.QuadPart; }
    QueryPerformanceCounter(&t);
    /* base de temps Wii : 60,75 MHz */
    return (uint64_t)((double)t.QuadPart * scale);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 60750000ULL + (uint64_t)((double)ts.tv_nsec * 0.06075);
#endif
}
uint64_t ppc_timebase(void) {
    if (g_det) return det_ticks();
    return tb_raw() + tb_offset;
}
/* À appeler au démarrage, avant le jeu. clock = 0 : date et heure locales du PC ; sinon AAAAMMJJHHMM (départ fixé, l'horloge avance ensuite).
 * Sans cela la base de temps partait du démarrage du PC : le jeu se croyait début janvier 2000 (dates des combats et des sauvegardes). */
void ppc_set_clock(long long clock) {
#ifdef _WIN32
    SYSTEMTIME st, epoch = { 2000, 1, 0, 1, 0, 0, 0, 0 };
    if (clock) {
        memset(&st, 0, sizeof st);
        st.wYear = (WORD)(clock / 100000000LL); st.wMonth = (WORD)(clock / 1000000 % 100); st.wDay = (WORD)(clock / 10000 % 100);
        st.wHour = (WORD)(clock / 100 % 100); st.wMinute = (WORD)(clock % 100);
    } else GetLocalTime(&st);
    FILETIME a, b;
    if (!SystemTimeToFileTime(&st, &a) || !SystemTimeToFileTime(&epoch, &b)) return;
    uint64_t fa = ((uint64_t)a.dwHighDateTime << 32) | a.dwLowDateTime, fb = ((uint64_t)b.dwHighDateTime << 32) | b.dwLowDateTime;
    if (fa <= fb) return;
    uint64_t secs = (fa - fb) / 10000000ULL, ms = (fa - fb) / 10000ULL % 1000;
    tb_offset = secs * 60750000ULL + ms * 60750ULL - tb_raw();
#else
    struct tm t_cur, t_ep;
    memset(&t_ep, 0, sizeof t_ep);
    t_ep.tm_year = 100; t_ep.tm_mon = 0; t_ep.tm_mday = 1;
    if (clock) {
        memset(&t_cur, 0, sizeof t_cur);
        t_cur.tm_year = (int)(clock / 100000000LL) - 1900;
        t_cur.tm_mon  = (int)(clock / 1000000 % 100) - 1;
        t_cur.tm_mday = (int)(clock / 10000 % 100);
        t_cur.tm_hour = (int)(clock / 100 % 100);
        t_cur.tm_min  = (int)(clock % 100);
        t_cur.tm_isdst = -1;
    } else {
        time_t now = time(NULL);
        localtime_r(&now, &t_cur);
    }
    time_t ta = mktime(&t_cur), tb = mktime(&t_ep);
    if (ta <= tb) return;
    tb_offset = (uint64_t)(ta - tb) * 60750000ULL - tb_raw();
#endif
}
