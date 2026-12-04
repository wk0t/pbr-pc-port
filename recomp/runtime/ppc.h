/* Runtime de recompilation statique PowerPC 750CL (Broadway) -> C.
 *
 * Mémoire : un bloc de 512 Mo réservé ; l'adresse effective est masquée avec
 * 0x1FFFFFFF (MEM1 0x80000000/0xC0000000 -> 0x00000000, MEM2 0x90000000/0xD0000000
 * -> 0x10000000). Les octets sont stockés dans l'ordre Wii (big-endian) et
 * échangés à chaque accès.
 */
#ifndef PBR_PPC_H
#define PBR_PPC_H
#include <math.h>
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef union { double d; uint64_t u; } ppc_fpr;

typedef struct ppc_ctx {
    uint32_t r[32];
    ppc_fpr f[32];      /* ps0 */
    double ps1[32];     /* ps1 (simple précision, rangée dans un double) */
    uint8_t cr[32];     /* bit par octet ; cr[0] = bit 0 (MSB, LT de CR0) */
    uint32_t lr, ctr, msr, fpscr;
    uint8_t xer_so, xer_ov, xer_ca, xer_bc;
    uint32_t gqr[8];
    uint32_t spr[1024]; /* autres SPR (HID0.., WPAR, DMA..., L2CR) */
    uint32_t sr[16];
} ppc_ctx;

extern uint8_t* ppc_mem;
typedef void (*ppc_fn)(ppc_ctx*);

/* Trace d'entrée de fonction (compilée avec -DPPC_TRACE=1) : anneau global lu par le chien de garde. */
#ifdef PPC_TRACE
extern uint32_t ppc_trace_ring[1024], ppc_trace_lr[1024];
extern volatile uint32_t ppc_trace_pos;
extern uint32_t ppc_enter_counts[0x100000];
void ppc_clk_check(uint32_t a);   /* diagnostic : première entrée de fonction après la remise à zéro de 0x800000F8 */
void ppc_hook(uint32_t a, ppc_ctx* c);   /* diagnostic : PBR_HOOKFN=adresses (hex, séparées par des virgules), PBR_HOOKFROM=image, PBR_HOOKN=nombre de lignes */
/* Préemption : un fil hôte lève ppc_irq_pending quand une interruption (tick audio, retrace, GP) est due ; le code du jeu la sert à l'entrée de la fonction suivante si MSR[EE] est actif (comme une vraie interruption). */
extern volatile int ppc_irq_pending;
void ppc_irq_check(ppc_ctx* c);
#define PPC_PREEMPT() do { if (__builtin_expect(ppc_irq_pending, 0)) ppc_irq_check(c); } while (0)
#define PPC_ENTER(a) (ppc_hook(a, c), ppc_clk_check(a), ppc_enter_counts[((a) - 0x80004000u) >> 2]++, ppc_trace_lr[ppc_trace_pos & 1023u] = c->lr, ppc_trace_ring[ppc_trace_pos++ & 1023u] = (a))
#else
extern volatile int ppc_irq_pending;
void ppc_irq_check(ppc_ctx* c);
#define PPC_ENTER(a) ((void)0)   /* la préemption aux entrées de fonction (PPC_PREEMPT) a été essayée : sans gain mesuré sur l'audio et plus lente ; désactivée */
#endif

/* Cache verrouillé (« Locked Cache », 16 Kio à 0xE0000000, activé par LCEnable) : sans traitement particulier, le masquage 0x1FFFFFFF le ferait
 * coïncider avec le début de MEM1 (0x80000000, variables du système : horloge du bus, tables d'interruptions...) que les écritures du jeu écrasaient.
 * Le bit 29 (propre à 0xE0000000 dans l'espace de la Wii) le déplace en 0x04000000, zone inutilisée du bloc hôte. */
#define PPC_PHYS(a) ((((uint32_t)(a)) & 0x1FFFFFFFu) | ((((uint32_t)(a)) & 0x20000000u) >> 3))
#define PPC_MEM(a) (ppc_mem + PPC_PHYS(a))
#ifdef PPC_READ_ADDR
void ppc_read_watch(uint32_t a);
#define PPC_RW(a) do { if ((uint32_t)(a) == (PPC_READ_ADDR)) ppc_read_watch((uint32_t)(a)); } while (0)
#else
#define PPC_RW(a) ((void)0)
#endif
static inline __attribute__((always_inline)) uint32_t rd32(uint32_t a) { uint32_t v; PPC_RW(a); memcpy(&v, PPC_MEM(a), 4); return __builtin_bswap32(v); }
static inline __attribute__((always_inline)) uint32_t rd16(uint32_t a) { uint16_t v; memcpy(&v, PPC_MEM(a), 2); return __builtin_bswap16(v); }
static inline __attribute__((always_inline)) uint32_t rd8(uint32_t a) { return *PPC_MEM(a); }
static inline __attribute__((always_inline)) uint32_t rd16s(uint32_t a) { return (uint32_t)(int32_t)(int16_t)rd16(a); }
static inline __attribute__((always_inline)) uint64_t rd64(uint32_t a) { uint64_t v; memcpy(&v, PPC_MEM(a), 8); return __builtin_bswap64(v); }
/* Accès RAM directs (pile r1 et zones SDA r2/r13) : jamais en 0xCC00xxxx ni en cache verrouillé 0xE000xxxx.
 * Supprime le branchement PPC_IS_HW, la barrière d'alias gx_hw_store et le masquage bit 29 sur ~40 % des accès mémoire. */
static inline __attribute__((always_inline)) uint32_t rd32_ram(uint32_t a) { uint32_t v; PPC_RW(a); memcpy(&v, ppc_mem + (a & 0x1FFFFFFFu), 4); return __builtin_bswap32(v); }
static inline __attribute__((always_inline)) uint32_t rd16_ram(uint32_t a) { uint16_t v; memcpy(&v, ppc_mem + (a & 0x1FFFFFFFu), 2); return __builtin_bswap16(v); }
static inline __attribute__((always_inline)) uint32_t rd8_ram(uint32_t a) { return ppc_mem[a & 0x1FFFFFFFu]; }
static inline __attribute__((always_inline)) uint32_t rd16s_ram(uint32_t a) { return (uint32_t)(int32_t)(int16_t)rd16_ram(a); }
static inline __attribute__((always_inline)) uint64_t rd64_ram(uint32_t a) { uint64_t v; memcpy(&v, ppc_mem + (a & 0x1FFFFFFFu), 8); return __builtin_bswap64(v); }
/* Write-gather pipe du GPU : toute écriture vers 0xCC008000 alimente le processeur de commandes GX. */
void gx_wgpipe(uint64_t value, int size);
#define PPC_IS_WGP(a) (((uint32_t)(a) >> 12) == 0xCC008u)
/* Registres matériels 0xCC00xxxx : le write-gather pipe (0xCC008000) alimente le GPU ou, quand la FIFO du processeur n'est pas reliée à celle du GPU
 * (enregistrement d'une liste d'affichage), la mémoire ; les registres PI (FIFO du processeur) et CP (liaison) sont observés. Renvoie 1 si l'écriture
 * est entièrement traitée (pas d'écriture mémoire). */
int gx_hw_store(uint32_t a, uint64_t value, int size);
#define PPC_IS_HW(a) (((uint32_t)(a) >> 16) == 0xCC00u)
/* Point d'observation d'écriture (diagnostic) : -DPPC_WATCH_ADDR=0xADRESSE */
#ifdef PPC_WATCH_ADDR
void ppc_write_watch(uint32_t a, int size, uint64_t v);
#define PPC_WW(a, size, v) do { uint32_t a_ = (a); if (a_ + (size) > (PPC_WATCH_ADDR) && a_ < (PPC_WATCH_ADDR) + 4) ppc_write_watch(a_, (size), (v)); } while (0)
#else
#define PPC_WW(a, size, v) ((void)0)
#endif
static inline __attribute__((always_inline)) void wr32(uint32_t a, uint32_t v) {
    if (__builtin_expect(PPC_IS_HW(a), 0) && gx_hw_store(a, v, 4)) return;
    PPC_WW(a, 4, v);
    v = __builtin_bswap32(v); memcpy(PPC_MEM(a), &v, 4);
}
static inline __attribute__((always_inline)) void wr16(uint32_t a, uint32_t v) {
    if (__builtin_expect(PPC_IS_HW(a), 0) && gx_hw_store(a, v & 0xFFFFu, 2)) return;
    PPC_WW(a, 2, v & 0xFFFFu);
    uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(PPC_MEM(a), &x, 2);
}
static inline __attribute__((always_inline)) void wr8(uint32_t a, uint32_t v) {
    if (__builtin_expect(PPC_IS_HW(a), 0) && gx_hw_store(a, v & 0xFFu, 1)) return;
    PPC_WW(a, 1, v & 0xFFu);
    *PPC_MEM(a) = (uint8_t)v;
}
static inline __attribute__((always_inline)) void wr64(uint32_t a, uint64_t v) {
    if (__builtin_expect(PPC_IS_HW(a), 0) && gx_hw_store(a, v, 8)) return;
    PPC_WW(a, 8, v);
    v = __builtin_bswap64(v); memcpy(PPC_MEM(a), &v, 8);
}
static inline __attribute__((always_inline)) float rdf32(uint32_t a) { uint32_t v = rd32(a); float f; memcpy(&f, &v, 4); return f; }
static inline __attribute__((always_inline)) void wrf32(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); wr32(a, v); }
static inline __attribute__((always_inline)) void wr32_ram(uint32_t a, uint32_t v) { PPC_WW(a, 4, v); v = __builtin_bswap32(v); memcpy(ppc_mem + (a & 0x1FFFFFFFu), &v, 4); }
static inline __attribute__((always_inline)) void wr16_ram(uint32_t a, uint32_t v) { PPC_WW(a, 2, v & 0xFFFFu); uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(ppc_mem + (a & 0x1FFFFFFFu), &x, 2); }
static inline __attribute__((always_inline)) void wr8_ram(uint32_t a, uint32_t v) { PPC_WW(a, 1, v & 0xFFu); ppc_mem[a & 0x1FFFFFFFu] = (uint8_t)v; }
static inline __attribute__((always_inline)) void wr64_ram(uint32_t a, uint64_t v) { PPC_WW(a, 8, v); v = __builtin_bswap64(v); memcpy(ppc_mem + (a & 0x1FFFFFFFu), &v, 8); }
static inline __attribute__((always_inline)) float rdf32_ram(uint32_t a) { uint32_t v = rd32_ram(a); float f; memcpy(&f, &v, 4); return f; }
static inline __attribute__((always_inline)) void wrf32_ram(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); wr32_ram(a, v); }

#define R(n) (c->r[n])
#define F(n) (c->f[n].d)
#define FU(n) (c->f[n].u)
#define P1(n) (c->ps1[n])

/* Hors du jeu : appels indirects et sauts dynamiques. */
void ppc_call_addr(ppc_ctx* c, uint32_t addr);
void ppc_jump_addr(ppc_ctx* c, uint32_t addr);
void ppc_syscall(ppc_ctx* c);
void ppc_stub(ppc_ctx* c, const char* name);
void ppc_watch(ppc_ctx* c, uint32_t addr, int exit);
void ppc_unimplemented(ppc_ctx* c, uint32_t addr, uint32_t raw);
uint64_t ppc_timebase(void);

/* --- registre de conditions --- */
static inline __attribute__((always_inline)) void ppc_set_cr(ppc_ctx* c, int f, int lt, int gt, int eq) {
    uint32_t w = (uint32_t)(uint8_t)lt | ((uint32_t)(uint8_t)gt << 8) | ((uint32_t)(uint8_t)eq << 16) | ((uint32_t)c->xer_so << 24);
    memcpy(&c->cr[4 * f], &w, 4);
}
static inline __attribute__((always_inline)) void ppc_cmp_s(ppc_ctx* c, int f, int32_t a, int32_t b) { ppc_set_cr(c, f, a < b, a > b, a == b); }
static inline __attribute__((always_inline)) void ppc_cmp_u(ppc_ctx* c, int f, uint32_t a, uint32_t b) { ppc_set_cr(c, f, a < b, a > b, a == b); }
static inline __attribute__((always_inline)) uint32_t ppc_rc(ppc_ctx* c, uint32_t v) { ppc_set_cr(c, 0, (int32_t)v < 0, (int32_t)v > 0, v == 0); return v; }
static inline __attribute__((always_inline)) void ppc_fcmp(ppc_ctx* c, int f, double a, double b) {
    int un = isnan(a) || isnan(b);
    uint32_t lt = (uint32_t)(!un && a < b), gt = (uint32_t)(!un && a > b), eq = (uint32_t)(!un && a == b);
    uint32_t w = lt | (gt << 8) | (eq << 16) | ((uint32_t)un << 24);
    memcpy(&c->cr[4 * f], &w, 4);
    c->fpscr = (c->fpscr & ~0xF000u) | (lt << 15) | (gt << 14) | (eq << 13) | ((uint32_t)un << 12);
}
static inline uint32_t ppc_mfcr(const ppc_ctx* c) { uint32_t v = 0; for (int i = 0; i < 32; i++) v = (v << 1) | (c->cr[i] & 1); return v; }
static inline void ppc_mtcrf(ppc_ctx* c, uint32_t crm, uint32_t v) {
    for (int f = 0; f < 8; f++) if (crm & (0x80u >> f)) for (int b = 0; b < 4; b++) c->cr[4 * f + b] = (uint8_t)((v >> (31 - (4 * f + b))) & 1);
}

/* --- entiers --- */
static inline __attribute__((always_inline)) uint32_t ppc_rotl(uint32_t v, uint32_t n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
static inline __attribute__((always_inline)) uint32_t ppc_mask(uint32_t mb, uint32_t me) {
    uint32_t a = 0xFFFFFFFFu >> mb, b = 0xFFFFFFFFu << (31 - me);
    return mb <= me ? (a & b) : (a | b);
}
static inline __attribute__((always_inline)) uint32_t ppc_addc(ppc_ctx* c, uint32_t a, uint32_t b) { uint64_t t = (uint64_t)a + b; c->xer_ca = (uint8_t)(t >> 32); return (uint32_t)t; }
static inline __attribute__((always_inline)) uint32_t ppc_adde(ppc_ctx* c, uint32_t a, uint32_t b) { uint64_t t = (uint64_t)a + b + c->xer_ca; c->xer_ca = (uint8_t)(t >> 32); return (uint32_t)t; }
static inline __attribute__((always_inline)) uint32_t ppc_subfc(ppc_ctx* c, uint32_t a, uint32_t b) { uint64_t t = (uint64_t)(~a) + b + 1; c->xer_ca = (uint8_t)(t >> 32); return (uint32_t)t; }
static inline __attribute__((always_inline)) uint32_t ppc_subfe(ppc_ctx* c, uint32_t a, uint32_t b) { uint64_t t = (uint64_t)(~a) + b + c->xer_ca; c->xer_ca = (uint8_t)(t >> 32); return (uint32_t)t; }
static inline uint32_t ppc_addme(ppc_ctx* c, uint32_t a) { return ppc_adde(c, a, 0xFFFFFFFFu); }
static inline uint32_t ppc_subfme(ppc_ctx* c, uint32_t a) { return ppc_subfe(c, a, 0xFFFFFFFFu); }
static inline uint32_t ppc_addze(ppc_ctx* c, uint32_t a) { return ppc_adde(c, a, 0); }
static inline uint32_t ppc_subfze(ppc_ctx* c, uint32_t a) { return ppc_subfe(c, a, 0); }
static inline uint32_t ppc_divw(uint32_t a, uint32_t b) {
    int32_t x = (int32_t)a, y = (int32_t)b;
    if (y == 0 || (x == INT32_MIN && y == -1)) return x < 0 ? 0xFFFFFFFFu : 0;
    return (uint32_t)(x / y);
}
static inline uint32_t ppc_divwu(uint32_t a, uint32_t b) { return b ? a / b : 0; }
static inline uint32_t ppc_mulhw(uint32_t a, uint32_t b) { return (uint32_t)(((int64_t)(int32_t)a * (int64_t)(int32_t)b) >> 32); }
static inline uint32_t ppc_mulhwu(uint32_t a, uint32_t b) { return (uint32_t)(((uint64_t)a * b) >> 32); }
static inline uint32_t ppc_slw(uint32_t a, uint32_t n) { n &= 63; return n >= 32 ? 0 : a << n; }
static inline uint32_t ppc_srw(uint32_t a, uint32_t n) { n &= 63; return n >= 32 ? 0 : a >> n; }
static inline uint32_t ppc_sraw(ppc_ctx* c, uint32_t a, uint32_t n) {
    n &= 63; int32_t s = (int32_t)a;
    if (n >= 32) { c->xer_ca = (uint8_t)(s < 0); return s < 0 ? 0xFFFFFFFFu : 0; }
    c->xer_ca = (uint8_t)(s < 0 && n && (a & ((1u << n) - 1)) != 0);
    return (uint32_t)(s >> n);
}
static inline __attribute__((always_inline)) uint32_t ppc_cntlzw(uint32_t a) { return a ? (uint32_t)__builtin_clz(a) : 32u; }
static inline void ppc_tw(ppc_ctx* c, uint32_t to, uint32_t a, uint32_t b, uint32_t addr, uint32_t raw) {
    int32_t sa = (int32_t)a, sb = (int32_t)b;
    if (((to & 16) && sa < sb) || ((to & 8) && sa > sb) || ((to & 4) && a == b) || ((to & 2) && a < b) || ((to & 1) && a > b))
        ppc_unimplemented(c, addr, raw);
}

/* --- virgule flottante --- */
static inline __attribute__((always_inline)) double ppc_sgl(double x) { return (double)(float)x; }
static inline __attribute__((always_inline)) uint64_t ppc_fctiw(double x, int toward_zero) {
    int32_t v;
    if (isnan(x)) v = INT32_MIN;
    else {
        double r = toward_zero ? trunc(x) : nearbyint(x);
        v = r >= 2147483647.0 ? INT32_MAX : r <= -2147483648.0 ? INT32_MIN : (int32_t)r;
    }
    return 0xFFF8000000000000ull | (uint32_t)v;
}
static inline __attribute__((always_inline)) double ppc_fsel(double a, double b, double cc) { return a >= 0.0 ? cc : b; }
static inline double ppc_fres(double x) { return (double)(1.0f / (float)x); }
static inline double ppc_frsqrte(double x) { return 1.0 / sqrt(x); }

/* Chargements et rangements quantifiés (GQR). */
/* 2^e exact (e dans [-126, 127]) sans appel à ldexp. */
static inline float ppc_pow2(int e) { uint32_t u = (uint32_t)(127 + e) << 23; float f; memcpy(&f, &u, 4); return f; }
static inline float ppc_dequant(uint32_t addr, uint32_t type, int scale) {
    float v;
    switch (type) {
    case 4: v = (float)rd8(addr); break;
    case 5: v = (float)rd16(addr); break;
    case 6: v = (float)(int8_t)rd8(addr); break;
    case 7: v = (float)(int16_t)rd16(addr); break;
    default: return rdf32(addr);
    }
    return v * ppc_pow2(-scale);
}
static inline uint32_t ppc_qsize(uint32_t type) { return type == 4 || type == 6 ? 1 : type == 5 || type == 7 ? 2 : 4; }
/* Cas flottant (GQR de type 0 à 3, le plus courant) intégré à l'appelant ; cas quantifiés hors ligne. Sans always_inline, gcc
 * gardait ppc_psq_l/st en appels (~7 % du fil CPU en combat, profil --hostprof). */
static __attribute__((noinline)) void ppc_psq_l_q(ppc_ctx* c, int d, uint32_t ea, int w, uint32_t g);
static __attribute__((noinline)) void ppc_psq_st_q(ppc_ctx* c, int s, uint32_t ea, int w, uint32_t g);
static inline __attribute__((always_inline)) void ppc_psq_l(ppc_ctx* c, int d, uint32_t ea, int w, int i) {
    uint32_t g = c->gqr[i];
    if (__builtin_expect(!((g >> 16) & 4), 1)) { F(d) = (double)rdf32(ea); P1(d) = w ? 1.0 : (double)rdf32(ea + 4); return; }
    ppc_psq_l_q(c, d, ea, w, g);
}
static inline __attribute__((always_inline)) void ppc_psq_st(ppc_ctx* c, int s, uint32_t ea, int w, int i) {
    uint32_t g = c->gqr[i];
    if (__builtin_expect(!(g & 4), 1)) { wrf32(ea, (float)F(s)); if (!w) wrf32(ea + 4, (float)P1(s)); return; }
    ppc_psq_st_q(c, s, ea, w, g);
}
/* Variantes RAM directes (pile r1, zones SDA r2/r13) : sautent PPC_IS_HW, gx_hw_store et le décalage bit 29. */
static inline __attribute__((always_inline)) void ppc_psq_l_ram(ppc_ctx* c, int d, uint32_t ea, int w, int i) {
    uint32_t g = c->gqr[i];
    if (__builtin_expect(!((g >> 16) & 4), 1)) { F(d) = (double)rdf32_ram(ea); P1(d) = w ? 1.0 : (double)rdf32_ram(ea + 4); return; }
    ppc_psq_l_q(c, d, ea, w, g);
}
static inline __attribute__((always_inline)) void ppc_psq_st_ram(ppc_ctx* c, int s, uint32_t ea, int w, int i) {
    uint32_t g = c->gqr[i];
    if (__builtin_expect(!(g & 4), 1)) { wrf32_ram(ea, (float)F(s)); if (!w) wrf32_ram(ea + 4, (float)P1(s)); return; }
    ppc_psq_st_q(c, s, ea, w, g);
}
static __attribute__((noinline, unused)) void ppc_psq_l_q(ppc_ctx* c, int d, uint32_t ea, int w, uint32_t g) {
    uint32_t type = (g >> 16) & 7;
    int sc = (int)((g >> 24) & 63); if (sc & 32) sc -= 64;
    uint32_t sz = ppc_qsize(type);
    F(d) = (double)ppc_dequant(ea, type, sc);
    P1(d) = w ? 1.0 : (double)ppc_dequant(ea + sz, type, sc);
}
static inline void ppc_quant_store(uint32_t addr, double v, uint32_t type, int scale) {
    float x = (float)v * ppc_pow2(scale);
    switch (type) {
    case 4: { int t = isnan(x) ? 0 : x < 0 ? 0 : x > 255 ? 255 : (int)x; wr8(addr, t); } break;
    case 5: { int t = isnan(x) ? 0 : x < 0 ? 0 : x > 65535 ? 65535 : (int)x; wr16(addr, t); } break;
    case 6: { int t = isnan(x) ? 0 : x < -128 ? -128 : x > 127 ? 127 : (int)x; wr8(addr, (uint32_t)t); } break;
    case 7: { int t = isnan(x) ? 0 : x < -32768 ? -32768 : x > 32767 ? 32767 : (int)x; wr16(addr, (uint32_t)t); } break;
    default: wrf32(addr, (float)v); break;
    }
}
static __attribute__((noinline, unused)) void ppc_psq_st_q(ppc_ctx* c, int s, uint32_t ea, int w, uint32_t g) {
    uint32_t type = (g >> 0) & 7;
    int sc = (int)((g >> 8) & 63); if (sc & 32) sc -= 64;
    uint32_t sz = ppc_qsize(type);
    ppc_quant_store(ea, F(s), type, sc);
    if (!w) ppc_quant_store(ea + sz, P1(s), type, sc);
}

#ifdef __cplusplus
}
#endif
#endif
