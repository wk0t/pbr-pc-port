/* Interpréteur du flux de commandes GP du GameCube/Wii : décodage exact, rendu délégué à gx_render.c. */
#define _CRT_SECURE_NO_WARNINGS
#include "pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gx.h"
#include "hle.h"

#define PE_FINISH_HANDLER 0x80280DECu   /* GXFinishInterruptHandler */
#define PE_TOKEN_HANDLER  0x80280D24u   /* GXTokenInterruptHandler  */

gx_state_t gx;

static uint8_t stream[1 << 20];
static size_t stream_len;

void gx_init_state(void) { memset(&gx, 0, sizeof gx); stream_len = 0; }

static inline __attribute__((always_inline)) uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline __attribute__((always_inline)) uint16_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }

/* ---- taille des sommets d'après VCD/VAT --------------------------------------- */

static int comp_size(int fmt) { return fmt <= 1 ? 1 : fmt <= 3 ? 2 : 4; }

static void tex_vat(int vat, int t, int* elems, int* fmt) {
    uint32_t a = gx.vat_a[vat], b = gx.vat_b[vat], c = gx.vat_c[vat];
    switch (t) {
    case 0: *elems = (a >> 21) & 1; *fmt = (a >> 22) & 7; break;
    case 1: *elems = b & 1; *fmt = (b >> 1) & 7; break;
    case 2: *elems = (b >> 9) & 1; *fmt = (b >> 10) & 7; break;
    case 3: *elems = (b >> 18) & 1; *fmt = (b >> 19) & 7; break;
    case 4: *elems = (b >> 27) & 1; *fmt = (b >> 28) & 7; break;
    case 5: *elems = (c >> 5) & 1; *fmt = (c >> 6) & 7; break;
    case 6: *elems = (c >> 14) & 1; *fmt = (c >> 15) & 7; break;
    default: *elems = (c >> 23) & 1; *fmt = (c >> 24) & 7; break;
    }
}

static int col_size(int fmt) {
    switch (fmt) { case 0: return 2; case 1: return 3; case 2: return 4; case 3: return 2; case 4: return 3; default: return 4; }
}

static int idx_size(int mode) { return mode == 2 ? 1 : mode == 3 ? 2 : 0; }

static int vertex_size_calc(int vat);
/* Taille d'un sommet, mise en cache par VAT tant que VCD et VAT n'ont pas changé (recalculée à chaque commande de dessin : ~1 % du fil GP). */
static int vertex_size(int vat) {
    static struct { uint32_t lo, hi, a, b, c; int size, ok; } vc[8];
    int k = vat & 7;
    if (vc[k].ok && vc[k].lo == gx.vcd_lo && vc[k].hi == gx.vcd_hi && vc[k].a == gx.vat_a[k] && vc[k].b == gx.vat_b[k] && vc[k].c == gx.vat_c[k]) return vc[k].size;
    vc[k].lo = gx.vcd_lo; vc[k].hi = gx.vcd_hi; vc[k].a = gx.vat_a[k]; vc[k].b = gx.vat_b[k]; vc[k].c = gx.vat_c[k];
    vc[k].size = vertex_size_calc(k); vc[k].ok = 1;
    return vc[k].size;
}
static int vertex_size_calc(int vat) {
    uint32_t lo = gx.vcd_lo, hi = gx.vcd_hi, a = gx.vat_a[vat];
    int size = 0;
    if (lo & 1) size += 1;
    for (int t = 0; t < 8; t++) if ((lo >> (1 + t)) & 1) size += 1;
    int pos = (lo >> 9) & 3, nrm = (lo >> 11) & 3, c0 = (lo >> 13) & 3, c1 = (lo >> 15) & 3;
    if (pos) size += idx_size(pos) ? idx_size(pos) : (((a & 1) ? 3 : 2) * comp_size((a >> 1) & 7));
    if (nrm) {
        int n = (a >> 9) & 1 ? 9 : 3;
        size += idx_size(nrm) ? idx_size(nrm) * ((n == 9 && ((a >> 31) & 1)) ? 3 : 1) : n * comp_size((a >> 10) & 7);
    }
    if (c0) size += idx_size(c0) ? idx_size(c0) : col_size((a >> 14) & 7);
    if (c1) size += idx_size(c1) ? idx_size(c1) : col_size((a >> 18) & 7);
    for (int t = 0; t < 8; t++) {
        int mode = (hi >> (2 * t)) & 3;
        if (!mode) continue;
        int e, f; tex_vat(vat, t, &e, &f);
        size += idx_size(mode) ? idx_size(mode) : (e ? 2 : 1) * comp_size(f);
    }
    return size;
}

/* ---- interruptions ------------------------------------------------------------ */

/* Interruption PE : le bit d'état (PE_STATUS 0xCC00100A) est positionné par le fil CPU au moment de la remise quand le GP tourne sur son propre
 * fil (lecture-modification-écriture non atomique sur un registre que le jeu modifie aussi). */
static void deliver_irq(void* p) { irq_call((uint32_t)(uintptr_t)p, 0, 0, 0); }
/* File d'interruptions GP -> CPU (un producteur, un consommateur) : jamais bloquante pour le fil GP, vidée par le planificateur du fil CPU. */
#define IRQQ_N 65536u
static struct { uint32_t h, bit; } irqq[IRQQ_N];
static volatile uint32_t iq_head, iq_tail;
int gx_irqs_pending(void) { return iq_tail != __atomic_load_n(&iq_head, __ATOMIC_ACQUIRE); }
void gx_poll_irqs(void) {
    while (iq_tail != __atomic_load_n(&iq_head, __ATOMIC_ACQUIRE)) {
        uint32_t h = irqq[iq_tail % IRQQ_N].h, bit = irqq[iq_tail % IRQQ_N].bit;
        __atomic_store_n(&iq_tail, iq_tail + 1, __ATOMIC_RELEASE);
        if (bit) wr16(0xCC00100Au, (uint16_t)(rd16(0xCC00100Au) | (uint16_t)bit));
        irq_call(h, 0, 0, 0);
    }
}
static void raise_irq(uint32_t handler, uint32_t status_bit) {
    if (gp_active()) {
        uint32_t h = iq_head;
        while (h - __atomic_load_n(&iq_tail, __ATOMIC_ACQUIRE) >= IRQQ_N) pbr_yield();
        irqq[h % IRQQ_N].h = handler; irqq[h % IRQQ_N].bit = status_bit;
        __atomic_store_n(&iq_head, h + 1, __ATOMIC_RELEASE);
        sched_wake_idle();
    } else { if (status_bit) wr16(0xCC00100Au, (uint16_t)(rd16(0xCC00100Au) | (uint16_t)status_bit)); sched_post(host_now_us(), deliver_irq, (void*)(uintptr_t)handler); }
}

static inline void bp_write(uint32_t word) {
    uint32_t reg = word >> 24, val = word & 0xFFFFFF;
    gx.bp_writes++;
    if (gx.bp[reg] != val) gx.bp_ver++;
    gx.bp[reg] = val;
    gx.bp_cnt[reg]++;
    if (__builtin_expect(reg == 0x45u || reg == 0x47u || reg == 0x48u || reg == 0x52u, 0)) {
        switch (reg) {
        case 0x45:                          /* SetDrawDone */
            if ((val & 0xFF) == 2) { extern unsigned g_drawdone_n; g_drawdone_n++; raise_irq(PE_FINISH_HANDLER, 0x8); }
            break;
        case 0x47: wr16(0xCC00100Eu, val & 0xFFFF); break;                                 /* token */
        case 0x48: wr16(0xCC00100Eu, val & 0xFFFF); raise_irq(PE_TOKEN_HANDLER, 0x4); break;
        case 0x52: gx.copies++; break;
        default: break;
        }
    }
    if (__builtin_expect((reg >= 0xE0u && reg <= 0xE7u) || reg == 0x52u || reg == 0x65u || reg == 0x66u, 0))
        gxr_bp(reg, val);
}

typedef struct { char t; int depth; uint32_t a, b, c; } hist_t;
static hist_t hist[64]; static unsigned hist_pos;
static inline void hist_add(char t, int depth, uint32_t a, uint32_t b, uint32_t c) {
    if (__builtin_expect(!PBR_ENVF("PBR_GXRAW"), 1)) return;
    hist_t* h = &hist[hist_pos++ & 63]; h->t = t; h->depth = depth; h->a = a; h->b = b; h->c = c;
}
static int g_depth;
static inline void cp_write(uint32_t reg, uint32_t val) {
    hist_add('C', g_depth, reg, val, 0);
    gx.cp_writes++;
    if (reg == 0x30) gx.mat_a = val;
    else if (reg == 0x40) gx.mat_b = val;
    else if (reg == 0x50) gx.vcd_lo = val;
    else if (reg == 0x60) gx.vcd_hi = val;
    else if (reg >= 0x70 && reg < 0x78) gx.vat_a[reg - 0x70] = val;
    else if (reg >= 0x80 && reg < 0x88) gx.vat_b[reg - 0x80] = val;
    else if (reg >= 0x90 && reg < 0x98) gx.vat_c[reg - 0x90] = val;
    /* Adresses physiques Wii sur 29 bits (comme Dolphin : 0x1FFFFFFF) : le masque GameCube 0x3FFFFFF perdait le bit de la MEM2 (0x10000000) ;
     * les tableaux de sommets et les listes d'affichage placés en MEM2 étaient lus en MEM1 (dresseurs absents en combat). */
    else if (reg >= 0xA0 && reg < 0xB0) gx.arr_base[reg - 0xA0] = val & 0x1FFFFFFF;
    else if (reg >= 0xB0 && reg < 0xC0) gx.arr_stride[reg - 0xB0] = val & 0xFF;
}

/* Chargement indexé XF : copie `len` mots depuis un tableau en mémoire vers la mémoire XF. */
static inline void xf_indexed(int array, uint32_t word) {
    uint32_t index = word >> 16, len = ((word >> 12) & 0xF) + 1, addr = word & 0xFFF;
    uint32_t base = (gx.arr_base[12 + array] + index * gx.arr_stride[12 + array]) & 0x1FFFFFFFu;
    const uint8_t* src = ppc_mem + base;
    uint32_t end = addr + len <= 0x1100u ? len : (addr < 0x1100u ? 0x1100u - addr : 0u);
    for (uint32_t i = 0; i < end; i++) gx.xf[addr + i] = be32(src + 4 * i);
    if (addr + len > 0x600) gx.xf_ver++;
    gx.xf_writes += len;
}

static inline long parse_one(const uint8_t* p, size_t avail, int depth);
static void raw_dump(void);

static uint32_t dbg_dl_addr, dbg_dl_size, dbg_dl_off;
static uint8_t prev_cmd; static long prev_size; static int last_prim, last_vat, last_vsize; static uint32_t last_count;

static __attribute__((noinline, cold)) long gx_unknown_cmd(const uint8_t* p, size_t avail, int depth, uint8_t cmd) {
    gx.unknown++;
    {   /* diagnostic : octets suivants, dernière commande valide, et dernier dessin (format de sommet) */
        static int shown; if (shown++ < 40)
        hle_log("[gx] commande inconnue %02X (profondeur %d, disponibles %zu ; precedente %02X taille %ld ; suivants %02X %02X %02X %02X %02X %02X %02X %02X ; dernier dessin : prim %d vat %d n=%u taille_sommet=%d vcd=%08X/%08X vat_a=%08X)\n",
                cmd, depth, avail, prev_cmd, prev_size, p[0], avail > 1 ? p[1] : 0, avail > 2 ? p[2] : 0, avail > 3 ? p[3] : 0, avail > 4 ? p[4] : 0, avail > 5 ? p[5] : 0, avail > 6 ? p[6] : 0, avail > 7 ? p[7] : 0,
                last_prim, last_vat, last_count, last_vsize, gx.vcd_lo, gx.vcd_hi, gx.vat_a[last_vat & 7]);
    }
    if (depth > 0) {
        static int dd; if (dd++ < 3) {
            hle_log("[gx] liste d'affichage %08X taille %u, echec a l'offset %u ; octets avant (24) : ", dbg_dl_addr, dbg_dl_size, dbg_dl_off);
            for (int k = 24; k > 0; k--) if ((int)dbg_dl_off - k >= 0) hle_log("%02X ", PPC_MEM(dbg_dl_addr)[dbg_dl_off - (uint32_t)k]);
            hle_log("| apres : ");
            for (int k = 0; k < 16 && dbg_dl_off + (uint32_t)k < dbg_dl_size; k++) hle_log("%02X ", PPC_MEM(dbg_dl_addr)[dbg_dl_off + (uint32_t)k]);
            hle_log("\n");
        }
    }
    { static int dumped; if (dumped == 0 && depth == 0) raw_dump(); if (dumped++ < 2) {
        hle_log("[gx] historique (ancien -> recent ; C=reg CP, D=dessin cmd/n/taille_sommet, L=liste d'affichage adresse/taille) :\n");
        for (unsigned i = 0; i < 64; i++) { hist_t* h = &hist[(hist_pos + i) & 63]; if (!h->t) continue; hle_log("  %c prof=%d %08X %08X %08X\n", h->t, h->depth, h->a, h->b, h->c); }
    } }
    return -1;
}

static void call_display_list(uint32_t addr, uint32_t size, int depth) {
    gx.dl_calls++;
    hist_add('L', depth, addr, size, 0);
    if (depth > 4) { hle_log("[gx] liste d'affichage trop imbriquee\n"); return; }
    const uint8_t* d = PPC_MEM(addr);
    size_t off = 0;
    while (off < size) {
        dbg_dl_addr = addr; dbg_dl_size = size; dbg_dl_off = (uint32_t)off;
        long n = parse_one(d + off, size - off, depth + 1);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

/* Décode une commande à partir de p ; retourne la taille consommée, 0 si incomplet, -1 si invalide. */
static inline long parse_one(const uint8_t* p, size_t avail, int depth) {
    if (!avail) return 0;
    uint8_t cmd = p[0];
    gx.cmds++;
    if (__builtin_expect(cmd == 0x61u, 1)) {
        if (avail < 5) return 0;
        bp_write(be32(p + 1));
        return 5;
    }
    if ((cmd & 0xC0u) == 0x80u) {   /* dessin : 0x80..0xBF */
        if (avail < 3) return 0;
        int vat = cmd & 7; int prim = (cmd >> 3) & 7;
        uint32_t count = be16(p + 1);
        long vs = vertex_size(vat), total = 3 + vs * (long)count;
        if ((size_t)total > avail) return 0;
        hist_add('D', depth, cmd, count, (uint32_t)vs);
        gx.draws++; gx.verts += count; gx.prim_count[prim]++;
        gxr_draw(prim, vat, (int)count, p + 3);
        prev_cmd = cmd; prev_size = total; last_prim = prim; last_vat = vat; last_count = count; last_vsize = (int)vs;
        return total;
    }
    switch (cmd) {
    case 0x00: return 1;
    case 0x08: if (avail < 6) return 0; cp_write(p[1], be32(p + 2)); return 6;
    case 0x10: {
        if (avail < 5) return 0;
        uint32_t w = be32(p + 1); uint32_t n = ((w >> 16) & 0xF) + 1, base = w & 0xFFFF;
        if (avail < 5 + 4 * n) return 0;
        uint32_t end = base + n <= 0x1100u ? n : (base < 0x1100u ? 0x1100u - base : 0u);
        for (uint32_t i = 0; i < end; i++) gx.xf[base + i] = be32(p + 5 + 4 * i);
        if (base + n > 0x600) gx.xf_ver++;
        gx.xf_writes += n;
        return (long)(5 + 4 * n);
    }
    case 0x20: case 0x28: case 0x30: case 0x38:
        if (avail < 5) return 0;
        xf_indexed((cmd - 0x20) >> 3, be32(p + 1));
        return 5;
    case 0x40: if (avail < 9) return 0; call_display_list(be32(p + 1) & 0x1FFFFFFF, be32(p + 5), depth); return 9;
    case 0x44: return 1;
    case 0x48: return 1;
    default: return gx_unknown_cmd(p, avail, depth, cmd);
    }
}

static uint8_t raw_ring[65536]; static unsigned raw_pos;
static void raw_dump(void) {
    hle_log("[gx] derniers octets recus (les plus anciens d'abord) :\n");
    for (unsigned i = 0; i < 65536; i += 32) {
        char ln[200]; int o = 0;
        for (unsigned k = 0; k < 32; k++) o += snprintf(ln + o, sizeof ln - (size_t)o, "%02X", raw_ring[(raw_pos + i + k) & 65535]);
        hle_log("  %s\n", ln);
    }
}
/* FIFO du processeur (PI) et liaison avec celle du GPU. Par défaut reliées (état après GXInit). Quand le SDK enregistre une liste d'affichage
 * (GXBeginDisplayList), il règle la FIFO du processeur sur le tampon de la liste et coupe la liaison (CP_CR bit 4) : les écritures dans le
 * write-gather pipe vont alors en mémoire, à l'adresse du pointeur d'écriture PI, et ne doivent PAS être exécutées. GXEndDisplayList relit le
 * pointeur d'écriture (0xCC003014) pour calculer la taille de la liste. */
static int cpu_linked = 1;
static uint32_t pi_base, pi_end, pi_wr;
static void pi_shadow_wr(void) { uint32_t be = __builtin_bswap32(pi_wr & 0x03FFFFFFu); memcpy(PPC_MEM(0xCC003014u), &be, 4); }
int gx_hw_store(uint32_t a, uint64_t v, int size) {
    uint32_t page = a >> 12;
    if (page == 0xCC008u) {
        /* Cas courant (mot de 4 octets, FIFO reliée au GPU, fil GP actif) écrit directement dans le tampon du fil CPU (gp_push), sans
         * les trois appels intermédiaires : ~3 % du fil CPU en combat (profil --hostprof). */
        extern volatile int32_t g_active; extern uint8_t gp_stage[]; extern size_t gp_stage_n; void gp_flush(void);
        if (__builtin_expect(size == 4 && cpu_linked && g_active, 1)) {
            uint32_t x = __builtin_bswap32((uint32_t)v); memcpy(gp_stage + gp_stage_n, &x, 4); gp_stage_n += 4;
            if (gp_stage_n >= 4096) gp_flush();
            return 1;
        }
        gx_wgpipe(v, size); return 1;
    }
    if (page == 0xCC003u && size == 4) {
        if (a == 0xCC00300Cu) pi_base = (uint32_t)v & 0x03FFFFFFu;
        else if (a == 0xCC003010u) pi_end = (uint32_t)v & 0x03FFFFFFu;
        else if (a == 0xCC003014u) pi_wr = (uint32_t)v & 0x03FFFFFFu;
        else { extern int netemu_ipc_write(uint32_t, uint32_t); netemu_ipc_write(a, (uint32_t)v); }   /* 0xCC003000 : requête IPC brute (réseau, PBR_NET=1) */
    } else if (a == 0xCC000002u && size == 2) cpu_linked = (int)((v >> 4) & 1);   /* CP_CR : liaison FIFO processeur / GPU */
    return 0;
}
void gx_wgpipe(uint64_t v, int size) {
    if (!cpu_linked) {   /* enregistrement d'une liste d'affichage : les octets vont en mémoire */
        if (pi_wr + (uint32_t)size > pi_end && pi_end > pi_base) pi_wr = pi_base;
        uint8_t* dst = ppc_mem + (pi_wr & 0x1FFFFFFFu);
        if (size == 4) { uint32_t x = __builtin_bswap32((uint32_t)v); memcpy(dst, &x, 4); }
        else if (size == 2) { uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(dst, &x, 2); }
        else if (size == 1) { dst[0] = (uint8_t)v; }
        else { uint64_t x = __builtin_bswap64(v); memcpy(dst, &x, 8); }
        pi_wr += (uint32_t)size;
        pi_shadow_wr();
        return;
    }
    if (gp_active()) { gp_push(v, size); return; }   /* fil GP : les octets sont interprétés par gp_feed() sur l'autre fil */
    uint8_t b[8];
    if (size == 4) { uint32_t x = __builtin_bswap32((uint32_t)v); memcpy(b, &x, 4); }
    else if (size == 2) { uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(b, &x, 2); }
    else if (size == 1) { b[0] = (uint8_t)v; }
    else { uint64_t x = __builtin_bswap64(v); memcpy(b, &x, 8); }
    gp_feed(b, (size_t)size);
}
void gx_wgpipe_bytes(const void* data, size_t len) {
    const uint8_t* src = (const uint8_t*)data;
    if (!cpu_linked) {
        if (pi_wr + (uint32_t)len > pi_end && pi_end > pi_base) pi_wr = pi_base;
        memcpy(ppc_mem + (pi_wr & 0x1FFFFFFFu), src, len);
        pi_wr += (uint32_t)len;
        pi_shadow_wr();
        return;
    }
    extern volatile int32_t g_active; extern uint8_t gp_stage[]; extern size_t gp_stage_n; void gp_flush(void);
    if (__builtin_expect(g_active, 1)) {
        if (gp_stage_n + len > 4096) gp_flush();
        if (len <= 4096) {
            memcpy(gp_stage + gp_stage_n, src, len);
            gp_stage_n += len;
            if (gp_stage_n >= 4096) gp_flush();
        } else {
            size_t off = 0;
            while (off < len) {
                size_t k = len - off > 4096 ? 4096 : len - off;
                memcpy(gp_stage, src + off, k); gp_stage_n = k; gp_flush();
                off += k;
            }
        }
        return;
    }
    gp_feed(src, len);
}
/* Interprétation d'octets du flux GP (fil CPU en mode synchrone, fil GP sinon). */
static void gp_parse_stream(void);
/* Anneau de diagnostic des derniers octets du flux (raw_dump) : actif uniquement sous PBR_GXRAW=1 pour éviter de recopier tout le flux GX. */
static void raw_put(const uint8_t* in, size_t k) {
    if (__builtin_expect(!PBR_ENVF("PBR_GXRAW"), 1)) return;
    if (k > 65536) { raw_pos += (unsigned)(k - 65536); in += k - 65536; k = 65536; }
    size_t i0 = raw_pos & 65535u, first = 65536 - i0 < k ? 65536 - i0 : k;
    memcpy(raw_ring + i0, in, first); memcpy(raw_ring, in + first, k - first);
    raw_pos += (unsigned)k;
}
void gp_feed(const uint8_t* in, size_t n) {
    while (n) {
        size_t k = n > 65536 ? 65536 : n;
        raw_put(in, k);
        if (!stream_len) {   /* rien en attente : analyse directe du paquet, seul un reste incomplet est recopié (même résultat qu'avant) */
            size_t off = 0;
            while (off < k) {
                long r = parse_one(in + off, k - off, 0);
                if (r == 0) break;
                if (r < 0) { off = k; break; }   /* flux désynchronisé : on abandonne le paquet */
                off += (size_t)r;
            }
            if (off < k) { memcpy(stream, in + off, k - off); stream_len = k - off; }
            in += k; n -= k;
            continue;
        }
        if (stream_len + k > sizeof stream) { hle_log("[gx] flux sature\n"); stream_len = 0; }
        memcpy(stream + stream_len, in, k); stream_len += k; in += k; n -= k;
        gp_parse_stream();
    }
}
static void gp_parse_stream(void) {
    size_t off = 0;
    while (off < stream_len) {
        long n = parse_one(stream + off, stream_len - off, 0);
        if (n == 0) break;
        if (n < 0) { off = stream_len; break; }   /* flux désynchronisé : on abandonne le paquet */
        off += (size_t)n;
    }
    if (off) { memmove(stream, stream + off, stream_len - off); stream_len -= off; }
}

void gx_stats_log(void) {
    hle_log("[gx] cmds=%llu draws=%llu verts=%llu dl=%llu bp=%llu xf=%llu cp=%llu copies=%llu inconnues=%llu\n",
            gx.cmds, gx.draws, gx.verts, gx.dl_calls, gx.bp_writes, gx.xf_writes, gx.cp_writes, gx.copies, gx.unknown);
}
