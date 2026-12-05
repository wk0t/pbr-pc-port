/* Rendu GX -> OpenGL 3.3 : transformation des sommets (XF) sur CPU, TEV compilé en GLSL, textures GX décodées,
 * EFB dans un FBO, copies d'image (XFB / texture). Fidélité visée : celle du matériel pour les cas courants du jeu ;
 * non implémentés : brouillard, textures indirectes, LOD/mipmaps, émulation exacte de l'arrondi 8 bits du TEV. */
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <share.h>
#include <io.h>
#else
#include <unistd.h>
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#include <x86intrin.h>
#endif
#include "pal.h"
#include "glf.h"
#include "mods.h"
#include "menu.h"
#include "gx.h"
#include "hle.h"

#define EFB_W 640
#define EFB_H 528
/* Résolution interne : l'EFB et l'XFB sont alloués à g_scale fois la taille native (les coordonnées GX restent natives). Anisotrope/mipmaps : g_aniso. */
static int g_scale = 1, g_aniso = 0, g_msaa = 0, g_msaa_real = 0;
#define SW (EFB_W * g_scale)
#define SH (EFB_H * g_scale)
void gxr_set_quality(int scale, int aniso) { g_scale = scale < 1 ? 1 : scale > 8 ? 8 : scale; g_aniso = aniso < 0 ? 0 : aniso > 16 ? 16 : aniso; }
void gxr_set_msaa(int samples) { g_msaa = (samples == 2 || samples == 4 || samples == 8) ? samples : 0; }

static GLuint efb_fbo, efb_tex, efb_depth, xfb_fbo, xfb_tex, vao, vbo, white_tex;
static GLuint efb_ms_fbo, efb_ms_col, efb_ms_dep;
static GLuint xfb_prev_fbo, xfb_prev_tex, xfb_interp_fbo, xfb_interp_tex;
static int xfb_have_prev;
static uint64_t xfb_last_us, xfb_dt_us = 16667;
static float g_last_draw_ms;
static unsigned g_last_frame_dc;
static unsigned long long g_prev_dc_issued;
static uint32_t gl_epoch;               /* incrémenté à chaque opération GL hors dessin (copie, effacement, relecture, présentation) : invalide le cache d'état */
static GLuint draw_efb_fbo(void) { return g_msaa_real > 1 ? efb_ms_fbo : efb_fbo; }
static void msaa_rebuild(void) {
    if (efb_ms_fbo) { glDeleteFramebuffers(1, &efb_ms_fbo); efb_ms_fbo = 0; }
    if (efb_ms_col) { glDeleteRenderbuffers(1, &efb_ms_col); efb_ms_col = 0; }
    if (efb_ms_dep) { glDeleteRenderbuffers(1, &efb_ms_dep); efb_ms_dep = 0; }
    g_msaa_real = 0;
    if (g_msaa <= 1) return;
    GLint maxs = 0; glGetIntegerv(GL_MAX_SAMPLES, &maxs);
    int s = g_msaa > maxs ? maxs : g_msaa;
    if (s <= 1) return;
    glGenFramebuffers(1, &efb_ms_fbo); glBindFramebuffer(GL_FRAMEBUFFER, efb_ms_fbo);
    glGenRenderbuffers(1, &efb_ms_col); glBindRenderbuffer(GL_RENDERBUFFER, efb_ms_col);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, s, GL_RGBA8, SW, SH);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, efb_ms_col);
    glGenRenderbuffers(1, &efb_ms_dep); glBindRenderbuffer(GL_RENDERBUFFER, efb_ms_dep);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, s, GL_DEPTH24_STENCIL8, SW, SH);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, efb_ms_dep);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        g_msaa_real = s;
        glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        hle_log("[gx] MSAA materiel %dx actif (EFB %dx%d)\n", s, SW, SH);
    } else {
        hle_log("[gx] MSAA %dx refuse par le pilote : desactive\n", s);
        glDeleteFramebuffers(1, &efb_ms_fbo); efb_ms_fbo = 0;
        glDeleteRenderbuffers(1, &efb_ms_col); efb_ms_col = 0;
        glDeleteRenderbuffers(1, &efb_ms_dep); efb_ms_dep = 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, draw_efb_fbo());
}
static void msaa_resolve(void) {
    if (g_msaa_real <= 1) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_ms_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, efb_fbo);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(0, 0, SW, SH, 0, 0, SW, SH, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    gl_epoch++;
}
static int frame_ready, xfb_w = 640, xfb_h = 528, gl_ok;
static uint64_t frame_no;
/* Tampon de vérification des textures : avance à chaque image ET à chaque invalidation du cache de textures (BP 0x66, GXInvalidateTexAll).
 * Le jeu réécrit l'atlas de glyphes en cours d'image puis invalide : sans cela, la texture vérifiée plus tôt dans l'image restait
 * périmée (texte brouillé, « Smtz- » pour « Sauvegarde »). */
static uint64_t tex_stamp = 1, tex_invals;
static void batch_flush(void);          /* dessins fusionnés en attente : à vider avant toute opération GL qui change l'état ou lit l'EFB */
static void gl_sync(void) { batch_flush(); gl_epoch++; }
static unsigned long long state_skips;

static inline __attribute__((always_inline)) float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline __attribute__((always_inline)) float xff(uint32_t i) { return u2f(gx.xf[i]); }
static inline __attribute__((always_inline)) uint16_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline __attribute__((always_inline)) uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* ======================================================================== textures */

typedef struct { uint32_t addr; int fmt, w, h; uint32_t tlut_off, tlut_fmt; GLuint tex; uint64_t hash; uint64_t checked; uint64_t last_frame; int alloc_w, alloc_h; size_t gpu_bytes; int is_copy, wrap_s, wrap_t, mag, min, pending, mips; uint64_t psig; } TexEntry;
#define MAX_TEX 4096
#define TEX_SOFT_LIMIT 2048
#define TEX_BUDGET_BYTES (128u << 20)   /* plafond mémoire GPU/pilote des textures en cache (128 Mo) */
static TexEntry texes[MAX_TEX];
static unsigned tex_purges, tex_evictions;
static size_t tex_total_bytes;
static int tex_count;
static GLuint dead_tex[MAX_TEX * 2];
static int dead_tex_n;
static size_t tex_est_bytes(int w, int h, int mips) {
    size_t b = (size_t)w * (size_t)h * 4u;
    return mips ? b + (b / 3u) : b;
}
static void tex_set_bytes(TexEntry* e, size_t nb) {
    if (tex_total_bytes >= e->gpu_bytes) tex_total_bytes -= e->gpu_bytes;
    else tex_total_bytes = 0;
    e->gpu_bytes = nb;
    tex_total_bytes += nb;
}
static void tex_drain_dead(void) {
    if (dead_tex_n > 0) {
        glDeleteTextures(dead_tex_n, dead_tex);
        dead_tex_n = 0;
    }
}
/* Index des textures par (adresse, largeur, hauteur), clés jamais modifiées après insertion : chaînes en ordre d'insertion, donc même
 * résultat que l'ancien parcours linéaire (« première entrée qui correspond »), qui coûtait ~5 % du fil GP en combat. */
#define TEXH 8192
static int tex_head[TEXH], tex_next[MAX_TEX];   /* indice + 1 ; 0 = fin */
static uint32_t tex_bucket(uint32_t addr, int w, int h) { return ((addr >> 5) * 2654435761u ^ (uint32_t)(w * 1031 + h) * 40503u) & (TEXH - 1); }
static void tex_index_add(int i) {
    uint32_t b = tex_bucket(texes[i].addr, texes[i].w, texes[i].h); tex_next[i] = 0;
    if (!tex_head[b]) { tex_head[b] = i + 1; return; }
    int j = tex_head[b] - 1; while (tex_next[j]) j = tex_next[j] - 1;
    tex_next[j] = i + 1;
}
static uint32_t tex_param_ver = 1;
static void tex_index_clear(void) { memset(tex_head, 0, sizeof tex_head); tex_param_ver++; }
static uint16_t tlut_mem[1024 * 256];

static int fmt_bits(int fmt) {
    switch (fmt) { case 0: case 8: return 4; case 1: case 2: case 9: return 8; case 3: case 4: case 5: case 10: return 16; case 6: return 32; case 14: return 4; default: return 16; }
}
static size_t tex_bytes(int fmt, int w, int h) {
    int bw, bh;
    switch (fmt) { case 0: case 8: case 14: bw = 8; bh = 8; break; case 1: case 2: case 9: bw = 8; bh = 4; break; default: bw = 4; bh = 4; break; }
    size_t tw = (size_t)(w + bw - 1) / bw, th = (size_t)(h + bh - 1) / bh;
    return tw * th * (size_t)bw * bh * fmt_bits(fmt) / 8;
}
/* Empreinte de texture sur TOUS les octets : l'ancienne version ne lisait qu'un mot sur huit au-delà de 64 Ko ; une mise à jour partielle de
 * l'atlas de texte dynamique (512x512 C4, 128 Ko) passait inaperçue et des glyphes périmés s'affichaient (texte brouillé, « me,u » pour
 * « menu »). Quatre accumulateurs indépendants pour garder le débit. */
static uint64_t hash_mem(const uint8_t* p, size_t n) {
#if defined(__AVX2__) && (defined(__x86_64__) || defined(_M_X64))
    /* Hachage AVX2 sur 4 voies de 32 octets (128 octets/itération, sature la bande passante L1/L2) en lisant 100 % des octets. */
    __m256i v0 = _mm256_set_epi64x(0x14650FB0739D0383LL, 0x9E3779B97F4A7C15LL, 0xC2B2AE3D27D4EB4FLL, 0x165667B19E3779F9LL);
    __m256i v1 = _mm256_set_epi64x(0x9E3779B185EBCA87LL, 0x27D4EB2F165667C5LL, 0x85EBCA77C2B2AE63LL, 0x517CC1B727220A95LL);
    __m256i v2 = _mm256_set_epi64x(0x6C62272E07BB0142LL, 0x3C6EF372FE94F82BLL, 0xA54FF53A5F1D36F1LL, 0x510E527FADE682D1LL);
    __m256i v3 = _mm256_set_epi64x(0x9B05688C2B3E6C1FLL, 0x1F83D9ABFB41BD6BLL, 0x5BE0CD19137E2179LL, 0x6A09E667F3BCC908LL);
    const __m256i mult = _mm256_set1_epi32((int)0x9E3779B1u);
    size_t i = 0;
    for (; i + 128 <= n; i += 128) {
        __m256i d0 = _mm256_loadu_si256((const __m256i*)(p + i));
        __m256i d1 = _mm256_loadu_si256((const __m256i*)(p + i + 32));
        __m256i d2 = _mm256_loadu_si256((const __m256i*)(p + i + 64));
        __m256i d3 = _mm256_loadu_si256((const __m256i*)(p + i + 96));
        v0 = _mm256_mullo_epi32(_mm256_xor_si256(v0, d0), mult);
        v1 = _mm256_mullo_epi32(_mm256_xor_si256(v1, d1), mult);
        v2 = _mm256_mullo_epi32(_mm256_xor_si256(v2, d2), mult);
        v3 = _mm256_mullo_epi32(_mm256_xor_si256(v3, d3), mult);
        v0 = _mm256_add_epi64(v0, _mm256_srli_epi64(d0, 17));
        v1 = _mm256_add_epi64(v1, _mm256_srli_epi64(d1, 17));
        v2 = _mm256_add_epi64(v2, _mm256_srli_epi64(d2, 17));
        v3 = _mm256_add_epi64(v3, _mm256_srli_epi64(d3, 17));
    }
    __m256i acc = _mm256_xor_si256(_mm256_add_epi64(v0, _mm256_slli_epi64(v1, 1)), _mm256_add_epi64(v2, _mm256_slli_epi64(v3, 3)));
    uint64_t lanes[4];
    _mm256_storeu_si256((__m256i*)lanes, acc);
    uint64_t h0 = _mm_crc32_u64(lanes[0], lanes[1]);
    uint64_t h1 = _mm_crc32_u64(lanes[2], lanes[3]);
    for (; i + 8 <= n; i += 8) { uint64_t v; memcpy(&v, p + i, 8); h0 = _mm_crc32_u64(h0, v); }
    for (; i < n; i++) h1 = _mm_crc32_u64(h1, p[i]);
    uint64_t x = h0 ^ (h1 * 0x9E3779B185EBCA87ULL) ^ n;
    x ^= x >> 33; x *= 0xFF51AFD7ED558CCDULL; x ^= x >> 33;
    return x;
#elif defined(__SSE4_2__) && (defined(__x86_64__) || defined(_M_X64))
    /* CRC32C matériel sur 4 voies indépendantes (>30 Go/s) tout en lisant 100 % des octets (atlas dynamique inclus). */
    uint64_t h0 = 0x14650FB0739D0383ULL, h1 = 0x9E3779B97F4A7C15ULL, h2 = 0xC2B2AE3D27D4EB4FULL, h3 = 0x165667B19E3779F9ULL;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t a, b, c, d;
        memcpy(&a, p + i, 8); memcpy(&b, p + i + 8, 8); memcpy(&c, p + i + 16, 8); memcpy(&d, p + i + 24, 8);
        h0 = _mm_crc32_u64(h0, a); h1 = _mm_crc32_u64(h1, b); h2 = _mm_crc32_u64(h2, c); h3 = _mm_crc32_u64(h3, d);
    }
    for (; i + 8 <= n; i += 8) { uint64_t v; memcpy(&v, p + i, 8); h0 = _mm_crc32_u64(h0, v); }
    for (; i < n; i++) h1 = _mm_crc32_u64(h1, p[i]);
    uint64_t x = (h0 ^ (h1 << 17) ^ (h1 >> 15)) ^ ((h2 * 0x9E3779B185EBCA87ULL) ^ (h3 * 0xC2B2AE3D27D4EB4FULL)) ^ n;
    x ^= x >> 33; x *= 0xFF51AFD7ED558CCDULL; x ^= x >> 33;
    return x;
#else
    uint64_t h0 = 1469598103934665603ULL, h1 = 0x9E3779B97F4A7C15ULL, h2 = 0xC2B2AE3D27D4EB4FULL, h3 = 0x165667B19E3779F9ULL;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t a, b, c, d; memcpy(&a, p + i, 8); memcpy(&b, p + i + 8, 8); memcpy(&c, p + i + 16, 8); memcpy(&d, p + i + 24, 8);
        h0 = (h0 ^ a) * 1099511628211ULL; h1 = (h1 ^ b) * 1099511628211ULL; h2 = (h2 ^ c) * 1099511628211ULL; h3 = (h3 ^ d) * 1099511628211ULL;
    }
    for (; i + 8 <= n; i += 8) { uint64_t v; memcpy(&v, p + i, 8); h0 = (h0 ^ v) * 1099511628211ULL; }
    for (; i < n; i++) { h1 = (h1 ^ p[i]) * 1099511628211ULL; }
    h0 ^= h0 >> 29; h1 ^= h1 >> 29; h2 ^= h2 >> 29; h3 ^= h3 >> 29;
    return (h0 ^ (h1 * 31) ^ (h2 * 961) ^ (h3 * 29791)) ^ n;
#endif
}

/* ---- Copies EFB -> mémoire (paresseuses) ----------------------------------------------------------------------------
 * Le jeu peut relire en CPU le résultat d'une copie EFB (ex. : découpe d'un portrait rendu en 3D). La copie reste d'abord
 * une texture GL ; la plage mémoire de destination est protégée (PAGE_GUARD). Au premier accès CPU/HLE, la texture est relue
 * (glReadPixels) et encodée au format GX dans la mémoire émulée. Sans accès CPU, aucune relecture n'a lieu. */
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
typedef struct { uint32_t addr; size_t nbytes; TexEntry* e; int fmt, tw, th, intensity, active, hh; uint64_t armhash; } PendingCopy;
#define MAX_PEND 128
static PendingCopy pend[MAX_PEND];
static volatile int32_t pend_lk;   /* protège pend[].active entre le fil GP (armement/vidage) et la classification des fautes du fil CPU */
static void pend_lock(void) { while (__atomic_exchange_n(&pend_lk, 1, __ATOMIC_ACQUIRE)) pbr_cpu_pause(); }
static void pend_unlock(void) { __atomic_store_n(&pend_lk, 0, __ATOMIC_RELEASE); }
static GLuint rb_fbo;
static unsigned long long efbm_flushes, efbm_armed, efbm_hot_eager;

static void tile_dims(int fmt, int* bw, int* bh) {
    switch (fmt) { case 0: *bw = 8; *bh = 8; break; case 1: case 2: *bw = 8; *bh = 4; break; default: *bw = 4; *bh = 4; break; }
}
/* rgba : tw*th pixels, ligne 0 = haut de l'image. */
static void encode_copy(const uint8_t* rgba, int fmt, int tw, int th, int intensity, uint8_t* dst) {
    int bw, bh; tile_dims(fmt, &bw, &bh);
    int tx = (tw + bw - 1) / bw, ty = (th + bh - 1) / bh;
    uint8_t* p = dst;
    for (int by = 0; by < ty; by++) for (int bx = 0; bx < tx; bx++) {
        uint8_t blk[64 * 2]; memset(blk, 0, sizeof blk);
        for (int r = 0; r < bh; r++) for (int c = 0; c < bw; c++) {
            int x = bx * bw + c, y = by * bh + r; if (x >= tw) x = tw - 1; if (y >= th) y = th - 1;
            const uint8_t* s = rgba + ((size_t)y * tw + x) * 4;
            int R = s[0], G = s[1], B = s[2], A = s[3];
            int Y = intensity ? 16 + (66 * R + 129 * G + 25 * B) / 256 : R;
            int i = r * bw + c;
            switch (fmt) {
            case 0: if (c & 1) blk[i / 2] |= (uint8_t)(Y >> 4); else blk[i / 2] = (uint8_t)((Y >> 4) << 4); break;
            case 1: blk[i] = (uint8_t)Y; break;
            case 2: blk[i] = (uint8_t)(((A >> 4) << 4) | (Y >> 4)); break;
            case 3: blk[i * 2] = (uint8_t)A; blk[i * 2 + 1] = (uint8_t)Y; break;
            case 4: { uint16_t v = (uint16_t)(((R >> 3) << 11) | ((G >> 2) << 5) | (B >> 3)); blk[i * 2] = (uint8_t)(v >> 8); blk[i * 2 + 1] = (uint8_t)v; } break;
            case 5: { uint16_t v = A >= 0xE0 ? (uint16_t)(0x8000 | ((R >> 3) << 10) | ((G >> 3) << 5) | (B >> 3))
                                             : (uint16_t)(((A >> 5) << 12) | ((R >> 4) << 8) | ((G >> 4) << 4) | (B >> 4));
                      blk[i * 2] = (uint8_t)(v >> 8); blk[i * 2 + 1] = (uint8_t)v; } break;
            case 6: blk[i * 2] = (uint8_t)A; blk[i * 2 + 1] = (uint8_t)R; blk[32 + i * 2] = (uint8_t)G; blk[32 + i * 2 + 1] = (uint8_t)B; break;
            }
        }
        size_t n = (size_t)bw * bh * fmt_bits(fmt) / 8;
        memcpy(p, blk, n); p += n;
    }
}
static int copy_encodable(int fmt) { return fmt >= 0 && fmt <= 6; }

static uint8_t* pend_pages(const PendingCopy* c, size_t* len) {
    uintptr_t lo = (uintptr_t)PPC_MEM(c->addr), hi = lo + c->nbytes;
    lo &= ~(uintptr_t)4095; hi = (hi + 4095) & ~(uintptr_t)4095;
    *len = hi - lo; return (uint8_t*)lo;
}
static void pend_flush(PendingCopy* c) {
    if (!c->active) return;
    gl_sync();
#ifdef _WIN32
    DWORD old; size_t len; uint8_t* pg = pend_pages(c, &len);
    VirtualProtect(pg, len, PAGE_READWRITE, &old);
#endif
    pend_lock(); c->active = 0; pend_unlock(); c->e->pending = 0; efbm_flushes++;
    int tw = c->tw, th = c->th;
    uint8_t* buf = (uint8_t*)malloc((size_t)tw * th * 4 * 2);
    if (!buf) return;
    GLint prev = 0; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev);
    if (!rb_fbo) glGenFramebuffers(1, &rb_fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rb_fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->e->tex, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, tw, th, GL_RGBA, GL_UNSIGNED_BYTE, buf + (size_t)tw * th * 4);   /* ligne 0 = bas */
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev);
    for (int y = 0; y < th; y++) memcpy(buf + (size_t)y * tw * 4, buf + (size_t)tw * th * 4 + (size_t)(th - 1 - y) * tw * 4, (size_t)tw * 4);
    if (!c->hh || hash_mem(PPC_MEM(c->addr), c->nbytes) == c->armhash)   /* copie sur page chaude non gardée : la mémoire ne doit pas avoir été réutilisée depuis l'armement */
        encode_copy(buf, c->fmt, tw, th, c->intensity, PPC_MEM(c->addr));
    free(buf);
    c->e->hash = hash_mem(PPC_MEM(c->addr), c->nbytes);
}
/* Vide toute copie en attente dont les pages recouvrent l'adresse hôte a. */
static int pend_flush_host(uintptr_t a) {
    int any = 0;
    for (int i = 0; i < MAX_PEND; i++) if (pend[i].active) {
        size_t len; uint8_t* pg = pend_pages(&pend[i], &len);
        if (a >= (uintptr_t)pg && a < (uintptr_t)pg + len) { pend_flush(&pend[i]); any = 1; }
    }
    return any;
}
void gxr_flush_host(uintptr_t a) { pend_flush_host(a); }
static void flush_host_any(uintptr_t a) { if (gp_active() && !gp_on_thread()) gp_request_flush(a); else pend_flush_host(a); }
static unsigned long long efbm_stat[2][2];   /* [dans l'image / hors image][lecture / ecriture] : causes des relectures */
static double efbm_ms;
/* Pages voisines touchées (hors image) : table de hachage. L'ancienne liste de 32 pages se remplissait en combat ; les pages suivantes
 * n'étaient jamais reconnues comme chaudes et chaque accès coûtait deux exceptions et un VirtualProtect (~4 500/s, profil --hostprof). */
static unsigned long long hot_faults(void) { static long long v = -1; if (v < 0) { const char* e = getenv("PBR_HOTFAULTS"); v = e ? atoll(e) : 2000; } return (unsigned long long)v; }   /* PBR_HOTFAULTS : seuil de page chaude (essais) */
#define HOT_PAGE_FAULTS hot_faults()
#define EFBM_HIST 4096
static struct { uintptr_t pg; unsigned long long n; } efbm_hist[EFBM_HIST];
static unsigned efbm_hist_used;
static int efbm_hist_slot(uintptr_t pg, int create) {   /* appelé sous pend_lock */
    uint32_t h = (uint32_t)((pg >> 12) * 2654435761u) & (EFBM_HIST - 1);
    for (int k = 0; k < EFBM_HIST; k++, h = (h + 1) & (EFBM_HIST - 1)) {
        if (efbm_hist[h].pg == pg) return (int)h;
        if (!efbm_hist[h].pg) { if (!create || efbm_hist_used >= EFBM_HIST * 3 / 4) return -1; efbm_hist[h].pg = pg; efbm_hist_used++; return (int)h; }
    }
    return -1;
}
static int efbm_page_hot(uintptr_t pg) { int k = efbm_hist_slot(pg, 0); return k >= 0 && efbm_hist[k].n > HOT_PAGE_FAULTS; }
/* Pages gardées touchées hors de l'image (données voisines sur la même page de 4 Ko) : l'accès est laissé passer en pas à pas, puis la
 * garde est réarmée (sinon chaque accès voisin provoquerait une relecture inutile de l'EFB). */
#define MAX_REARM 4
static const int g_norearm = 0;
static __thread uintptr_t rearm_pg[MAX_REARM];   /* par fil : le fil CPU et le fil GP peuvent fauter en même temps */
static __thread int rearm_n;
static int page_still_pending(uintptr_t pg) {
    int r = 0;
    pend_lock();
    for (int i = 0; i < MAX_PEND && !r; i++) if (pend[i].active) { size_t len; uintptr_t lo = (uintptr_t)pend_pages(&pend[i], &len); if (pg >= lo && pg < lo + len) r = 1; }
    pend_unlock();
    return r;
}
/* Relecture d'une copie gardée : le GL appartient au fil GP, le fil CPU lui délègue et attend. */
static void flush_host_any(uintptr_t a);
static void note_cpu_read(uint32_t addr);
#ifdef _WIN32
static LONG WINAPI efbm_veh(EXCEPTION_POINTERS* ex) {
    if (ex->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && rearm_n) {
        for (int i = 0; i < rearm_n; i++) if (page_still_pending(rearm_pg[i])) { DWORD old; VirtualProtect((void*)rearm_pg[i], 4096, PAGE_READWRITE | PAGE_GUARD, &old); }
        rearm_n = 0; ex->ContextRecord->EFlags &= ~0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (ex->ExceptionRecord->ExceptionCode != 0x80000001u /* STATUS_GUARD_PAGE_VIOLATION */ || ex->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)ex->ExceptionRecord->ExceptionInformation[1];
    if (a < (uintptr_t)ppc_mem || a >= (uintptr_t)ppc_mem + 0x20000000u) return EXCEPTION_CONTINUE_SEARCH;
    {
        int in = 0, hot = 0;
        pend_lock();
        for (int i = 0; i < MAX_PEND; i++) if (pend[i].active) { uintptr_t lo = (uintptr_t)PPC_MEM(pend[i].addr); if (a >= lo && a < lo + pend[i].nbytes) { in = 1; note_cpu_read(pend[i].addr); } }
        if (!in) {   /* histogramme des pages voisines touchées */
            int k = efbm_hist_slot(a & ~(uintptr_t)4095, 1);
            if (k >= 0) { efbm_hist[k].n++; hot = efbm_hist[k].n > HOT_PAGE_FAULTS; }
        }
        pend_unlock();
        efbm_stat[in][ex->ExceptionRecord->ExceptionInformation[0] ? 1 : 0]++;
        if (!in && hot) { flush_host_any(a); return EXCEPTION_CONTINUE_EXECUTION; }
        if (!in && rearm_n < MAX_REARM && !g_norearm) {
            rearm_pg[rearm_n++] = a & ~(uintptr_t)4095;
            ex->ContextRecord->EFlags |= 0x100u;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    flush_host_any(a);
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq); efbm_ms += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)fq.QuadPart;
    return EXCEPTION_CONTINUE_EXECUTION;
}
#endif
#define CPU_READ_DST 64
static uint32_t cpu_read_dst[CPU_READ_DST]; static int cpu_read_n;
static void note_cpu_read(uint32_t addr) {
    for (int i = 0; i < cpu_read_n; i++) if (cpu_read_dst[i] == addr) return;
    cpu_read_dst[cpu_read_n < CPU_READ_DST ? cpu_read_n++ : (int)(addr % CPU_READ_DST)] = addr;
}
static int cpu_reads(uint32_t addr) { for (int i = 0; i < cpu_read_n; i++) if (cpu_read_dst[i] == addr) return 1; return 0; }
static void pend_arm(TexEntry* e, uint32_t addr, int fmt, int tw, int th, int intensity) {
    if (!copy_encodable(fmt)) return;
#ifdef _WIN32
    static int veh_done;
    if (!veh_done) { veh_done = 1; AddVectoredExceptionHandler(1, efbm_veh); }
    size_t nbytes = tex_bytes(fmt, tw, th);
    PendingCopy* c = NULL;
    for (int i = 0; i < MAX_PEND; i++) if (pend[i].active && pend[i].e == e) { c = &pend[i]; break; }
    if (c && c->addr == addr && c->nbytes == nbytes) { c->fmt = fmt; c->tw = tw; c->th = th; c->intensity = intensity; return; }
    if (c) pend_flush(c);
    if (!c) for (int i = 0; i < MAX_PEND; i++) if (!pend[i].active) { c = &pend[i]; break; }
    if (!c) { c = &pend[0]; pend_flush(c); }
    c->addr = addr; c->nbytes = nbytes; c->e = e; c->fmt = fmt; c->tw = tw; c->th = th; c->intensity = intensity;
    size_t len; uint8_t* pg = pend_pages(c, &len); DWORD old;
    c->hh = 0;
    pend_lock();
    for (uintptr_t p = (uintptr_t)pg; p < (uintptr_t)pg + len && !c->hh; p += 4096) if (efbm_page_hot(p)) c->hh = 1;
    pend_unlock();
    { static long long fh = -2; if (fh == -2) { const char* e2 = getenv("PBR_FORCEHOT_FROM"); fh = e2 ? atoll(e2) : -1; }
      if (fh >= 0 && (long long)frame_no >= fh) c->hh = 1; }
    if (c->hh) c->armhash = hash_mem(PPC_MEM(addr), nbytes);
    else if (!VirtualProtect(pg, len, PAGE_READWRITE | PAGE_GUARD, &old)) return;
    pend_lock(); c->active = 1; pend_unlock(); e->pending = 1; efbm_armed++;
    if (c->hh && !PBR_ENVF("PBR_LAZYHOT") && (cpu_reads(addr) || PBR_ENVF("PBR_EAGERHOT"))) {
        if (efbm_hot_eager < 40 || (efbm_hot_eager % 5000) == 0) hle_log("[efb] copie chaude ecrite tout de suite : image %llu guest %08X %dx%d fmt %d\n", (unsigned long long)frame_no, addr, tw, th, fmt);
        pend_flush(c); efbm_hot_eager++;
    }
#else
    /* POSIX / Android : copie immediate sans PAGE_GUARD Win32 (evite toute exception SIGSEGV materielle). */
    PendingCopy tmp; memset(&tmp, 0, sizeof tmp);
    tmp.active = 1; tmp.addr = addr; tmp.nbytes = tex_bytes(fmt, tw, th); tmp.e = e; tmp.fmt = fmt; tmp.tw = tw; tmp.th = th; tmp.intensity = intensity;
    pend_flush(&tmp);
    (void)page_still_pending; (void)efbm_page_hot; (void)note_cpu_read; (void)cpu_reads; (void)rearm_pg; (void)rearm_n; (void)g_norearm;
#endif
}
static void tex_purge(int defer_gl_delete) {
    /* Vide proprement toutes les copies EFB en attente vers la RAM avant de libérer les textures GL,
     * puis détruit les objets GL (en différé jusqu'à la fin d'image si la purge survient en cours de dessin). */
    for (int i = 0; i < MAX_PEND; i++) if (pend[i].active) pend_flush(&pend[i]);
    for (int i = 0; i < tex_count; i++) {
        if (!texes[i].tex) continue;
        if (defer_gl_delete && dead_tex_n < (int)(sizeof dead_tex / sizeof dead_tex[0])) {
            dead_tex[dead_tex_n++] = texes[i].tex;
        } else {
            glDeleteTextures(1, &texes[i].tex);
        }
        texes[i].tex = 0;
    }
    if (!defer_gl_delete) tex_drain_dead();
    tex_count = 0;
    tex_total_bytes = 0;
    tex_purges++;
    tex_index_clear();
    gl_epoch++;
    hle_log("[gl] cache de textures purge (%u, differe=%d)\n", tex_purges, defer_gl_delete);
}

/* Éviction LRU bornée en fin d'image : maintient le cache sous TEX_SOFT_LIMIT entrées et TEX_BUDGET_BYTES
 * sans jamais évincer les textures utilisées dans l'image courante ni les copies EFB encore gardées. */
static void tex_evict_lru(void) {
    if (tex_count <= TEX_SOFT_LIMIT && tex_total_bytes <= TEX_BUDGET_BYTES) return;
    static const uint64_t ages[3] = { 300, 60, 4 };
    int total_evicted = 0;
    for (int pass = 0; pass < 3; pass++) {
        if (tex_count <= TEX_SOFT_LIMIT && tex_total_bytes <= TEX_BUDGET_BYTES) break;
        uint64_t cutoff = frame_no > ages[pass] ? frame_no - ages[pass] : 0;
        int pend_idx[MAX_PEND];
        for (int k = 0; k < MAX_PEND; k++) {
            if (pend[k].active && pend[k].e >= texes && pend[k].e < texes + tex_count)
                pend_idx[k] = (int)(pend[k].e - texes);
            else
                pend_idx[k] = -1;
        }
        int kept = 0, evicted = 0;
        for (int i = 0; i < tex_count; i++) {
            int keep = texes[i].pending || texes[i].last_frame >= cutoff;
            if (!keep) {
                if (texes[i].tex) glDeleteTextures(1, &texes[i].tex);
                if (tex_total_bytes >= texes[i].gpu_bytes) tex_total_bytes -= texes[i].gpu_bytes;
                else tex_total_bytes = 0;
                evicted++;
                continue;
            }
            if (kept != i) {
                texes[kept] = texes[i];
                for (int k = 0; k < MAX_PEND; k++) if (pend_idx[k] == i) pend_idx[k] = kept;
            }
            kept++;
        }
        if (evicted > 0) {
            for (int k = 0; k < MAX_PEND; k++) if (pend_idx[k] >= 0) pend[k].e = &texes[pend_idx[k]];
            tex_count = kept;
            tex_index_clear();
            for (int i = 0; i < tex_count; i++) tex_index_add(i);
            gl_epoch++;
            total_evicted += evicted;
        }
    }
    if (total_evicted > 0) {
        tex_evictions++;
        hle_log("[gl] cache de textures LRU (%u) : %d evincees, reste %d (%.1f Mo)\n",
                tex_evictions, total_evicted, tex_count, (double)tex_total_bytes / 1048576.0);
    }
}

static void rgb565(uint16_t v, uint8_t* o) { o[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63); o[2] = (uint8_t)((v & 31) * 255 / 31); o[3] = 255; }
static void rgb5a3(uint16_t v, uint8_t* o) {
    if (v & 0x8000) { o[0] = (uint8_t)(((v >> 10) & 31) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 31) * 255 / 31); o[2] = (uint8_t)((v & 31) * 255 / 31); o[3] = 255; }
    else { o[0] = (uint8_t)(((v >> 8) & 15) * 17); o[1] = (uint8_t)(((v >> 4) & 15) * 17); o[2] = (uint8_t)((v & 15) * 17); o[3] = (uint8_t)(((v >> 12) & 7) * 255 / 7); }
}
static void pal_color(uint32_t off, uint32_t tfmt, int idx, uint8_t* o) {
    uint16_t v = tlut_mem[(off * 256 + (uint32_t)idx) & (sizeof tlut_mem / 2 - 1)];
    if (tfmt == 0) { o[0] = o[1] = o[2] = (uint8_t)(v & 0xFF); o[3] = (uint8_t)(v >> 8); }
    else if (tfmt == 1) rgb565(v, o);
    else rgb5a3(v, o);
}

static void decode_texture(const uint8_t* src, int fmt, int w, int h, uint32_t toff, uint32_t tfmt, uint8_t* out) {
    int bw, bh;
    switch (fmt) { case 0: case 8: case 14: bw = 8; bh = 8; break; case 1: case 2: case 9: bw = 8; bh = 4; break; default: bw = 4; bh = 4; break; }
    int tx = (w + bw - 1) / bw, ty = (h + bh - 1) / bh;
    const uint8_t* p = src;
    for (int by = 0; by < ty; by++) for (int bx = 0; bx < tx; bx++) {
        if (fmt == 14) {                           /* CMPR : 4 sous-blocs DXT1 de 4x4 */
            for (int sb = 0; sb < 4; sb++, p += 8) {
                uint16_t c0 = be16(p), c1 = be16(p + 2);
                uint8_t col[4][4]; rgb565(c0, col[0]); rgb565(c1, col[1]);
                if (c0 > c1) { for (int k = 0; k < 3; k++) { col[2][k] = (uint8_t)((2 * col[0][k] + col[1][k]) / 3); col[3][k] = (uint8_t)((col[0][k] + 2 * col[1][k]) / 3); } col[2][3] = col[3][3] = 255; }
                else { for (int k = 0; k < 3; k++) { col[2][k] = (uint8_t)((col[0][k] + col[1][k]) / 2); col[3][k] = 0; } col[2][3] = 255; col[3][3] = 0; }
                for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
                    int x = bx * 8 + (sb & 1) * 4 + c, y = by * 8 + (sb >> 1) * 4 + r;
                    if (x >= w || y >= h) continue;
                    memcpy(out + ((size_t)y * w + x) * 4, col[(p[4 + r] >> (6 - 2 * c)) & 3], 4);
                }
            }
            continue;
        }
        if (fmt == 6) {                            /* RGBA8 : bloc AR puis bloc GB */
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
                int x = bx * 4 + c, y = by * 4 + r;
                if (x < w && y < h) { uint8_t* o = out + ((size_t)y * w + x) * 4; o[3] = p[(r * 4 + c) * 2]; o[0] = p[(r * 4 + c) * 2 + 1]; o[1] = p[32 + (r * 4 + c) * 2]; o[2] = p[32 + (r * 4 + c) * 2 + 1]; }
            }
            p += 64; continue;
        }
        for (int r = 0; r < bh; r++) for (int c = 0; c < bw; c++) {
            int x = bx * bw + c, y = by * bh + r;
            uint8_t px[4] = { 0, 0, 0, 255 };
            switch (fmt) {
            case 0: { uint8_t b = p[(r * bw + c) / 2]; uint8_t v = (uint8_t)(((c & 1) ? (b & 15) : (b >> 4)) * 17); px[0] = px[1] = px[2] = px[3] = v; } break;
            case 1: { uint8_t v = p[r * bw + c]; px[0] = px[1] = px[2] = px[3] = v; } break;
            case 2: { uint8_t b = p[r * bw + c]; px[0] = px[1] = px[2] = (uint8_t)((b & 15) * 17); px[3] = (uint8_t)((b >> 4) * 17); } break;
            case 3: { const uint8_t* q = p + (r * bw + c) * 2; px[0] = px[1] = px[2] = q[1]; px[3] = q[0]; } break;
            case 4: rgb565(be16(p + (r * bw + c) * 2), px); break;
            case 5: rgb5a3(be16(p + (r * bw + c) * 2), px); break;
            case 8: { uint8_t b = p[(r * bw + c) / 2]; pal_color(toff, tfmt, (c & 1) ? (b & 15) : (b >> 4), px); } break;
            case 9: pal_color(toff, tfmt, p[r * bw + c], px); break;
            case 10: pal_color(toff, tfmt, be16(p + (r * bw + c) * 2) & 0x3FFF, px); break;
            default: break;
            }
            if (x < w && y < h) memcpy(out + ((size_t)y * w + x) * 4, px, 4);
        }
        p += (size_t)bw * bh * fmt_bits(fmt) / 8;
    }
}

static const int wrap_map[3] = { GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT };

/* ---- Audit des fonctionnalités GX utilisées par le jeu (PBR_GXAUDIT=1) : compte, par catégorie, ce que le jeu demande ; sert à repérer ce que le moteur ne rend pas. ---- */
static struct {
    unsigned long long draws, ind, fog, cmp_c, cmp_a, dither, dstalpha, ztex, mip, texproj, tgtype[8], fogtype[8], logic[16], prim[8], nst[17], copyfmt[16], copy_xfb, copy_tex, zcomp_after;
} aud;
static int aud_on = -1;
typedef struct { uint32_t k[6]; unsigned long long n; } dvE;
typedef struct { dvE e[48]; int cnt; unsigned long long other; } dv_t;
static dv_t dv_tgr, dv_fog, dv_lw, dv_sco, dv_ysc, dv_pix, dv_cpy, dv_bld, dv_cmp, dv_tfmt, dv_tmode, dv_su, dv_gm, dv_tgx, dv_vtx;
static void dv_add(dv_t* t, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {
    uint32_t k[6] = { a, b, c, d, e, f };
    for (int i = 0; i < t->cnt; i++) if (!memcmp(t->e[i].k, k, sizeof k)) { t->e[i].n++; return; }
    if (t->cnt < 48) { memcpy(t->e[t->cnt].k, k, sizeof k); t->e[t->cnt++].n = 1; } else t->other++;
}
static void dv_print(const char* name, dv_t* t) {
    hle_log("[audit] %s (%d valeurs distinctes, %llu hors table) :", name, t->cnt, t->other);
    for (int i = 0; i < t->cnt; i++) hle_log(" [%X %X %X %X %X %X]x%llu", t->e[i].k[0], t->e[i].k[1], t->e[i].k[2], t->e[i].k[3], t->e[i].k[4], t->e[i].k[5], t->e[i].n);
    hle_log("\n");
}
static TexEntry* find_texture(int unit, int* active_u, GLuint* bound_tex) {
    int r = unit < 4 ? unit : unit - 4;
    uint32_t im = gx.bp[(unit < 4 ? 0x88 : 0xA8) + r], ad = gx.bp[(unit < 4 ? 0x94 : 0xB4) + r], mode = gx.bp[(unit < 4 ? 0x80 : 0xA0) + r], tl = gx.bp[(unit < 4 ? 0x98 : 0xB8) + r];
    int w = (int)(im & 0x3FF) + 1, h = (int)((im >> 10) & 0x3FF) + 1, fmt = (int)((im >> 20) & 15);
    uint32_t addr = (ad & 0xFFFFFF) << 5;
    uint32_t toff = tl & 0x3FF, tfmt = (tl >> 10) & 3;
    if (aud_on > 0) { dv_add(&dv_tfmt, (uint32_t)fmt, tfmt, 0, 0, 0, 0); dv_add(&dv_tmode, mode & 0x1FFFFF, 0, 0, 0, 0, 0); }
    int isc = fmt == 8 || fmt == 9 || fmt == 10;
    if (!isc) { toff = 0; tfmt = 0; }
    const uint8_t* mem = PPC_MEM(addr);
    size_t nbytes = tex_bytes(fmt, w, h);
    TexEntry* e = NULL;
    for (int j = tex_head[tex_bucket(addr, w, h)]; j; j = tex_next[j - 1]) {
        TexEntry* t = &texes[j - 1];
        if (t->addr == addr && t->w == w && t->h == h && t->fmt == fmt && t->tlut_off == toff && t->tlut_fmt == tfmt) { e = t; break; }
    }
    if (e && e->checked == tex_stamp) goto params;
    if (e && e->is_copy && e->pending) { e->checked = tex_stamp; goto params; }   /* copie EFB pas encore relue : la texture GL fait foi */
    uint64_t hsh = hash_mem(mem, nbytes);
    if (isc) { uint64_t th = 0; for (int i = 0; i < 256; i++) th = th * 31 + tlut_mem[(toff * 256 + (uint32_t)i) & (sizeof tlut_mem / 2 - 1)]; hsh ^= th * 0x9E3779B97F4A7C15ULL; }
    if (e && e->is_copy) {                      /* texture issue d'une copie EFB : valable tant que la mémoire n'a pas changé */
        if (e->hash == hsh) { e->checked = tex_stamp; goto params; }
        e->is_copy = 0;
        e->hash = 0;
    }
    if (e && e->hash == hsh) { e->checked = tex_stamp; goto params; }
    if (!e) {
        if (tex_count >= MAX_TEX) tex_purge(1);
        e = &texes[tex_count++];
        memset(e, 0, sizeof *e);
        e->addr = addr; e->w = w; e->h = h; e->fmt = fmt; e->tlut_off = toff; e->tlut_fmt = tfmt;
        tex_index_add(tex_count - 1);
        glGenTextures(1, &e->tex);
    }
    {
        static uint8_t* tex_scratch; static size_t tex_scratch_cap;
        size_t need = (size_t)w * (size_t)h * 4;
        if (need > tex_scratch_cap) {
            uint8_t* nb = (uint8_t*)realloc(tex_scratch, need);
            if (!nb) return e;
            tex_scratch = nb; tex_scratch_cap = need;
        }
        uint8_t* rgba = tex_scratch;
        { static int lg2 = -1; if (lg2 < 0) lg2 = getenv("PBR_COPYLOG") != NULL; if (lg2 && w >= 64 && h >= 64 && !(w == 512 && fmt == 8)) hle_log("[decode-texture] addr=%08X %dx%d fmt=%d\n", addr, w, h, fmt); }
        decode_texture(mem, fmt, w, h, toff, tfmt, rgba);
        {   /* PBR_TEXDUMP=dossier : écrit chaque texture décodée (>= 64x64) en BMP pour le diagnostic */
            static const char* dir; static int init, n;
            if (!init) { init = 1; dir = getenv("PBR_TEXDUMP"); }
            static long long only = -2; if (only == -2) { const char* e2 = getenv("PBR_TEXDUMPADDR"); only = e2 ? (long long)strtoul(e2, NULL, 16) : -1; }
            if (dir && n < 600 && (only >= 0 ? addr == (uint32_t)only : (w >= 64 && h >= 64 && !(w == 512 && h == 512 && fmt == 8)))) {   /* atlas de texte dynamique exclu */
                char path[512]; snprintf(path, sizeof path, "%s\\t%04d_%08X_%dx%d_f%d.bmp", dir, n++, addr, w, h, fmt);
                FILE* f = fopen(path, "wb");
                if (f) {
                    uint32_t sz = 54 + (uint32_t)w * h * 4; uint8_t hd[54] = { 'B', 'M' };
                    memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40; memcpy(hd + 18, &w, 4); int nh = -h; memcpy(hd + 22, &nh, 4); hd[26] = 1; hd[28] = 32;
                    fwrite(hd, 1, 54, f);
                    for (int i = 0; i < w * h; i++) { uint8_t px[4] = { rgba[i * 4 + 2], rgba[i * 4 + 1], rgba[i * 4], rgba[i * 4 + 3] }; fwrite(px, 1, 4, f); }
                    fclose(f);
                }
                snprintf(path + strlen(path) - 4, 8, ".bin");   /* octets bruts (avant décodage) */
                f = fopen(path, "wb");
                if (f) { fwrite(mem, 1, nbytes, f); fclose(f); }
            }
        }
        int uw = w, uh = h;
        uint8_t* rep_owned = NULL;
        if (mods_active()) {   /* mods : texture de remplacement du joueur (packs au format Dolphin), éventuellement plus grande */
            uint32_t pbase = (toff * 256) & (sizeof tlut_mem / 2 - 1); int pent = fmt == 8 ? 16 : fmt == 9 ? 256 : 16384;
            if (pbase + (uint32_t)pent > sizeof tlut_mem / 2) pent = (int)(sizeof tlut_mem / 2 - pbase);
            int ow, oh; rep_owned = mods_texture(mem, nbytes, w, h, fmt, isc ? &tlut_mem[pbase] : NULL, pent, rgba, &ow, &oh);
            if (rep_owned) { rgba = rep_owned; uw = ow; uh = oh; }
        }
        if (*active_u != unit) { glActiveTexture(GL_TEXTURE0 + (GLenum)unit); *active_u = unit; }
        glBindTexture(GL_TEXTURE_2D, e->tex);
        *bound_tex = e->tex;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (e->alloc_w == uw && e->alloc_h == uh && !e->mips) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, uw, uh, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, uw, uh, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            e->alloc_w = uw; e->alloc_h = uh; e->mips = 0;   /* les niveaux de mipmap sont generes a la demande (voir params) */
            tex_set_bytes(e, tex_est_bytes(uw, uh, 0));
        }
        if (rep_owned) free(rep_owned);
        e->hash = hsh; e->checked = tex_stamp; e->is_copy = 0; e->wrap_s = -1;
        tex_param_ver++;
    }
params:
    e->last_frame = frame_no;
    {
        int ws = (int)(mode & 3), wt = (int)((mode >> 2) & 3), mag = (int)((mode >> 4) & 1), mn = (int)((mode >> 5) & 7);
        if (ws > 2) ws = 0;
        if (wt > 2) wt = 0;
        uint32_t m1 = gx.bp[(unit < 4 ? 0x84 : 0xA4) + r];
        int minlod = (int)(m1 & 0xFF), maxlod = (int)((m1 >> 8) & 0xFF), bias = (int)(int8_t)((mode >> 9) & 0xFF);
        /* Filtrage : ne jamais fabriquer de mipmaps sur des textures non mipmappees clampées (CLAMP_TO_EDGE), NPOT
         * (ex. flipbooks d'yeux 32x240 de Têtarte / Ptitard) ou petites (< 64x64) : la moyenne des bords fait baver
         * narines, spirales et yeux adjacents sur tout le modèle, tout en consommant +33 % de VRAM/RAM.
         * Les textures répétables puissances de 2 >= 64x64 et celles déjà mipmappees par le jeu gardent trilinéaire + aniso. */
        int is_pot = (e->w & (e->w - 1)) == 0 && (e->h & (e->h - 1)) == 0;
        int can_gen_mip = (ws != 0 && wt != 0 && is_pot && e->w >= 64 && e->h >= 64);
        int gxmip = (mn == 1 || mn == 2 || mn == 5 || mn == 6) && !e->is_copy && e->w >= 2 && e->h >= 2 && maxlod > 0;
        int enh = g_aniso && mn >= 4 && !e->is_copy && (gxmip || can_gen_mip);
        int usemip = enh || gxmip;
        int full_lod = enh && can_gen_mip && !gxmip;
        int minf = enh ? 0x2703 : gxmip ? (mn == 1 ? 0x2700 : mn == 2 ? 0x2702 : mn == 5 ? 0x2701 : 0x2703) : (mn >= 4 ? GL_LINEAR : GL_NEAREST);
        int magf = mag ? GL_LINEAR : GL_NEAREST;
        if (g_set.texfilter == 1 && !e->is_copy) { magf = GL_LINEAR; if (!usemip) minf = GL_LINEAR; }
        else if (g_set.texfilter == 2 && !e->is_copy) { magf = GL_NEAREST; minf = GL_NEAREST; usemip = 0; full_lod = 0; }
        int lodb = g_set.lodbias;
        uint64_t sig = (uint64_t)(enh ? g_aniso : 0) | ((uint64_t)(uint8_t)bias << 8) | ((uint64_t)minlod << 16) | ((uint64_t)maxlod << 24) | ((uint64_t)usemip << 32) | ((uint64_t)(g_set.texfilter & 3) << 33) | ((uint64_t)full_lod << 35) | ((uint64_t)(uint8_t)(lodb + 16) << 36);
        if (e->wrap_s != ws || e->wrap_t != wt || e->mag != magf || e->min != minf || e->psig != sig) {
            if (*active_u != unit) { glActiveTexture(GL_TEXTURE0 + (GLenum)unit); *active_u = unit; }
            if (*bound_tex != e->tex) { glBindTexture(GL_TEXTURE_2D, e->tex); *bound_tex = e->tex; }
            if (usemip && !e->mips) {
                glGenerateMipmap(GL_TEXTURE_2D);
                e->mips = 1;
                tex_set_bytes(e, tex_est_bytes(e->alloc_w > 0 ? e->alloc_w : e->w, e->alloc_h > 0 ? e->alloc_h : e->h, 1));
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_map[ws]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_map[wt]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magf);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf);
            if (usemip) {
                glTexParameterf(GL_TEXTURE_2D, 0x813A /* GL_TEXTURE_MIN_LOD */, full_lod ? -1000.0f : (float)minlod / 16.0f);
                glTexParameterf(GL_TEXTURE_2D, 0x813B /* GL_TEXTURE_MAX_LOD */, full_lod ? 1000.0f : (float)maxlod / 16.0f);
                glTexParameterf(GL_TEXTURE_2D, 0x8501 /* GL_TEXTURE_LOD_BIAS */, (float)bias / 32.0f + (float)lodb * 0.25f);
            }
            glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, enh ? (float)g_aniso : 1.0f);
            e->wrap_s = ws; e->wrap_t = wt; e->mag = magf; e->min = minf; e->psig = sig;
            tex_param_ver++;
        }
    }
    return e;
}

/* ======================================================================== TEV -> GLSL */

#define PROG_KEY_MAX 52
typedef struct {
    uint32_t key[PROG_KEY_MAX]; int nkey; GLuint prog;
    uint64_t last_frame;
    uint8_t u_ac_set, u_konst_set, u_reg_set;
    uint32_t u_ac_val;
    int8_t u_flip_val[8];
    float u_konst_val[16], u_reg_val[16];
    GLint u_konst, u_reg, u_flip[8], u_acomp0, u_acomp1, u_alogic, u_aref0, u_aref1, u_tex, u_fog, u_fogcol, u_fogr, u_fogk, u_sc, u_indm, u_indsc;
} Prog;
#define MAX_PROG 4096
#define PROG_HASH 16384                 /* puissance de 2 > 2 x MAX_PROG */
static Prog progs[MAX_PROG];
static int prog_count;
static int32_t prog_hash[PROG_HASH];    /* indice + 1 ; 0 = vide */
static unsigned prog_evictions; static unsigned long long dc_in, dc_zero, dc_notri, dc_noprog, dc_issued;
static double prog_ms;   /* temps cumulé de compilation des programmes TEV */
static uint32_t prog_key_hash(const uint32_t* key, int nk) { uint32_t h = 2166136261u; for (int i = 0; i < nk; i++) { h ^= key[i]; h *= 16777619u; h ^= h >> 15; } return h; }
static void prog_evict_old(void) {
    int kept = 0;
    memset(prog_hash, 0, sizeof prog_hash);
    uint64_t cutoff = frame_no > 2 ? frame_no - 2 : 0;
    for (int i = 0; i < prog_count; i++) {
        if (progs[i].last_frame >= cutoff && kept < MAX_PROG / 2) {
            if (kept != i) progs[kept] = progs[i];
            uint32_t h = prog_key_hash(progs[kept].key, progs[kept].nkey) & (PROG_HASH - 1);
            while (prog_hash[h]) h = (h + 1) & (PROG_HASH - 1);
            prog_hash[h] = kept + 1;
            kept++;
        } else if (progs[i].prog) {
            glDeleteProgram(progs[i].prog);
        }
    }
    if (kept >= MAX_PROG) {
        for (int i = 0; i < kept; i++) if (progs[i].prog) glDeleteProgram(progs[i].prog);
        memset(prog_hash, 0, sizeof prog_hash);
        kept = 0;
    }
    prog_count = kept;
    prog_evictions++;
    glUseProgram(0);
    gl_epoch++;
    hle_log("[gl] cache de programmes TEV purge (%u) : %d programmes conserves\n", prog_evictions, prog_count);
}

static const char* VS =
    "#version 330 core\n"
    "layout(location=0) in vec4 a_pos; layout(location=1) in vec4 a_c0; layout(location=2) in vec4 a_c1;\n"
    "layout(location=3) in vec3 a_t0; layout(location=4) in vec3 a_t1; layout(location=5) in vec3 a_t2; layout(location=6) in vec3 a_t3;\n"
    "layout(location=7) in vec3 a_t4; layout(location=8) in vec3 a_t5; layout(location=9) in vec3 a_t6; layout(location=10) in vec3 a_t7;\n"
    "out vec4 v_c0; out vec4 v_c1; out vec3 v_t[8];\n"
    "void main(){ gl_Position=a_pos; v_c0=a_c0; v_c1=a_c1; v_t[0]=a_t0; v_t[1]=a_t1; v_t[2]=a_t2; v_t[3]=a_t3; v_t[4]=a_t4; v_t[5]=a_t5; v_t[6]=a_t6; v_t[7]=a_t7; }\n";

static char* sb; static size_t sb_len, sb_cap;
static void sb_add(const char* fmt, ...) {
    char tmp[1024]; va_list ap;
    va_start(ap, fmt); int n = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (sb_len + (size_t)n + 1 > sb_cap) { sb_cap = (sb_len + (size_t)n + 1) * 2 + 4096; sb = (char*)realloc(sb, sb_cap); }
    memcpy(sb + sb_len, tmp, (size_t)n + 1); sb_len += (size_t)n;
}

static const char* color_in(int sel, int stage, char* buf, int ksel) {
    static const char* names[16] = { "prev.rgb", "vec3(prev.a)", "r0.rgb", "vec3(r0.a)", "r1.rgb", "vec3(r1.a)", "r2.rgb", "vec3(r2.a)", "tex.rgb", "vec3(tex.a)", "ras.rgb", "vec3(ras.a)", "vec3(1.0)", "vec3(0.5)", "", "vec3(0.0)" };
    if (sel != 14) return names[sel];
    static const char* fr[8] = { "1.0", "0.875", "0.75", "0.625", "0.5", "0.375", "0.25", "0.125" };
    (void)stage;
    if (ksel < 8) sprintf(buf, "vec3(%s)", fr[ksel]);
    else if (ksel >= 12 && ksel <= 15) sprintf(buf, "u_konst[%d].rgb", ksel - 12);
    else if (ksel >= 16 && ksel <= 31) sprintf(buf, "vec3(u_konst[%d].%c)", (ksel - 16) & 3, "rgba"[(ksel - 16) >> 2]);
    else sprintf(buf, "vec3(1.0)");
    return buf;
}
static const char* alpha_in(int sel, int kasel, char* buf) {
    static const char* names[8] = { "prev.a", "r0.a", "r1.a", "r2.a", "tex.a", "ras.a", "", "0.0" };
    if (sel != 6) return names[sel];
    static const char* fr[8] = { "1.0", "0.875", "0.75", "0.625", "0.5", "0.375", "0.25", "0.125" };
    if (kasel < 8) sprintf(buf, "%s", fr[kasel]);
    else if (kasel >= 16 && kasel <= 31) sprintf(buf, "u_konst[%d].%c", (kasel - 16) & 3, "rgba"[(kasel - 16) >> 2]);
    else sprintf(buf, "1.0");
    return buf;
}

/* Étage TEV en entiers (voir get_program) : écrit la combinaison couleur/alpha de l'étage et ferme le bloc ouvert par l'appelant. */
static const char* ci_int(int sel, int ksel, char* buf) {
    static const char* names[16] = { "prev.rgb", "ivec3(prev.a)", "r0.rgb", "ivec3(r0.a)", "r1.rgb", "ivec3(r1.a)", "r2.rgb", "ivec3(r2.a)", "tex.rgb", "ivec3(tex.a)", "ras.rgb", "ivec3(ras.a)", "ivec3(255)", "ivec3(128)", "", "ivec3(0)" };
    static const int fr[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };
    if (sel != 14) return names[sel];
    if (ksel < 8) sprintf(buf, "ivec3(%d)", fr[ksel]);
    else if (ksel >= 12 && ksel <= 15) sprintf(buf, "ik[%d].rgb", ksel - 12);
    else if (ksel >= 16 && ksel <= 31) sprintf(buf, "ivec3(ik[%d].%c)", (ksel - 16) & 3, "rgba"[(ksel - 16) >> 2]);
    else sprintf(buf, "ivec3(255)");
    return buf;
}
static const char* ai_int(int sel, int kasel, char* buf) {
    static const char* names[8] = { "prev.a", "r0.a", "r1.a", "r2.a", "tex.a", "ras.a", "", "0" };
    static const int fr[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };
    if (sel != 6) return names[sel];
    if (kasel < 8) sprintf(buf, "%d", fr[kasel]);
    else if (kasel >= 16 && kasel <= 31) sprintf(buf, "ik[%d].%c", (kasel - 16) & 3, "rgba"[(kasel - 16) >> 2]);
    else sprintf(buf, "255");
    return buf;
}
/* Interpolation du TEV : res = d (+/-) ((a<<8)+(b-a)*(c+(c>>7))) >> 8, décalage appliqué avant l'arrondi ; arrondi (+128, ou +127 en
   soustraction) pour la couleur si l'échelle n'est pas 1/2, pour l'alpha si elle l'est. */
static void tev_lerp_int(const char* T, const char* res, const char* a, const char* b, const char* c, const char* d, int bias, int sub, int shift, int is_alpha) {
    sb_add("  %s %s; { %s c2=%s+(%s>>7); %s d2=%s%s; %s l=(%s<<8)+(%s-%s)*c2;", T, res, T, c, c, T, d, bias == 1 ? "+128" : bias == 2 ? "-128" : "", T, a, b, a);
    if (shift != 3 && shift) sb_add(" l<<=%d; d2<<=%d;", shift, shift);
    if ((shift == 3) == is_alpha) sb_add(" l+=%d;", sub ? 127 : 128);
    sb_add(" %s=d2%s(l>>8); }\n", res, sub ? "-" : "+");
    if (shift == 3) sb_add("  %s>>=1;\n", res);
}
static void tev_stage_int(uint32_t ce, uint32_t ae, int kc, int ka) {
    static const char* dest[4] = { "prev", "r0", "r1", "r2" };
    char b1[64], b2[64], b3[64], b4[64];
    int cbias = (int)((ce >> 16) & 3), csub = (int)((ce >> 18) & 1), cclamp = (int)((ce >> 19) & 1), cshift = (int)((ce >> 20) & 3), cdest = (int)((ce >> 22) & 3);
    sb_add("  ivec3 ca=(%s)&255, cb=(%s)&255, cc=(%s)&255, cd=%s;\n", ci_int((int)((ce >> 12) & 15), kc, b1), ci_int((int)((ce >> 8) & 15), kc, b2),
           ci_int((int)((ce >> 4) & 15), kc, b3), ci_int((int)(ce & 15), kc, b4));
    static const char* cmpc[8] = {   /* comparaison (bias 3) : d + (a > b ? c : 0) sur R8, GR16, BGR24 ou RGB8 par canal */
        "(ca.r>cb.r ? cc : ivec3(0))", "(ca.r==cb.r ? cc : ivec3(0))",
        "((ca.r+256*ca.g)>(cb.r+256*cb.g) ? cc : ivec3(0))", "((ca.r+256*ca.g)==(cb.r+256*cb.g) ? cc : ivec3(0))",
        "((ca.r+256*ca.g+65536*ca.b)>(cb.r+256*cb.g+65536*cb.b) ? cc : ivec3(0))", "((ca.r+256*ca.g+65536*ca.b)==(cb.r+256*cb.g+65536*cb.b) ? cc : ivec3(0))",
        "(ivec3(greaterThan(ca,cb))*cc)", "(ivec3(equal(ca,cb))*cc)" };
    if (cbias == 3) sb_add("  ivec3 cres=cd+%s;\n", cmpc[(cshift << 1) | csub]);
    else tev_lerp_int("ivec3", "cres", "ca", "cb", "cc", "cd", cbias, csub, cshift, 0);
    sb_add("  cres=%s;\n", cclamp ? "clamp(cres,0,255)" : "clamp(cres,-1024,1023)");
    int abias = (int)((ae >> 16) & 3), asub = (int)((ae >> 18) & 1), aclamp = (int)((ae >> 19) & 1), ashift = (int)((ae >> 20) & 3), adest = (int)((ae >> 22) & 3);
    sb_add("  int aa=(%s)&255, ab=(%s)&255, ac=(%s)&255, ad=%s;\n", ai_int((int)((ae >> 13) & 7), ka, b1), ai_int((int)((ae >> 10) & 7), ka, b2),
           ai_int((int)((ae >> 7) & 7), ka, b3), ai_int((int)((ae >> 4) & 7), ka, b4));
    static const char* cmpa[8] = {   /* comparaison alpha : modes 0..5 sur les couleurs a/b de l'étage, 6/7 sur leur alpha */
        "(ca.r>cb.r ? ac : 0)", "(ca.r==cb.r ? ac : 0)",
        "((ca.r+256*ca.g)>(cb.r+256*cb.g) ? ac : 0)", "((ca.r+256*ca.g)==(cb.r+256*cb.g) ? ac : 0)",
        "((ca.r+256*ca.g+65536*ca.b)>(cb.r+256*cb.g+65536*cb.b) ? ac : 0)", "((ca.r+256*ca.g+65536*ca.b)==(cb.r+256*cb.g+65536*cb.b) ? ac : 0)",
        "(aa>ab ? ac : 0)", "(aa==ab ? ac : 0)" };
    if (abias == 3) sb_add("  int ares=ad+%s;\n", cmpa[(ashift << 1) | asub]);
    else tev_lerp_int("int", "ares", "aa", "ab", "ac", "ad", abias, asub, ashift, 1);
    sb_add("  ares=%s;\n", aclamp ? "clamp(ares,0,255)" : "clamp(ares,-1024,1023)");
    sb_add("  %s.rgb=cres; %s.a=ares;\n }\n", dest[cdest], dest[adest]);
}

static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
#ifdef PBR_GLES
    /* Android OpenGL ES 3.2 : traduit #version 330 core en #version 300 es + precision par defaut. */
    if (!strncmp(src, "#version 330 core", 17)) {
        const char* hdr = "#version 300 es\nprecision highp float;\nprecision highp int;\n";
        const char* parts[2] = { hdr, src + 17 };
        glShaderSource(s, 2, parts, NULL);
    } else {
        glShaderSource(s, 1, &src, NULL);
    }
#else
    glShaderSource(s, 1, &src, NULL);
#endif
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log); hle_log("[gl] erreur de shader : %s\n--- source:\n%s\n", log, src); return 0; }
    return s;
}

/* Cache disque des programmes TEV (binaires du pilote, GL_ARB_get_program_binary) : la compilation d'un programme coûte ~5 ms et un combat
 * en crée plus de 1 400 (6,9 s cumulés, parfois des dizaines dans la même seconde : chutes de cadence à l'apparition d'une attaque).
 * Les binaires sont écrits au fil de l'eau puis tous rechargés au démarrage suivant ; le fichier est invalidé si le pilote, le GPU ou
 * l'exécutable changent (glProgramBinary échoue alors proprement et le programme est recompilé). PBR_NOSHADERCACHE=1 : désactivé. */
typedef void (APIENTRY* PFN_GetProgramBinary)(GLuint, GLsizei, GLsizei*, GLenum*, void*);
typedef void (APIENTRY* PFN_ProgramBinary)(GLuint, GLenum, const void*, GLsizei);
typedef void (APIENTRY* PFN_ProgramParameteri)(GLuint, GLenum, GLint);
static PFN_GetProgramBinary pGetProgramBinary; static PFN_ProgramBinary pProgramBinary; static PFN_ProgramParameteri pProgramParameteri;
static FILE* shc_f; static unsigned shc_loaded, shc_rejected;
static void prog_setup(Prog* p, uint32_t ph);
static uint32_t shc_crc(const uint32_t* key, int nk, const uint8_t* d, size_t n) {   /* empreinte d'une entrée : un fichier abîmé n'est jamais transmis au pilote */
    uint32_t h = prog_key_hash(key, nk);
    for (size_t i = 0; i < n; i++) { h ^= d[i]; h *= 16777619u; }
    return h ^ (uint32_t)n;
}
static void shc_store(Prog* p) {
    if (!shc_f) return;
    GLint len = 0; glGetProgramiv(p->prog, 0x8741 /* GL_PROGRAM_BINARY_LENGTH */, &len);
    if (len <= 0 || len > (1 << 24)) return;
    void* buf = malloc((size_t)len); if (!buf) return;
    GLsizei got = 0; GLenum fmt = 0; pGetProgramBinary(p->prog, len, &got, &fmt, buf);
    if (got > 0) {
        uint32_t hd[4] = { (uint32_t)p->nkey, (uint32_t)fmt, (uint32_t)got, shc_crc(p->key, p->nkey, (const uint8_t*)buf, (size_t)got) };
        fwrite(hd, 4, 4, shc_f); fwrite(p->key, 4, (size_t)p->nkey, shc_f); fwrite(buf, 1, (size_t)got, shc_f); fflush(shc_f);
    }
    free(buf);
}
static Prog* get_program(int nst) {
    static int no_ind = -1; if (no_ind < 0) no_ind = getenv("PBR_NOIND") != NULL;   /* PBR_NOIND=1 : ignore les textures indirectes (comparaison) */
    /* Clé canonique sans perte : n'inclut que les bits qui influencent réellement le GLSL généré
     * (ignore les registres KSEL/TREF/indirects/brouillard d'étages inactifs qui saturaient le cache sur de longues sessions). */
    uint32_t key[PROG_KEY_MAX]; int nk = 0;
    uint32_t f1 = gx.bp[0xF1];
    int ftype = (int)((f1 >> 21) & 7), fproj = (int)((f1 >> 20) & 1), frange = (int)((gx.bp[0xE8] >> 18) & 1);
    uint32_t fog_key = ftype ? ((uint32_t)ftype | ((uint32_t)fproj << 3) | ((uint32_t)frange << 4)) : 0u;
    key[nk++] = (uint32_t)nst | (fog_key << 5);
    int numind = (int)((gx.bp[0x00] >> 16) & 7);
    for (int s = 0; s < nst; s++) {
        uint32_t ce = gx.bp[0xC0 + 2 * s] & 0xFFFFFFu, ae = gx.bp[0xC1 + 2 * s] & 0xFFFFFFu;
        uint32_t tr = gx.bp[0x28 + (s >> 1)], ks = gx.bp[0xF6 + (s >> 1)];
        int odd = s & 1;
        int tmap = (int)((tr >> (odd ? 12 : 0)) & 7), tcoord = (int)((tr >> (odd ? 15 : 3)) & 7);
        int ten = (int)((tr >> (odd ? 18 : 6)) & 1), chan = (int)((tr >> (odd ? 19 : 7)) & 7);
        int kc = (int)((ks >> (odd ? 14 : 4)) & 31), ka = (int)((ks >> (odd ? 19 : 9)) & 31);
        int rsw = (int)(ae & 3), tsw = (int)((ae >> 2) & 3);
        uint32_t swr_bits = 0u, swt_bits = 0u;
        if (chan <= 1) swr_bits = (gx.bp[0xF6 + 2 * rsw] & 0xFu) | ((gx.bp[0xF6 + 2 * rsw + 1] & 0xFu) << 4);
        if (ten) swt_bits = (gx.bp[0xF6 + 2 * tsw] & 0xFu) | ((gx.bp[0xF6 + 2 * tsw + 1] & 0xFu) << 4);
        int use_kc = (((ce >> 12) & 15) == 14) || (((ce >> 8) & 15) == 14) || (((ce >> 4) & 15) == 14) || ((ce & 15) == 14);
        int use_ka = (((ae >> 13) & 7) == 6) || (((ae >> 10) & 7) == 6) || (((ae >> 7) & 7) == 6) || (((ae >> 4) & 7) == 6);
        uint32_t ind_c = 0u;
        if (numind && ten && !no_ind) {
            uint32_t ic = gx.bp[0x10 + s]; int imid = (int)((ic >> 9) & 15);
            if (imid >= 1 && imid <= 3) {
                uint32_t bt = ic & 3u, ifmt = (ic >> 2) & 3u, ibias = (ic >> 4) & 7u;
                uint32_t iref = (gx.bp[0x27] >> (6u * bt)) & 0x3Fu;
                ind_c = bt | (ifmt << 2) | (ibias << 4) | ((uint32_t)imid << 7) | (iref << 9);
            }
        }
        uint32_t ch_c = (uint32_t)(chan <= 1 ? chan : 2);
        uint32_t tm_c = ten ? (uint32_t)tmap : 0u, tc_c = ten ? (uint32_t)tcoord : 0u;
        uint32_t kc_c = use_kc ? (uint32_t)kc : 0u, ka_c = use_ka ? (uint32_t)ka : 0u;
        key[nk++] = ce | (swr_bits << 24);
        key[nk++] = (ae & 0xFFFFF0u) | (ten ? 1u : 0u) | (ch_c << 1) | (swt_bits << 24);
        key[nk++] = tm_c | (tc_c << 3) | (kc_c << 6) | (ka_c << 11) | (ind_c << 16);
    }
    uint32_t ph = prog_key_hash(key, nk) & (PROG_HASH - 1);
    for (uint32_t h = ph; prog_hash[h]; h = (h + 1) & (PROG_HASH - 1)) { Prog* q = &progs[prog_hash[h] - 1]; if (q->nkey == nk && !memcmp(q->key, key, (size_t)nk * 4)) { q->last_frame = frame_no; return q; } }
    if (prog_count >= MAX_PROG) prog_evict_old();
    Prog* p = &progs[prog_count];
    memset(p, 0, sizeof *p); memcpy(p->key, key, (size_t)nk * 4); p->nkey = nk;
    uint64_t t0q_us = host_now_us();
    sb_len = 0;
    /* TEV en entiers (par défaut) : modèle de Dolphin établi par essais sur le matériel. Entrées a, b, c sur 8 bits, d et registres sur 11 bits
       signés, interpolation (a<<8)+(b-a)*(c+c>>7) arrondie différemment pour la couleur et l'alpha, sortie du dernier étage reprise dans PREV
       quel que soit son registre de destination, puis réduite à 8 bits. PBR_TEVFLOAT=1 : ancien calcul en flottants (comparaison). */
    static int tev_int = -1; if (tev_int < 0) tev_int = getenv("PBR_TEVFLOAT") == NULL;
    sb_add("#version 330 core\nin vec4 v_c0; in vec4 v_c1; in vec3 v_t[8]; out vec4 o_color;\n"
           "uniform vec4 u_konst[4]; uniform vec4 u_reg[4]; uniform sampler2D u_tex[8]; uniform float u_flip[8];\n"
           "uniform int u_acomp0, u_acomp1, u_alogic; uniform float u_aref0, u_aref1;\n"
           "uniform vec4 u_fog; uniform vec4 u_fogcol; uniform vec4 u_fogr; uniform vec4 u_fogk[3]; uniform float u_sc; uniform vec4 u_indm[6]; uniform vec4 u_indsc[2];\n"
           "bool acmp(int c, float a, float r){ if(c==0) return false; if(c==1) return a<r; if(c==2) return abs(a-r)<0.002; if(c==3) return a<=r+0.002; if(c==4) return a>r; if(c==5) return abs(a-r)>=0.002; if(c==6) return a>=r-0.002; return true; }\n"
           "bool acmpi(int c, int a, int r){ if(c==0) return false; if(c==1) return a<r; if(c==2) return a==r; if(c==3) return a<=r; if(c==4) return a>r; if(c==5) return a!=r; if(c==6) return a>=r; return true; }\n"
           "ivec4 q8(vec4 v){ return ivec4(floor(v*255.0+0.5)); }\n");
    if (tev_int) sb_add("void main(){\n ivec4 prev=q8(u_reg[0]), r0=q8(u_reg[1]), r1=q8(u_reg[2]), r2=q8(u_reg[3]); ivec4 tex=ivec4(0), ras=ivec4(0); vec4 texf=vec4(0.0);\n"
                        " ivec4 ik[4]; for(int i=0;i<4;i++) ik[i]=q8(u_konst[i]);\n");
    else sb_add("void main(){\n vec4 prev=u_reg[0], r0=u_reg[1], r1=u_reg[2], r2=u_reg[3]; vec4 tex=vec4(0.0), ras=vec4(0.0);\n");
    const char* TX = tev_int ? "texf" : "tex";
    int last_cdest = 0, last_adest = 0;
    static const char* dest[4] = { "prev", "r0", "r1", "r2" };
    static const char* scl[4] = { "1.0", "2.0", "4.0", "0.5" };
    static const char* bia[4] = { "0.0", "0.5", "-0.5", "0.0" };
    for (int s = 0; s < nst; s++) {
        uint32_t ce = gx.bp[0xC0 + 2 * s], ae = gx.bp[0xC1 + 2 * s];
        uint32_t tr = gx.bp[0x28 + s / 2], ks = gx.bp[0xF6 + s / 2];
        int odd = s & 1;
        int tmap = (int)((tr >> (odd ? 12 : 0)) & 7), tcoord = (int)((tr >> (odd ? 15 : 3)) & 7), ten = (int)((tr >> (odd ? 18 : 6)) & 1), chan = (int)((tr >> (odd ? 19 : 7)) & 7);
        int kc = (int)((ks >> (odd ? 14 : 4)) & 31), ka = (int)((ks >> (odd ? 19 : 9)) & 31);
        int rsw = (int)(ae & 3), tsw = (int)((ae >> 2) & 3);
        char swr[5], swt[5];
        for (int k = 0; k < 4; k++) {
            uint32_t reg = gx.bp[0xF6 + 2 * rsw + (k >> 1)], tr2 = gx.bp[0xF6 + 2 * tsw + (k >> 1)];
            swr[k] = "rgba"[(reg >> (2 * (k & 1))) & 3]; swt[k] = "rgba"[(tr2 >> (2 * (k & 1))) & 3];
        }
        swr[4] = swt[4] = 0;
        sb_add(" {\n");
        uint32_t ic = numind ? gx.bp[0x10 + s] : 0; int imid = (int)((ic >> 9) & 15);
        if (ten && imid >= 1 && imid <= 3 && !no_ind) {   /* etage indirect : decalage = matrice x (S,T,U) lus dans la texture indirecte (en texels de la texture de l'etage) */
            int bt = (int)(ic & 3), ifmt = (int)((ic >> 2) & 3), ibias = (int)((ic >> 4) & 7);
            int imap = (int)((gx.bp[0x27] >> (6 * bt)) & 7), icoord = (int)((gx.bp[0x27] >> (6 * bt + 3)) & 7);
            sb_add("  { vec3 itc=v_t[%d]; vec2 iuv=itc.xy/itc.z*u_indsc[%d].%s; if(u_flip[%d]>0.5) iuv.y=1.0-iuv.y; ivec3 icrd=ivec3(floor(texture(u_tex[%d],iuv).abg*255.0+0.5));\n", icoord, bt >> 1, (bt & 1) ? "zw" : "xy", imap, imap);
            if (ifmt) sb_add("    icrd>>=%d;\n", ifmt == 1 ? 3 : ifmt == 2 ? 4 : 5);   /* 5, 4, 3 bits : bits de poids fort */
            if (ibias & 1) sb_add("    icrd.x-=%d;\n", ifmt ? 1 : 128);
            if (ibias & 2) sb_add("    icrd.y-=%d;\n", ifmt ? 1 : 128);
            if (ibias & 4) sb_add("    icrd.z-=%d;\n", ifmt ? 1 : 128);
            sb_add("    vec2 ioff=vec2(dot(u_indm[%d].xyz,vec3(icrd)),dot(u_indm[%d].xyz,vec3(icrd)));\n", 2 * (imid - 1), 2 * (imid - 1) + 1);
            sb_add("    vec3 tc=v_t[%d]; vec2 uv=tc.xy/tc.z+ioff/vec2(textureSize(u_tex[%d],0)); if(u_flip[%d]>0.5) uv.y=1.0-uv.y; %s=texture(u_tex[%d],uv).%s; }\n", tcoord, tmap, tmap, TX, tmap, swt);
        }
        else if (ten) sb_add("  { vec3 tc=v_t[%d]; vec2 uv=tc.xy/tc.z; if(u_flip[%d]>0.5) uv.y=1.0-uv.y; %s=texture(u_tex[%d],uv).%s; }\n", tcoord, tmap, TX, tmap, swt);
        else sb_add("  %s=vec4(1.0);\n", TX);
        if (tev_int) {
            sb_add("  tex=q8(texf);\n");
            if (chan == 0) sb_add("  ras=q8(v_c0.%s);\n", swr); else if (chan == 1) sb_add("  ras=q8(v_c1.%s);\n", swr); else sb_add("  ras=ivec4(0);\n");
            tev_stage_int(gx.bp[0xC0 + 2 * s], gx.bp[0xC1 + 2 * s], kc, ka);
            last_cdest = (int)((ce >> 22) & 3); last_adest = (int)((ae >> 22) & 3);
            continue;
        }
        if (chan == 0) sb_add("  ras=v_c0.%s;\n", swr); else if (chan == 1) sb_add("  ras=v_c1.%s;\n", swr); else sb_add("  ras=vec4(0.0);\n");
        char b1[64], b2[64], b3[64], b4[64];
        const char* ca = color_in((int)((ce >> 12) & 15), s, b1, kc); const char* cb = color_in((int)((ce >> 8) & 15), s, b2, kc);
        const char* cc = color_in((int)((ce >> 4) & 15), s, b3, kc); const char* cd = color_in((int)(ce & 15), s, b4, kc);
        int cbias = (int)((ce >> 16) & 3), csub = (int)((ce >> 18) & 1), cclamp = (int)((ce >> 19) & 1), cshift = (int)((ce >> 20) & 3), cdest = (int)((ce >> 22) & 3);
        sb_add("  vec3 ca=%s, cb=%s, cc=%s, cd=%s;\n", ca, cb, cc, cd);
        static const char* cmpc[8] = {   /* mode de comparaison (bias 3) : d + (a > b ? c : 0), sur R8, GR16, BGR24 ou RGB8 par canal (mode = echelle << 1 | operation) */
            "(ia.r>ib.r ? cc : vec3(0.0))", "(ia.r==ib.r ? cc : vec3(0.0))",
            "((ia.r+256*ia.g)>(ib.r+256*ib.g) ? cc : vec3(0.0))", "((ia.r+256*ia.g)==(ib.r+256*ib.g) ? cc : vec3(0.0))",
            "((ia.r+256*ia.g+65536*ia.b)>(ib.r+256*ib.g+65536*ib.b) ? cc : vec3(0.0))", "((ia.r+256*ia.g+65536*ia.b)==(ib.r+256*ib.g+65536*ib.b) ? cc : vec3(0.0))",
            "(vec3(greaterThan(ia,ib))*cc)", "(vec3(equal(ia,ib))*cc)" };
        if (cbias == 3) {
            sb_add("  ivec3 ia=ivec3(floor(ca*255.0+0.5)), ib=ivec3(floor(cb*255.0+0.5));\n");
            sb_add("  vec3 cres=cd + %s;\n", cmpc[(cshift << 1) | csub]);
        } else sb_add("  vec3 cres=(cd %s mix(ca,cb,cc) + vec3(%s))*%s;\n", csub ? "-" : "+", bia[cbias], scl[cshift]);
        sb_add("  cres=%s;\n", cclamp ? "clamp(cres,0.0,1.0)" : "clamp(cres,-1024.0/255.0,1023.0/255.0)");
        char a1[64], a2[64], a3[64], a4[64];
        const char* aa = alpha_in((int)((ae >> 13) & 7), ka, a1); const char* ab = alpha_in((int)((ae >> 10) & 7), ka, a2);
        const char* ac = alpha_in((int)((ae >> 7) & 7), ka, a3); const char* ad = alpha_in((int)((ae >> 4) & 7), ka, a4);
        int abias = (int)((ae >> 16) & 3), asub = (int)((ae >> 18) & 1), aclamp = (int)((ae >> 19) & 1), ashift = (int)((ae >> 20) & 3), adest = (int)((ae >> 22) & 3);
        sb_add("  float aa=%s, ab=%s, ac=%s, ad=%s;\n", aa, ab, ac, ad);
        if (abias == 3) {   /* comparaison alpha : modes 0..5 sur les couleurs des entrees a/b de l'etage, 6/7 sur leur alpha */
            static const char* cmpa[8] = {
                "(ia.r>ib.r ? ac : 0.0)", "(ia.r==ib.r ? ac : 0.0)",
                "((ia.r+256*ia.g)>(ib.r+256*ib.g) ? ac : 0.0)", "((ia.r+256*ia.g)==(ib.r+256*ib.g) ? ac : 0.0)",
                "((ia.r+256*ia.g+65536*ia.b)>(ib.r+256*ib.g+65536*ib.b) ? ac : 0.0)", "((ia.r+256*ia.g+65536*ia.b)==(ib.r+256*ib.g+65536*ib.b) ? ac : 0.0)",
                "(floor(aa*255.0+0.5)>floor(ab*255.0+0.5) ? ac : 0.0)", "(floor(aa*255.0+0.5)==floor(ab*255.0+0.5) ? ac : 0.0)" };
            if (cbias != 3) sb_add("  ivec3 ia=ivec3(floor(ca*255.0+0.5)), ib=ivec3(floor(cb*255.0+0.5));\n");
            sb_add("  float ares=ad + %s;\n", cmpa[(ashift << 1) | asub]);
        } else sb_add("  float ares=(ad %s mix(aa,ab,ac) + (%s))*%s;\n", asub ? "-" : "+", bia[abias], scl[ashift]);
        sb_add("  ares=%s;\n", aclamp ? "clamp(ares,0.0,1.0)" : "clamp(ares,-1024.0/255.0,1023.0/255.0)");
        sb_add("  %s.rgb=cres; %s.a=ares;\n }\n", dest[cdest], dest[adest]);
        (void)cdest;
    }
    if (tev_int) {   /* le matériel sort toujours le résultat du dernier étage, quel que soit son registre de destination, réduit à 8 bits */
        if (nst && last_cdest) sb_add(" prev.rgb=%s.rgb;\n", dest[last_cdest]);
        if (nst && last_adest) sb_add(" prev.a=%s.a;\n", dest[last_adest]);
        sb_add(" prev=prev&255;\n"
               " int iref0=int(floor(u_aref0*255.0+0.5)), iref1=int(floor(u_aref1*255.0+0.5));\n"
               " bool t0=acmpi(u_acomp0,prev.a,iref0), t1=acmpi(u_acomp1,prev.a,iref1); bool ok;\n");
    } else {
        sb_add(" prev=clamp(prev,0.0,1.0);\n"
               " bool t0=acmp(u_acomp0,prev.a,u_aref0), t1=acmp(u_acomp1,prev.a,u_aref1); bool ok;\n");
    }
    sb_add(
           " if(u_alogic==0) ok=t0&&t1; else if(u_alogic==1) ok=t0||t1; else if(u_alogic==2) ok=t0!=t1; else ok=t0==t1;\n"
           " if(!ok) discard;\n");
    {   /* brouillard GX : ze = A / (B_MAG - (Z24 >> B_SHIFT)) (perspective) ou A * Z24 / 2^24 (orthographique) ; ajustement de portee : ze *= K(position horizontale) ; fog = f(ze - C) */
        uint32_t f1 = gx.bp[0xF1]; int ftype = (int)((f1 >> 21) & 7), fproj = (int)((f1 >> 20) & 1), frange = (int)((gx.bp[0xE8] >> 18) & 1);
        if (ftype) {
            sb_add(" {\n  float z24=floor(gl_FragCoord.z*16777215.0+0.5);\n");
            if (fproj) sb_add("  float ze=u_fog.x*z24/16777216.0;\n");
            else sb_add("  float ze=u_fog.x*16777215.0/(u_fog.y-floor(z24/exp2(u_fog.z)));\n");
            if (frange) sb_add("  { float off=abs((gl_FragCoord.x/u_sc-u_fogr.x)/u_fogr.y); float fi=clamp(u_fogr.z>0.5 ? off*9.0 : 9.0-off*9.0,0.0,9.0); int i0=int(fi); float fr=fi-float(i0); int i1=min(i0+1,9);\n"
                               "    float k0=u_fogk[i0/4][i0%%4], k1=u_fogk[i1/4][i1%%4]; ze*=mix(k0,k1,fr); }\n");
            sb_add("  float f=clamp(ze-u_fog.w,0.0,1.0);\n");
            if (ftype == 4) sb_add("  f=1.0-exp2(-8.0*f);\n");
            else if (ftype == 5) sb_add("  f=1.0-exp2(-8.0*f*f);\n");
            else if (ftype == 6) sb_add("  f=exp2(-8.0*(1.0-f));\n");
            else if (ftype == 7) sb_add("  f=1.0-f; f=exp2(-8.0*f*f);\n");
            if (tev_int) sb_add("  int ifog=int(floor(f*256.0+0.5)); prev.rgb=(prev.rgb*(256-ifog)+q8(u_fogcol).rgb*ifog)>>8;\n }\n");
            else sb_add("  prev.rgb=mix(prev.rgb,u_fogcol.rgb,f);\n }\n");
        }
    }
    sb_add(tev_int ? " o_color=vec4(prev)/255.0;\n}\n" : " o_color=prev;\n}\n");
    GLuint vs = compile(GL_VERTEX_SHADER, VS), fs = compile(GL_FRAGMENT_SHADER, sb);
    if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return NULL; }
    p->prog = glCreateProgram();
    if (shc_f) pProgramParameteri(p->prog, 0x8257 /* GL_PROGRAM_BINARY_RETRIEVABLE_HINT */, 1);
    glAttachShader(p->prog, vs); glAttachShader(p->prog, fs); glLinkProgram(p->prog);
    GLint ok = 0; glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p->prog, sizeof log, NULL, log); hle_log("[gl] erreur d'edition de liens : %s\n", log); glDeleteProgram(p->prog); p->prog = 0; glDeleteShader(vs); glDeleteShader(fs); return NULL; }
    glDeleteShader(vs); glDeleteShader(fs);
    shc_store(p);
    prog_setup(p, ph);
    prog_ms += (double)(host_now_us() - t0q_us) * 0.001;
    return p;
}
static void prog_setup(Prog* p, uint32_t ph) {
    p->last_frame = frame_no;
    p->u_konst = glGetUniformLocation(p->prog, "u_konst"); p->u_reg = glGetUniformLocation(p->prog, "u_reg");
    for (int i = 0; i < 8; i++) { char nm[24]; sprintf(nm, "u_flip[%d]", i); p->u_flip[i] = glGetUniformLocation(p->prog, nm); }
    p->u_acomp0 = glGetUniformLocation(p->prog, "u_acomp0");
    p->u_acomp1 = glGetUniformLocation(p->prog, "u_acomp1"); p->u_alogic = glGetUniformLocation(p->prog, "u_alogic");
    p->u_aref0 = glGetUniformLocation(p->prog, "u_aref0"); p->u_aref1 = glGetUniformLocation(p->prog, "u_aref1");
    p->u_tex = glGetUniformLocation(p->prog, "u_tex");
    p->u_fog = glGetUniformLocation(p->prog, "u_fog"); p->u_fogcol = glGetUniformLocation(p->prog, "u_fogcol"); p->u_fogr = glGetUniformLocation(p->prog, "u_fogr");
    p->u_fogk = glGetUniformLocation(p->prog, "u_fogk"); p->u_sc = glGetUniformLocation(p->prog, "u_sc");
    p->u_indm = glGetUniformLocation(p->prog, "u_indm"); p->u_indsc = glGetUniformLocation(p->prog, "u_indsc");
    p->u_ac_set = 0; p->u_konst_set = 0; p->u_reg_set = 0;
    for (int i = 0; i < 8; i++) p->u_flip_val[i] = -1;
    glUseProgram(p->prog);
    GLint units[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    glUniform1iv(p->u_tex, 8, units);
    gl_epoch++;
    { uint32_t h = ph; while (prog_hash[h]) h = (h + 1) & (PROG_HASH - 1); prog_hash[h] = prog_count + 1; }
    prog_count++;
}

/* Registres TEV (couleurs / constantes) : deux banques sélectionnées par le bit 23. */
static float tev_reg[4][4], tev_konst[4][4];
static int sext11(uint32_t v) { return (int)(v << 21) >> 21; }

/* ======================================================================== sommets */

typedef struct { float clip[4]; float c0[4], c1[4]; float t[8][3]; } RV;

static int comp_size(int f) { return f <= 1 ? 1 : f <= 3 ? 2 : 4; }
static float rd_comp(const uint8_t* s, int fmt, int shift) {
    float v;
    switch (fmt) {
    case 0: v = (float)s[0]; break;
    case 1: v = (float)(int8_t)s[0]; break;
    case 2: v = (float)be16(s); break;
    case 3: v = (float)(int16_t)be16(s); break;
    default: return u2f(be32(s));
    }
    return shift ? v / (float)(1u << shift) : v;
}
static void rd_color(const uint8_t* s, int fmt, float* o) {
    uint8_t px[4] = { 0, 0, 0, 255 };
    switch (fmt) {
    case 0: rgb565(be16(s), px); break;
    case 1: px[0] = s[0]; px[1] = s[1]; px[2] = s[2]; break;
    case 2: px[0] = s[0]; px[1] = s[1]; px[2] = s[2]; break;
    case 3: { uint16_t v = be16(s); px[0] = (uint8_t)(((v >> 12) & 15) * 17); px[1] = (uint8_t)(((v >> 8) & 15) * 17); px[2] = (uint8_t)(((v >> 4) & 15) * 17); px[3] = (uint8_t)((v & 15) * 17); } break;
    case 4: { uint32_t v = ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2]; px[0] = (uint8_t)(((v >> 18) & 63) * 255 / 63); px[1] = (uint8_t)(((v >> 12) & 63) * 255 / 63); px[2] = (uint8_t)(((v >> 6) & 63) * 255 / 63); px[3] = (uint8_t)((v & 63) * 255 / 63); } break;
    default: memcpy(px, s, 4); break;
    }
    for (int i = 0; i < 4; i++) o[i] = px[i] / 255.0f;
}

static void tex_fmt(int vat, int t, int* elems, int* fmt, int* frac) {
    uint32_t a = gx.vat_a[vat], b = gx.vat_b[vat], c = gx.vat_c[vat];
    switch (t) {
    case 0: *elems = (a >> 21) & 1; *fmt = (a >> 22) & 7; *frac = (a >> 25) & 31; break;
    case 1: *elems = b & 1; *fmt = (b >> 1) & 7; *frac = (b >> 4) & 31; break;
    case 2: *elems = (b >> 9) & 1; *fmt = (b >> 10) & 7; *frac = (b >> 13) & 31; break;
    case 3: *elems = (b >> 18) & 1; *fmt = (b >> 19) & 7; *frac = (b >> 22) & 31; break;
    case 4: *elems = (b >> 27) & 1; *fmt = (b >> 28) & 7; *frac = c & 31; break;
    case 5: *elems = (c >> 5) & 1; *fmt = (c >> 6) & 7; *frac = (c >> 9) & 31; break;
    case 6: *elems = (c >> 14) & 1; *fmt = (c >> 15) & 7; *frac = (c >> 18) & 31; break;
    default: *elems = (c >> 23) & 1; *fmt = (c >> 24) & 7; *frac = (c >> 27) & 31; break;
    }
}

static const uint8_t* fetch(const uint8_t** pp, int mode, int array, int dsize) {
    if (mode == 1) { const uint8_t* s = *pp; *pp += dsize; return s; }
    uint32_t idx;
    if (mode == 2) { idx = **pp; *pp += 1; } else { idx = be16(*pp); *pp += 2; }
    return PPC_MEM(gx.arr_base[array] + idx * gx.arr_stride[array]);
}

static void unpack_rgba(uint32_t v, float* o) { o[0] = ((v >> 24) & 255) / 255.0f; o[1] = ((v >> 16) & 255) / 255.0f; o[2] = ((v >> 8) & 255) / 255.0f; o[3] = (v & 255) / 255.0f; }
static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float sat(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* Contexte de sommet : tout ce qui ne dépend que de l'état XF (constant pendant un dessin) est décodé une fois par dessin. Les formules sont
 * celles de l'ancienne version (même ordre d'opérations flottantes) : le rendu doit rester identique au bit près. */
typedef struct { float lc[4], cosat[3], dist[3], lpos[3], ldir[3]; } LightP;
typedef struct {
    int matsrc, lighting, ambsrc, diff, attnf, nl;
    float mat[4], amb[4];
    int idx[8];
} LightC;
typedef struct {
    LightP lp[8];
    LightC ch[2][2];                      /* [canal][0 = couleur, 1 = alpha] */
    int same_light[2];                    /* 1 si couleur et alpha partagent exactement les mêmes lumières/modes */
    int nch, ortho, ntex, texproj, emboss, need_vn;   /* need_vn : une lumiere active utilise la normale transformee */
    float A, B, C, D, E, F, kx, ox, ky, oy, zr, fz;
    struct { int proj, inform, type, src, norm, es, el; uint32_t pb; } tg[8];
} VCtx;
static VCtx vc;

static void vctx_light(LightC* L, int chan, int is_alpha, uint8_t* lp_done) {
    uint32_t ctl = gx.xf[(is_alpha ? 0x1010 : 0x100E) + chan];
    unpack_rgba(gx.xf[0x100C + chan], L->mat); unpack_rgba(gx.xf[0x100A + chan], L->amb);
    L->matsrc = ctl & 1; L->lighting = (ctl >> 1) & 1; L->ambsrc = (ctl >> 6) & 1; L->diff = (ctl >> 7) & 3; L->attnf = (ctl >> 9) & 3;
    uint32_t mask = ((ctl >> 2) & 15) | (((ctl >> 11) & 15) << 4);
    L->nl = 0;
    if (!L->lighting) return;
    for (int l = 0; l < 8; l++) {
        if (!(mask & (1u << l))) continue;
        L->idx[L->nl++] = l;
        if (!lp_done[l]) {
            lp_done[l] = 1;
            uint32_t base = 0x600 + (uint32_t)l * 16;
            LightP* P = &vc.lp[l];
            unpack_rgba(gx.xf[base + 3], P->lc);
            for (int i = 0; i < 3; i++) { P->cosat[i] = xff(base + 4 + (uint32_t)i); P->dist[i] = xff(base + 7 + (uint32_t)i); P->lpos[i] = xff(base + 10 + (uint32_t)i); P->ldir[i] = xff(base + 13 + (uint32_t)i); }
        }
    }
}

/* Décalage du ciseau (BP 0x59, GXSetScissorBoxOffset) : en unités de 2 pixels, il déplace dans l'EFB tout ce qui est dessiné (viewport et
 * ciseau), comme dans Dolphin. Le SDK y écrit (décalage + 342) / 2 : la valeur par défaut correspond aux 342 fixes utilisés auparavant.
 * Le jeu s'en sert pour dessiner les portraits des dresseurs (cartes de combat) dans un coin de l'EFB avant de les copier en texture :
 * ignoré, le dresseur était dessiné ailleurs et la copie ne montrait que ses jambes sur fond noir. */
static inline int sco_x(void) { uint32_t v = gx.bp[0x59]; return v ? (int)(v & 0x3FF) * 2 : 342; }
static inline int sco_y(void) { uint32_t v = gx.bp[0x59]; return v ? (int)((v >> 10) & 0x3FF) * 2 : 342; }
static void vctx_setup(void) {
    static uint32_t seen_ver = 0xFFFFFFFFu, seen_sco = 0xFFFFFFFFu;
    if (seen_ver == gx.xf_ver && seen_sco == gx.bp[0x59]) return;   /* aucun registre XF >= 0x600 ni le décalage du ciseau n'ont changé depuis le dessin précédent */
    seen_ver = gx.xf_ver; seen_sco = gx.bp[0x59];
    uint8_t lp_done[8] = { 0 };
    vc.nch = (int)(gx.xf[0x1009] & 3);
    for (int ch = 0; ch < 2; ch++) {
        for (int k = 0; k < 2; k++) vctx_light(&vc.ch[ch][k], ch, k, lp_done);
        const LightC* Lc = &vc.ch[ch][0]; const LightC* La = &vc.ch[ch][1];
        vc.same_light[ch] = (Lc->lighting == La->lighting && Lc->nl == La->nl && Lc->attnf == La->attnf && Lc->diff == La->diff
                             && !memcmp(Lc->idx, La->idx, sizeof(int) * (size_t)Lc->nl));
    }
    vc.need_vn = 0;
    for (int ch = 0; ch < vc.nch && ch < 2; ch++) for (int k = 0; k < 2; k++) if (vc.ch[ch][k].lighting && vc.ch[ch][k].nl) vc.need_vn = 1;
    vc.A = xff(0x1020); vc.B = xff(0x1021); vc.C = xff(0x1022); vc.D = xff(0x1023); vc.E = xff(0x1024); vc.F = xff(0x1025);
    vc.ortho = gx.xf[0x1026] & 1;
    float wd = xff(0x101A), ht = xff(0x101B), xo = xff(0x101D), yo = xff(0x101E);
    vc.zr = xff(0x101C); vc.fz = xff(0x101F);
    vc.kx = 2.0f * wd / EFB_W; vc.ox = 2.0f * (xo - (float)sco_x()) / EFB_W - 1.0f;
    vc.ky = 2.0f * ht / EFB_H; vc.oy = 2.0f * (yo - (float)sco_y()) / EFB_H - 1.0f;
    vc.ntex = (int)(gx.xf[0x103F] & 15); if (vc.ntex > 8) vc.ntex = 8;
    vc.emboss = 0;
    vc.texproj = gx.xf[0x1012] & 1;
    for (int i = 0; i < vc.ntex; i++) {
        uint32_t info = gx.xf[0x1040 + i];
        vc.tg[i].proj = (info >> 1) & 1; vc.tg[i].inform = (info >> 2) & 1;   /* bit 1 : projection (STQ, matrice 3x4) ; bit 2 : forme d'entree ABC1 (a, b, c, 1) ; bits 12-14 / 15-17 : source et lumiere du mode emboss */ vc.tg[i].type = (info >> 4) & 7; vc.tg[i].src = (info >> 7) & 31;
        vc.tg[i].es = (int)((info >> 12) & 7); vc.tg[i].el = (int)((info >> 15) & 7);
        if (vc.tg[i].type == 1) vc.emboss = 1;
        uint32_t pi = gx.xf[0x1050 + i];
        vc.tg[i].pb = 0x500 + (pi & 0x3F) * 4; vc.tg[i].norm = (pi >> 8) & 1;
    }
}

static inline void light_eval(const LightC* __restrict__ L, const float* __restrict__ vtx, const float* __restrict__ vp, const float* __restrict__ vn, float* __restrict__ out) {
    float m[4];
    if (L->matsrc) { m[0] = vtx[0]; m[1] = vtx[1]; m[2] = vtx[2]; m[3] = vtx[3]; }
    else { m[0] = L->mat[0]; m[1] = L->mat[1]; m[2] = L->mat[2]; m[3] = L->mat[3]; }
    if (!L->lighting) { out[0] = m[0]; out[1] = m[1]; out[2] = m[2]; out[3] = m[3]; return; }
    float lit[4];
    if (L->ambsrc) { lit[0] = vtx[0]; lit[1] = vtx[1]; lit[2] = vtx[2]; lit[3] = vtx[3]; }
    else { lit[0] = L->amb[0]; lit[1] = L->amb[1]; lit[2] = L->amb[2]; lit[3] = L->amb[3]; }
    int attnf = L->attnf, diff = L->diff, nl = L->nl;
    for (int k = 0; k < nl; k++) {
        const LightP* __restrict__ P = &vc.lp[L->idx[k]];
        float attn = 1.0f, dd = 1.0f;
        if (attnf == 1) {                 /* spéculaire : direction = P->ldir, pas besoin de sqrtf(lpos - vp) */
            float nd = dot3(vn, P->ldir);
            float t0 = nd > 0.0f ? nd : 0.0f;
            float c = P->cosat[0] + P->cosat[1] * t0 + P->cosat[2] * t0 * t0, d = P->dist[0] + P->dist[1] * t0 + P->dist[2] * t0 * t0;
            attn = d != 0.0f ? c / d : 0.0f;
            if (diff != 0) { dd = (diff == 2 && nd < 0.0f) ? 0.0f : nd; }
        } else if (attnf == 3 || diff != 0) {
            float ld[3] = { P->lpos[0] - vp[0], P->lpos[1] - vp[1], P->lpos[2] - vp[2] };
            float d2 = dot3(ld, ld), dl = sqrtf(d2); if (dl > 0.0f) { ld[0] /= dl; ld[1] /= dl; ld[2] /= dl; }
            if (attnf == 3) {             /* spot */
                float t0 = dot3(ld, P->ldir); if (t0 < 0.0f) t0 = 0.0f;
                float c = P->cosat[0] + P->cosat[1] * t0 + P->cosat[2] * t0 * t0; if (c < 0.0f) c = 0.0f;
                float d = P->dist[0] + P->dist[1] * dl + P->dist[2] * d2;
                attn = d != 0.0f ? c / d : 0.0f;
            }
            if (diff != 0) { dd = dot3(vn, ld); if (diff == 2 && dd < 0.0f) dd = 0.0f; }
        }
        for (int i = 0; i < 4; i++) lit[i] += P->lc[i] * dd * attn;
    }
    for (int i = 0; i < 4; i++) out[i] = m[i] * sat(lit[i]);
}

/* Couleur (rgb de Lc) et alpha (a de La) d'un canal en une passe quand les deux contrôles utilisent les mêmes lumières et modes : les
 * termes par lumière (direction, atténuation, diffus) ne sont calculés qu'une fois ; chaque composante suit exactement les opérations de
 * light_eval (résultat identique au bit près). Sinon, deux appels comme avant. */
static inline void light_eval_ca(int ch, const LightC* __restrict__ Lc, const LightC* __restrict__ La, const float* __restrict__ vtx, const float* __restrict__ vp, const float* __restrict__ vn, float* __restrict__ out) {
    if (!vc.same_light[ch]) {
        float al[4]; light_eval(Lc, vtx, vp, vn, out);
        if (!La->lighting) out[3] = La->matsrc ? vtx[3] : La->mat[3];   /* alpha non éclairé : la matière seule (même valeur que light_eval) */
        else { light_eval(La, vtx, vp, vn, al); out[3] = al[3]; }
        return;
    }
    float m[4];
    if (Lc->matsrc) { m[0] = vtx[0]; m[1] = vtx[1]; m[2] = vtx[2]; } else { m[0] = Lc->mat[0]; m[1] = Lc->mat[1]; m[2] = Lc->mat[2]; }
    m[3] = La->matsrc ? vtx[3] : La->mat[3];
    if (!Lc->lighting) { out[0] = m[0]; out[1] = m[1]; out[2] = m[2]; out[3] = m[3]; return; }
    float lit[4];
    if (Lc->ambsrc) { lit[0] = vtx[0]; lit[1] = vtx[1]; lit[2] = vtx[2]; } else { lit[0] = Lc->amb[0]; lit[1] = Lc->amb[1]; lit[2] = Lc->amb[2]; }
    lit[3] = La->ambsrc ? vtx[3] : La->amb[3];
    int attnf = Lc->attnf, diff = Lc->diff, nl = Lc->nl;
    for (int k = 0; k < nl; k++) {
        const LightP* __restrict__ P = &vc.lp[Lc->idx[k]];
        float attn = 1.0f, dd = 1.0f;
        if (attnf == 1) {
            float nd = dot3(vn, P->ldir);
            float t0 = nd > 0.0f ? nd : 0.0f;
            float c = P->cosat[0] + P->cosat[1] * t0 + P->cosat[2] * t0 * t0, d = P->dist[0] + P->dist[1] * t0 + P->dist[2] * t0 * t0;
            attn = d != 0.0f ? c / d : 0.0f;
            if (diff != 0) { dd = (diff == 2 && nd < 0.0f) ? 0.0f : nd; }
        } else if (attnf == 3 || diff != 0) {
            float ld[3] = { P->lpos[0] - vp[0], P->lpos[1] - vp[1], P->lpos[2] - vp[2] };
            float d2 = dot3(ld, ld), dl = sqrtf(d2); if (dl > 0.0f) { ld[0] /= dl; ld[1] /= dl; ld[2] /= dl; }
            if (attnf == 3) {
                float t0 = dot3(ld, P->ldir); if (t0 < 0.0f) t0 = 0.0f;
                float c = P->cosat[0] + P->cosat[1] * t0 + P->cosat[2] * t0 * t0; if (c < 0.0f) c = 0.0f;
                float d = P->dist[0] + P->dist[1] * dl + P->dist[2] * d2;
                attn = d != 0.0f ? c / d : 0.0f;
            }
            if (diff != 0) { dd = dot3(vn, ld); if (diff == 2 && dd < 0.0f) dd = 0.0f; }
        }
        for (int i = 0; i < 4; i++) lit[i] += P->lc[i] * dd * attn;
    }
    for (int i = 0; i < 4; i++) out[i] = m[i] * sat(lit[i]);
}

static void build_vertex_ref(const uint8_t** pp, int vat, RV* rv, int* pmidx_out) {
    uint32_t lo = gx.vcd_lo, hi = gx.vcd_hi, a = gx.vat_a[vat];
    int pmi = (int)(gx.mat_a & 0x3F);
    int tmi[8];
    for (int t = 0; t < 4; t++) tmi[t] = (int)((gx.mat_a >> (6 + 6 * t)) & 0x3F);
    for (int t = 4; t < 8; t++) tmi[t] = (int)((gx.mat_b >> (6 * (t - 4))) & 0x3F);
    const uint8_t* p = *pp;
    if (lo & 1) pmi = *p++;
    for (int t = 0; t < 8; t++) if ((lo >> (1 + t)) & 1) tmi[t] = *p++;
    float pos[3] = { 0, 0, 0 }, nrm[3] = { 0, 0, 1 }, c0v[4] = { 1, 1, 1, 1 }, c1v[4] = { 1, 1, 1, 1 }, tcs[8][2] = { { 0 } };
    int pm = (lo >> 9) & 3, nm = (lo >> 11) & 3, cm0 = (lo >> 13) & 3, cm1 = (lo >> 15) & 3;
    if (pm) {
        int n = (a & 1) ? 3 : 2, f = (a >> 1) & 7, sh = (a >> 4) & 31;
        const uint8_t* s = fetch(&p, pm, 0, n * comp_size(f));
        for (int i = 0; i < n; i++) pos[i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    if (nm) {
        int n9 = (a >> 9) & 1, f = (a >> 10) & 7, sh = f == 1 ? 6 : f == 3 ? 14 : 0;
        int n = n9 ? 9 : 3;
        const uint8_t* s;
        if (nm == 1) { s = p; p += n * comp_size(f); }
        else { s = fetch(&p, nm, 1, 0); if (n9 && ((a >> 31) & 1)) { fetch(&p, nm, 1, 0); fetch(&p, nm, 1, 0); } }
        for (int i = 0; i < 3; i++) nrm[i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    if (cm0) { const uint8_t* s = fetch(&p, cm0, 2, 0); int f = (a >> 14) & 7; if (cm0 == 1) { s = p; p += (f == 0 || f == 3) ? 2 : (f == 1 || f == 4) ? 3 : 4; } rd_color(s, f, c0v); }
    if (cm1) { const uint8_t* s = fetch(&p, cm1, 3, 0); int f = (a >> 18) & 7; if (cm1 == 1) { s = p; p += (f == 0 || f == 3) ? 2 : (f == 1 || f == 4) ? 3 : 4; } rd_color(s, f, c1v); }
    for (int t = 0; t < 8; t++) {
        int mode = (hi >> (2 * t)) & 3;
        if (!mode) continue;
        int e, f, sh; tex_fmt(vat, t, &e, &f, &sh);
        int n = e ? 2 : 1;
        const uint8_t* s = fetch(&p, mode, 4 + t, n * comp_size(f));
        for (int i = 0; i < n; i++) tcs[t][i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    *pp = p;
    *pmidx_out = pmi;

    /* matrice de position (3x4) et de normale (3x3) */
    uint32_t pa = (uint32_t)pmi * 4, na = 0x400 + (uint32_t)pmi * 3;
    float vp[3], vn[3];
    for (int r = 0; r < 3; r++) vp[r] = xff(pa + (uint32_t)r * 4) * pos[0] + xff(pa + (uint32_t)r * 4 + 1) * pos[1] + xff(pa + (uint32_t)r * 4 + 2) * pos[2] + xff(pa + (uint32_t)r * 4 + 3);
    for (int r = 0; r < 3; r++) vn[r] = xff(na + (uint32_t)r * 3) * nrm[0] + xff(na + (uint32_t)r * 3 + 1) * nrm[1] + xff(na + (uint32_t)r * 3 + 2) * nrm[2];
    float nl = sqrtf(dot3(vn, vn)); if (nl > 0) { vn[0] /= nl; vn[1] /= nl; vn[2] /= nl; }

    /* projection */
    float cx, cy, cz, cw;
    if (vc.ortho) { cx = vc.A * vp[0] + vc.B; cy = vc.C * vp[1] + vc.D; cz = vc.E * vp[2] + vc.F; cw = 1; }
    else { cx = vc.A * vp[0] + vc.B * vp[2]; cy = vc.C * vp[1] + vc.D * vp[2]; cz = vc.E * vp[2] + vc.F; cw = -vp[2]; }
    rv->clip[0] = vc.kx * cx + vc.ox * cw;
    rv->clip[1] = -vc.ky * cy - vc.oy * cw;
    rv->clip[2] = 2.0f * (vc.zr * cz + vc.fz * cw) / 16777215.0f - cw;
    rv->clip[3] = cw;

    /* canaux de couleur */
    float col[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    for (int ch = 0; ch < vc.nch && ch < 2; ch++) {
        float rgb[4], al[4];
        light_eval(&vc.ch[ch][0], ch ? c1v : c0v, vp, vn, rgb);
        light_eval(&vc.ch[ch][1], ch ? c1v : c0v, vp, vn, al);
        col[ch][0] = rgb[0]; col[ch][1] = rgb[1]; col[ch][2] = rgb[2]; col[ch][3] = al[3];
    }
    memcpy(rv->c0, col[0], 16); memcpy(rv->c1, col[1], 16);

    /* génération de coordonnées de texture */
    for (int i = 0; i < 8; i++) { rv->t[i][0] = 0; rv->t[i][1] = 0; rv->t[i][2] = 1; }
    for (int i = 0; i < vc.ntex; i++) {
        int proj = vc.tg[i].proj, inform = vc.tg[i].inform, type = vc.tg[i].type, src = vc.tg[i].src;
        float in[4] = { 0, 0, 0, 1 };
        if (src == 0) { in[0] = pos[0]; in[1] = pos[1]; in[2] = pos[2]; }
        else if (src == 1) { in[0] = nrm[0]; in[1] = nrm[1]; in[2] = nrm[2]; }
        else if (src == 2) { in[0] = col[0][0]; in[1] = col[0][1]; in[2] = 1; }
        else if (src >= 5 && src <= 12) { in[0] = tcs[src - 5][0]; in[1] = tcs[src - 5][1]; in[2] = inform ? 0 : 1; }
        float s, t, q;
        if (type == 0) {
            uint32_t m = (uint32_t)tmi[i] * 4;
            s = xff(m) * in[0] + xff(m + 1) * in[1] + xff(m + 2) * in[2] + xff(m + 3) * in[3];
            t = xff(m + 4) * in[0] + xff(m + 5) * in[1] + xff(m + 6) * in[2] + xff(m + 7) * in[3];
            q = proj ? xff(m + 8) * in[0] + xff(m + 9) * in[1] + xff(m + 10) * in[2] + xff(m + 11) * in[3] : 1.0f;
        } else { s = col[type == 3][0]; t = col[type == 3][1]; q = 1; }
        if (vc.texproj) {
            uint32_t pb = vc.tg[i].pb;
            float s2 = xff(pb) * s + xff(pb + 1) * t + xff(pb + 2) * q + xff(pb + 3);
            float t2 = xff(pb + 4) * s + xff(pb + 5) * t + xff(pb + 6) * q + xff(pb + 7);
            float q2 = xff(pb + 8) * s + xff(pb + 9) * t + xff(pb + 10) * q + xff(pb + 11);
            if (vc.tg[i].norm) { float n = sqrtf(s2 * s2 + t2 * t2 + q2 * q2); if (n > 0) { s2 /= n; t2 /= n; q2 /= n; } }
            s = s2; t = t2; q = q2;
        }
        rv->t[i][0] = s; rv->t[i][1] = t; rv->t[i][2] = q == 0 ? 1.0f : q;
    }
}

/* ---- version rapide : le format de sommet (VCD/VAT) est décodé une fois par dessin ; matrices de position/normale lues une fois ; divisions
 * par une puissance de deux remplacées par la multiplication par l'inverse (exacte) ; couleurs 8 bits par table. Mêmes opérations flottantes
 * dans le même ordre que build_vertex_ref : résultat identique au bit près (contrôlable avec -DPBR_VERTCHECK). */
typedef struct {
    uint32_t lo, hi;
    int pmi_def, tmi_def[8], pmi_byte, tmi_byte[8], any_tmi_byte;
    int pm, nm, cm0, cm1;
    int pn, pf, ps, p_bytes; float psc;
    int nf, ns, nsz, nfetch; float nsc;
    int cf0, cf1, c0_sz, c1_sz;
    int tmode[8], tn[8], tf[8], tsz[8], tbytes[8], n9; float tsc[8];
    int tactive[8], ntactive;
} VLayout;
static float lut255[256];
static int lut_ready;
static float scale_inv(int sh) { return sh ? 1.0f / (float)(1u << sh) : 1.0f; }
static inline __attribute__((always_inline)) const uint8_t* fetch_fast(const uint8_t** pp, int mode, const uint8_t* base, uint32_t stride, int dsize) {
    const uint8_t* p = *pp;
    if (mode == 1) { *pp = p + dsize; return p; }
    uint32_t idx;
    if (mode == 2) { idx = *p; *pp = p + 1; } else { idx = be16(p); *pp = p + 2; }
    return base + (size_t)idx * stride;
}
static inline __attribute__((always_inline)) float rdc(const uint8_t* s, int fmt, float sc) {
    switch (fmt) {
    case 0: return (float)s[0] * sc;
    case 1: return (float)(int8_t)s[0] * sc;
    case 2: return (float)be16(s) * sc;
    case 3: return (float)(int16_t)be16(s) * sc;
    default: return u2f(be32(s));
    }
}
static inline void rdcol(const uint8_t* s, int fmt, float* o) {
    uint8_t px[4] = { 0, 0, 0, 255 };
    switch (fmt) {
    case 0: rgb565(be16(s), px); break;
    case 1: case 2: px[0] = s[0]; px[1] = s[1]; px[2] = s[2]; break;
    case 3: { uint16_t v = be16(s); px[0] = (uint8_t)(((v >> 12) & 15) * 17); px[1] = (uint8_t)(((v >> 8) & 15) * 17); px[2] = (uint8_t)(((v >> 4) & 15) * 17); px[3] = (uint8_t)((v & 15) * 17); } break;
    case 4: { uint32_t v = ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2]; px[0] = (uint8_t)(((v >> 18) & 63) * 255 / 63); px[1] = (uint8_t)(((v >> 12) & 63) * 255 / 63); px[2] = (uint8_t)(((v >> 6) & 63) * 255 / 63); px[3] = (uint8_t)((v & 63) * 255 / 63); } break;
    default: memcpy(px, s, 4); break;
    }
    o[0] = lut255[px[0]]; o[1] = lut255[px[1]]; o[2] = lut255[px[2]]; o[3] = lut255[px[3]];
}
static int coldsz(int f) { return (f == 0 || f == 3) ? 2 : (f == 1 || f == 4) ? 3 : 4; }
static void vlayout_setup(VLayout* L, int vat) {
    if (!lut_ready) { lut_ready = 1; for (int i = 0; i < 256; i++) lut255[i] = i / 255.0f; }
    uint32_t lo = gx.vcd_lo, hi = gx.vcd_hi, a = gx.vat_a[vat];
    L->lo = lo; L->hi = hi;
    L->pmi_def = (int)(gx.mat_a & 0x3F);
    for (int t = 0; t < 4; t++) L->tmi_def[t] = (int)((gx.mat_a >> (6 + 6 * t)) & 0x3F);
    for (int t = 4; t < 8; t++) L->tmi_def[t] = (int)((gx.mat_b >> (6 * (t - 4))) & 0x3F);
    L->pmi_byte = lo & 1;
    L->any_tmi_byte = (int)((lo >> 1) & 0xFFu);
    for (int t = 0; t < 8; t++) L->tmi_byte[t] = (lo >> (1 + t)) & 1;
    L->pm = (lo >> 9) & 3; L->nm = (lo >> 11) & 3; L->cm0 = (lo >> 13) & 3; L->cm1 = (lo >> 15) & 3;
    L->pn = (a & 1) ? 3 : 2; L->pf = (a >> 1) & 7; L->ps = comp_size(L->pf); L->p_bytes = L->pn * L->ps; L->psc = scale_inv((a >> 4) & 31);
    int n9 = (a >> 9) & 1; L->nf = (a >> 10) & 7; L->ns = comp_size(L->nf);
    L->n9 = n9; L->nsz = (n9 ? 9 : 3) * L->ns; L->nfetch = (n9 && ((a >> 31) & 1)) ? 3 : 1;
    L->nsc = scale_inv(L->nf == 1 ? 6 : L->nf == 3 ? 14 : 0);
    L->cf0 = (a >> 14) & 7; L->cf1 = (a >> 18) & 7;
    L->c0_sz = coldsz(L->cf0); L->c1_sz = coldsz(L->cf1);
    L->ntactive = 0;
    for (int t = 0; t < 8; t++) {
        L->tmode[t] = (hi >> (2 * t)) & 3;
        if (!L->tmode[t]) continue;
        int e, f, sh; tex_fmt(vat, t, &e, &f, &sh);
        L->tn[t] = e ? 2 : 1; L->tf[t] = f; L->tsz[t] = comp_size(f); L->tbytes[t] = L->tn[t] * L->tsz[t]; L->tsc[t] = scale_inv(sh);
        L->tactive[L->ntactive++] = t;
    }
}

static void build_vertices(const uint8_t** pp, const VLayout* __restrict__ L, RV* __restrict__ out_rv, float* __restrict__ out_packed, size_t out_stride_f, int count) {
    /* Tableaux d'attributs hissés une fois par dessin (uniquement les tableaux utilisés). */
    const uint8_t* arr_ptr[12]; uint32_t arr_str[12];
    if (L->pm > 1) { arr_ptr[0] = ppc_mem + gx.arr_base[0]; arr_str[0] = gx.arr_stride[0]; } else { arr_ptr[0] = NULL; arr_str[0] = 0; }
    if (L->nm > 1) { arr_ptr[1] = ppc_mem + gx.arr_base[1]; arr_str[1] = gx.arr_stride[1]; } else { arr_ptr[1] = NULL; arr_str[1] = 0; }
    if (L->cm0 > 1) { arr_ptr[2] = ppc_mem + gx.arr_base[2]; arr_str[2] = gx.arr_stride[2]; } else { arr_ptr[2] = NULL; arr_str[2] = 0; }
    if (L->cm1 > 1) { arr_ptr[3] = ppc_mem + gx.arr_base[3]; arr_str[3] = gx.arr_stride[3]; } else { arr_ptr[3] = NULL; arr_str[3] = 0; }
    for (int ti = 0; ti < L->ntactive; ti++) {
        int t = L->tactive[ti];
        if (L->tmode[t] > 1) { arr_ptr[4 + t] = ppc_mem + gx.arr_base[4 + t]; arr_str[4 + t] = gx.arr_stride[4 + t]; }
        else { arr_ptr[4 + t] = NULL; arr_str[4 + t] = 0; }
    }
    int cached_pmi = -1; float pm[12], nmx[9];
    int tm_idx[8] = { -1, -1, -1, -1, -1, -1, -1, -1 }; float tm[8][12];   /* matrices de texgen chargées une fois par changement d'indice */
    float ptm[8][12];   /* matrices de post-transformation : constantes pendant le dessin */
    if (vc.texproj) for (int i = 0; i < vc.ntex; i++) for (int k = 0; k < 12; k++) ptm[i][k] = xff(vc.tg[i].pb + (uint32_t)k);
    /* Canaux de couleur réellement lus : un étage TEV qui les sélectionne (chan 0/1) ou une génération de coordonnées à partir des couleurs.
     * Sinon l'éclairage du canal est sauté (valeur jamais lue par le shader : image identique). */
    int use_c[2] = { 0, 0 };
    { int nst = (int)((gx.bp[0x00] >> 10) & 15) + 1;
      for (int st = 0; st < nst; st++) { uint32_t tr = gx.bp[0x28 + st / 2]; int ch = (int)((tr >> ((st & 1) ? 19 : 7)) & 7); if (ch < 2) use_c[ch] = 1; }
      for (int i = 0; i < vc.ntex; i++) { if (vc.tg[i].src == 2 || vc.tg[i].type == 2) use_c[0] = 1; if (vc.tg[i].type == 3) use_c[1] = 1; }
      if (PBR_ENVF("PBR_ALLCOLORS")) use_c[0] = use_c[1] = 1; }
    int need_vn = 0;   /* normale transformée : seulement pour un canal lu dont une lumière est active */
    for (int ch = 0; ch < vc.nch && ch < 2; ch++) if (use_c[ch]) for (int k = 0; k < 2; k++) if (vc.ch[ch][k].lighting && vc.ch[ch][k].nl) need_vn = 1;
    int need_nmx = need_vn || vc.emboss;
    int need_raw_nrm = 0;
    for (int i = 0; i < vc.ntex; i++) if (vc.tg[i].src == 1) { need_raw_nrm = 1; break; }
    int need_nrm = need_vn || vc.emboss || need_raw_nrm;
    /* Pré-classification des canaux de couleur (constant / couleur sommet / éclairé) hors de la boucle par sommet. */
    int c_mode[2] = { 0, 0 }, need_cv[2] = { 0, 0 };
    float c_const[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    for (int ch = 0; ch < 2; ch++) {
        if (vc.nch <= ch || !use_c[ch]) { c_mode[ch] = 0; continue; }
        const LightC* Lc = &vc.ch[ch][0]; const LightC* La = &vc.ch[ch][1];
        need_cv[ch] = Lc->matsrc || La->matsrc || (Lc->lighting && Lc->ambsrc) || (La->lighting && La->ambsrc);
        if (!Lc->lighting && !La->lighting) {
            if (!Lc->matsrc && !La->matsrc) {
                c_mode[ch] = 1;
                c_const[ch][0] = Lc->mat[0]; c_const[ch][1] = Lc->mat[1]; c_const[ch][2] = Lc->mat[2]; c_const[ch][3] = La->mat[3];
            } else if (Lc->matsrc && La->matsrc) {
                c_mode[ch] = 2;
            } else {
                c_mode[ch] = 3;
            }
        } else {
            c_mode[ch] = 4;
        }
    }
    /* Matrices constantes pour tout le dessin hissées hors de la boucle par sommet. */
    if (!L->pmi_byte) {
        cached_pmi = L->pmi_def;
        uint32_t pa = (uint32_t)cached_pmi * 4;
        for (int k = 0; k < 12; k++) pm[k] = xff(pa + (uint32_t)k);
        if (need_nmx) { uint32_t na = 0x400 + (uint32_t)cached_pmi * 3; for (int k = 0; k < 9; k++) nmx[k] = xff(na + (uint32_t)k); }
    }
    int tg_simple = !L->any_tmi_byte && !vc.texproj;
    uint8_t tg_ident[8] = { 0 };
    for (int i = 0; i < vc.ntex; i++) {
        if (vc.tg[i].type == 0 && !L->tmi_byte[i]) {
            tm_idx[i] = L->tmi_def[i];
            uint32_t m = (uint32_t)tm_idx[i] * 4;
            for (int k = 0; k < 12; k++) tm[i][k] = xff(m + (uint32_t)k);
            if (!vc.tg[i].proj && tm[i][0] == 1.0f && tm[i][1] == 0.0f && tm[i][2] == 0.0f && tm[i][3] == 0.0f
                && tm[i][4] == 0.0f && tm[i][5] == 1.0f && tm[i][6] == 0.0f && tm[i][7] == 0.0f)
                tg_ident[i] = 1;
        }
        if (vc.tg[i].type != 0 || vc.tg[i].proj || vc.tg[i].src < 5 || vc.tg[i].src > 12) tg_simple = 0;
    }
    const uint8_t* p = *pp;
    const int ntex = vc.ntex, ntact = L->ntactive, any_tmi = L->any_tmi_byte;
    const int pmi_byte = L->pmi_byte, pmi_def = L->pmi_def;
    const int pm_mode = L->pm, nm_mode = L->nm, cm0_mode = L->cm0, cm1_mode = L->cm1;
    const int pn = L->pn, pf = L->pf, ps = L->ps, p_bytes = L->p_bytes; const float psc = L->psc;
    const int nf = L->nf, n9 = L->n9, ns = L->ns, nsz = L->nsz, nfetch = L->nfetch; const float nsc = L->nsc;
    const int cf0 = L->cf0, cf1 = L->cf1, c0_sz = L->c0_sz, c1_sz = L->c1_sz;
    const int vc_ortho = vc.ortho, vc_emboss = vc.emboss, vc_texproj = vc.texproj;
    const float vc_A = vc.A, vc_B = vc.B, vc_C = vc.C, vc_D = vc.D, vc_E = vc.E, vc_F = vc.F;
    const float vc_kx = vc.kx, vc_ox = vc.ox, vc_ky = vc.ky, vc_oy = vc.oy, vc_zr = vc.zr, vc_fz = vc.fz;
    const int cm0_sel = c_mode[0], cm1_sel = c_mode[1], need_cv0 = need_cv[0], need_cv1 = need_cv[1];
    const int nrm_skip = nm_mode == 1 ? nsz : (nm_mode == 2 ? nfetch : 2 * nfetch);
    const int c0_skip = cm0_mode == 1 ? c0_sz : (cm0_mode == 2 ? 1 : 2);
    const int c1_skip = cm1_mode == 1 ? c1_sz : (cm1_mode == 2 ? 1 : 2);
    for (int vi = 0; vi < count; vi++) {
        float* __restrict__ dst_clip = out_packed ? (out_packed + (size_t)vi * out_stride_f) : out_rv[vi].clip;
        float* __restrict__ dst_c0 = dst_clip + 4;
        float* __restrict__ dst_c1 = dst_clip + 8;
        float* __restrict__ dst_t = dst_clip + 12;
        int pmi = pmi_byte ? *p++ : pmi_def;
        int tmi[8];
        if (any_tmi) {
            for (int t = 0; t < 8; t++) tmi[t] = L->tmi_byte[t] ? *p++ : L->tmi_def[t];
        }
        float pos[3] = { 0, 0, 0 }, nrm[3] = { 0, 0, 1 }, c0v[4] = { 1, 1, 1, 1 }, c1v[4] = { 1, 1, 1, 1 }, tcs[8][2];
        if (pm_mode) {
            const uint8_t* s = fetch_fast(&p, pm_mode, arr_ptr[0], arr_str[0], p_bytes);
            if (pf == 4) {
                pos[0] = u2f(be32(s)); pos[1] = u2f(be32(s + 4));
                if (pn == 3) pos[2] = u2f(be32(s + 8));
            } else if (pf == 3) {
                pos[0] = (float)(int16_t)be16(s) * psc; pos[1] = (float)(int16_t)be16(s + 2) * psc;
                if (pn == 3) pos[2] = (float)(int16_t)be16(s + 4) * psc;
            } else {
                for (int i = 0; i < pn; i++) pos[i] = rdc(s + i * ps, pf, psc);
            }
        }
        float nb1[3] = { 0, 0, 0 }, nb2[3] = { 0, 0, 0 };   /* binormale et tangente (normales a 9 composantes, utilisees par le mode emboss) */
        if (nm_mode) {
            if (!need_nrm) {
                p += nrm_skip;
            } else {
                const uint8_t* s; const uint8_t* s1 = NULL; const uint8_t* s2 = NULL;
                if (nm_mode == 1) { s = p; p += nsz; if (n9) { s1 = s + 3 * ns; s2 = s + 6 * ns; } }
                else {
                    s = fetch_fast(&p, nm_mode, arr_ptr[1], arr_str[1], 0);
                    if (nfetch == 3) { s1 = fetch_fast(&p, nm_mode, arr_ptr[1], arr_str[1], 0); s2 = fetch_fast(&p, nm_mode, arr_ptr[1], arr_str[1], 0); }
                    else if (n9) { s1 = s + 3 * ns; s2 = s + 6 * ns; }
                }
                if (nf == 3) {
                    nrm[0] = (float)(int16_t)be16(s) * nsc; nrm[1] = (float)(int16_t)be16(s + 2) * nsc; nrm[2] = (float)(int16_t)be16(s + 4) * nsc;
                } else if (nf == 1) {
                    nrm[0] = (float)(int8_t)s[0] * nsc; nrm[1] = (float)(int8_t)s[1] * nsc; nrm[2] = (float)(int8_t)s[2] * nsc;
                } else {
                    for (int i = 0; i < 3; i++) nrm[i] = rdc(s + i * ns, nf, nsc);
                }
                if (vc_emboss && s1) for (int i = 0; i < 3; i++) { nb1[i] = rdc(s1 + i * ns, nf, nsc); nb2[i] = rdc(s2 + i * ns, nf, nsc); }
            }
        }
        if (cm0_mode) { if (need_cv0) { const uint8_t* s = fetch_fast(&p, cm0_mode, arr_ptr[2], arr_str[2], c0_sz); rdcol(s, cf0, c0v); } else p += c0_skip; }
        if (cm1_mode) { if (need_cv1) { const uint8_t* s = fetch_fast(&p, cm1_mode, arr_ptr[3], arr_str[3], c1_sz); rdcol(s, cf1, c1v); } else p += c1_skip; }
        for (int ti = 0; ti < ntact; ti++) {
            int t = L->tactive[ti];
            const uint8_t* s = fetch_fast(&p, L->tmode[t], arr_ptr[4 + t], arr_str[4 + t], L->tbytes[t]);
            int n = L->tn[t], tf = L->tf[t], tsz = L->tsz[t]; float tsc = L->tsc[t];
            if (tf == 3) {
                tcs[t][0] = (float)(int16_t)be16(s) * tsc;
                tcs[t][1] = n == 2 ? (float)(int16_t)be16(s + 2) * tsc : 0.0f;
            } else if (tf == 4) {
                tcs[t][0] = u2f(be32(s));
                tcs[t][1] = n == 2 ? u2f(be32(s + 4)) : 0.0f;
            } else {
                tcs[t][0] = rdc(s, tf, tsc);
                tcs[t][1] = n == 2 ? rdc(s + tsz, tf, tsc) : 0.0f;
            }
        }
        if (pmi != cached_pmi) {
            cached_pmi = pmi;
            uint32_t pa = (uint32_t)pmi * 4;
            for (int k = 0; k < 12; k++) pm[k] = xff(pa + (uint32_t)k);
            if (need_nmx) { uint32_t na = 0x400 + (uint32_t)pmi * 3; for (int k = 0; k < 9; k++) nmx[k] = xff(na + (uint32_t)k); }
        }
        float vp[3], vn[3];
        vp[0] = pm[0] * pos[0] + pm[1] * pos[1] + pm[2] * pos[2] + pm[3];
        vp[1] = pm[4] * pos[0] + pm[5] * pos[1] + pm[6] * pos[2] + pm[7];
        vp[2] = pm[8] * pos[0] + pm[9] * pos[1] + pm[10] * pos[2] + pm[11];
        if (need_vn) {   /* normale transformee : seulement si une lumiere active l'utilise (sinon jamais lue) */
            vn[0] = nmx[0] * nrm[0] + nmx[1] * nrm[1] + nmx[2] * nrm[2];
            vn[1] = nmx[3] * nrm[0] + nmx[4] * nrm[1] + nmx[5] * nrm[2];
            vn[2] = nmx[6] * nrm[0] + nmx[7] * nrm[1] + nmx[8] * nrm[2];
            float nl = sqrtf(dot3(vn, vn)); if (nl > 0) { vn[0] /= nl; vn[1] /= nl; vn[2] /= nl; }
        } else vn[0] = vn[1] = vn[2] = 0;

        float cx, cy, cz, cw;
        if (vc_ortho) { cx = vc_A * vp[0] + vc_B; cy = vc_C * vp[1] + vc_D; cz = vc_E * vp[2] + vc_F; cw = 1; }
        else { cx = vc_A * vp[0] + vc_B * vp[2]; cy = vc_C * vp[1] + vc_D * vp[2]; cz = vc_E * vp[2] + vc_F; cw = -vp[2]; }
        dst_clip[0] = vc_kx * cx + vc_ox * cw;
        dst_clip[1] = -vc_ky * cy - vc_oy * cw;
        dst_clip[2] = 2.0f * (vc_zr * cz + vc_fz * cw) / 16777215.0f - cw;
        dst_clip[3] = cw;

        switch (cm0_sel) {
        case 0: dst_c0[0] = dst_c0[1] = dst_c0[2] = dst_c0[3] = 0.0f; break;
        case 1: memcpy(dst_c0, c_const[0], 16); break;
        case 2: memcpy(dst_c0, c0v, 16); break;
        case 3:
            if (vc.ch[0][0].matsrc) { dst_c0[0] = c0v[0]; dst_c0[1] = c0v[1]; dst_c0[2] = c0v[2]; dst_c0[3] = vc.ch[0][1].mat[3]; }
            else { dst_c0[0] = vc.ch[0][0].mat[0]; dst_c0[1] = vc.ch[0][0].mat[1]; dst_c0[2] = vc.ch[0][0].mat[2]; dst_c0[3] = c0v[3]; }
            break;
        default: light_eval_ca(0, &vc.ch[0][0], &vc.ch[0][1], c0v, vp, vn, dst_c0); break;
        }
        switch (cm1_sel) {
        case 0: dst_c1[0] = dst_c1[1] = dst_c1[2] = dst_c1[3] = 0.0f; break;
        case 1: memcpy(dst_c1, c_const[1], 16); break;
        case 2: memcpy(dst_c1, c1v, 16); break;
        case 3:
            if (vc.ch[1][0].matsrc) { dst_c1[0] = c1v[0]; dst_c1[1] = c1v[1]; dst_c1[2] = c1v[2]; dst_c1[3] = vc.ch[1][1].mat[3]; }
            else { dst_c1[0] = vc.ch[1][0].mat[0]; dst_c1[1] = vc.ch[1][0].mat[1]; dst_c1[2] = vc.ch[1][0].mat[2]; dst_c1[3] = c1v[3]; }
            break;
        default: light_eval_ca(1, &vc.ch[1][0], &vc.ch[1][1], c1v, vp, vn, dst_c1); break;
        }

#ifdef PBR_VERTCHECK
        if (out_rv) for (int i = 0; i < 8; i++) { out_rv[vi].t[i][0] = 0; out_rv[vi].t[i][1] = 0; out_rv[vi].t[i][2] = 1; }
#endif
        if (tg_simple) {
            for (int i = 0; i < ntex; i++) {
                int ti = vc.tg[i].src - 5;
                float u0 = L->tmode[ti] ? tcs[ti][0] : 0.0f;
                float v0 = L->tmode[ti] ? tcs[ti][1] : 0.0f;
                if (tg_ident[i]) {
                    dst_t[i * 3 + 0] = u0 + 0.0f;
                    dst_t[i * 3 + 1] = v0 + 0.0f;
                    dst_t[i * 3 + 2] = 1.0f;
                } else {
                    float in2 = vc.tg[i].inform ? 0.0f : 1.0f;
                    const float* M = tm[i];
                    dst_t[i * 3 + 0] = M[0] * u0 + M[1] * v0 + M[2] * in2 + M[3];
                    dst_t[i * 3 + 1] = M[4] * u0 + M[5] * v0 + M[6] * in2 + M[7];
                    dst_t[i * 3 + 2] = 1.0f;
                }
            }
        } else {
            for (int i = 0; i < ntex; i++) {
                int proj = vc.tg[i].proj, inform = vc.tg[i].inform, type = vc.tg[i].type, src = vc.tg[i].src;
                float in[4] = { 0, 0, 0, 1 };
                if (src >= 5 && src <= 12) { int ti = src - 5; in[0] = L->tmode[ti] ? tcs[ti][0] : 0.0f; in[1] = L->tmode[ti] ? tcs[ti][1] : 0.0f; in[2] = inform ? 0 : 1; }
                else if (src == 0) { in[0] = pos[0]; in[1] = pos[1]; in[2] = pos[2]; }
                else if (src == 1) { in[0] = nrm[0]; in[1] = nrm[1]; in[2] = nrm[2]; }
                else if (src == 2) { in[0] = dst_c0[0]; in[1] = dst_c0[1]; in[2] = 1; }
                float s, t, q;
                if (type == 0) {
                    if (any_tmi && tm_idx[i] != tmi[i]) { tm_idx[i] = tmi[i]; uint32_t m = (uint32_t)tmi[i] * 4; for (int k = 0; k < 12; k++) tm[i][k] = xff(m + (uint32_t)k); }
                    const float* M = tm[i];
                    s = M[0] * in[0] + M[1] * in[1] + M[2] * in[2] + M[3] * in[3];
                    t = M[4] * in[0] + M[5] * in[1] + M[6] * in[2] + M[7] * in[3];
                    q = proj ? M[8] * in[0] + M[9] * in[1] + M[10] * in[2] + M[11] * in[3] : 1.0f;
                } else if (type == 1) {   /* emboss : coordonnee de la source + (ldir . binormale, ldir . tangente), ldir = direction vers la lumiere */
                    uint32_t lb = 0x600 + (uint32_t)vc.tg[i].el * 16; int es = vc.tg[i].es < i ? vc.tg[i].es : i;
                    float ld[3] = { xff(lb + 10) - vp[0], xff(lb + 11) - vp[1], xff(lb + 12) - vp[2] };
                    float ll = sqrtf(dot3(ld, ld)); if (ll > 0) { ld[0] /= ll; ld[1] /= ll; ld[2] /= ll; }
                    float v1[3], v2[3];
                    for (int r = 0; r < 3; r++) { v1[r] = nmx[r * 3] * nb1[0] + nmx[r * 3 + 1] * nb1[1] + nmx[r * 3 + 2] * nb1[2]; v2[r] = nmx[r * 3] * nb2[0] + nmx[r * 3 + 1] * nb2[1] + nmx[r * 3 + 2] * nb2[2]; }
                    float l1 = sqrtf(dot3(v1, v1)), l2 = sqrtf(dot3(v2, v2));
                    if (l1 > 0) { v1[0] /= l1; v1[1] /= l1; v1[2] /= l1; } if (l2 > 0) { v2[0] /= l2; v2[1] /= l2; v2[2] /= l2; }
                    s = dst_t[es * 3 + 0] + dot3(ld, v1); t = dst_t[es * 3 + 1] + dot3(ld, v2); q = dst_t[es * 3 + 2];
                } else { const float* cs = (type == 3) ? dst_c1 : dst_c0; s = cs[0]; t = cs[1]; q = 1; }
                if (vc_texproj) {
                    const float* P = ptm[i];
                    float s2 = P[0] * s + P[1] * t + P[2] * q + P[3];
                    float t2 = P[4] * s + P[5] * t + P[6] * q + P[7];
                    float q2 = P[8] * s + P[9] * t + P[10] * q + P[11];
                    if (vc.tg[i].norm) { float n = sqrtf(s2 * s2 + t2 * t2 + q2 * q2); if (n > 0) { s2 /= n; t2 /= n; q2 /= n; } }
                    s = s2; t = t2; q = q2;
                }
                dst_t[i * 3 + 0] = s; dst_t[i * 3 + 1] = t; dst_t[i * 3 + 2] = q == 0 ? 1.0f : q;
            }
        }
    }
    *pp = p;
}

#ifdef PBR_VERTCHECK
/* ---- ancienne version (référence), pour comparaison bit à bit ---- */
static void light_channel_old(int chan, int is_alpha, const float* vtx, const float* vp, const float* vn, float* out) {
    uint32_t ctl = gx.xf[(is_alpha ? 0x1010 : 0x100E) + chan];
    float mat[4], amb[4];
    unpack_rgba(gx.xf[0x100C + chan], mat); unpack_rgba(gx.xf[0x100A + chan], amb);
    int matsrc = ctl & 1, lighting = (ctl >> 1) & 1, ambsrc = (ctl >> 6) & 1, diff = (ctl >> 7) & 3, attnf = (ctl >> 9) & 3;
    uint32_t mask = ((ctl >> 2) & 15) | (((ctl >> 11) & 15) << 4);
    float m[4], a[4];
    for (int i = 0; i < 4; i++) { m[i] = matsrc ? vtx[i] : mat[i]; a[i] = ambsrc ? vtx[i] : amb[i]; }
    if (!lighting) { for (int i = 0; i < 4; i++) out[i] = m[i]; return; }
    float lit[4] = { a[0], a[1], a[2], a[3] };
    for (int l = 0; l < 8; l++) {
        if (!(mask & (1u << l))) continue;
        uint32_t base = 0x600 + (uint32_t)l * 16;
        float lc[4]; unpack_rgba(gx.xf[base + 3], lc);
        float cosat[3] = { xff(base + 4), xff(base + 5), xff(base + 6) }, dist[3] = { xff(base + 7), xff(base + 8), xff(base + 9) };
        float lpos[3] = { xff(base + 10), xff(base + 11), xff(base + 12) }, ldir[3] = { xff(base + 13), xff(base + 14), xff(base + 15) };
        float ld[3] = { lpos[0] - vp[0], lpos[1] - vp[1], lpos[2] - vp[2] };
        float attn = 1.0f;
        float d2 = dot3(ld, ld), dl = sqrtf(d2); if (dl > 0) { ld[0] /= dl; ld[1] /= dl; ld[2] /= dl; }
        if (attnf == 1) {
            float t0 = dot3(vn, ldir) >= 0 ? dot3(vn, ldir) : 0; if (t0 < 0) t0 = 0;
            float c = cosat[0] + cosat[1] * t0 + cosat[2] * t0 * t0, d = dist[0] + dist[1] * t0 + dist[2] * t0 * t0;
            attn = d != 0 ? c / d : 0;
            ld[0] = ldir[0]; ld[1] = ldir[1]; ld[2] = ldir[2];
        } else if (attnf == 3) {
            float t0 = dot3(ld, ldir); if (t0 < 0) t0 = 0;
            float c = cosat[0] + cosat[1] * t0 + cosat[2] * t0 * t0; if (c < 0) c = 0;
            float d = dist[0] + dist[1] * dl + dist[2] * d2;
            attn = d != 0 ? c / d : 0;
        }
        float dd = diff == 0 ? 1.0f : dot3(vn, ld);
        if (diff == 2 && dd < 0) dd = 0;
        for (int i = 0; i < 4; i++) lit[i] += lc[i] * dd * attn;
    }
    for (int i = 0; i < 4; i++) out[i] = m[i] * sat(lit[i]);
}

static void build_vertex_old(const uint8_t** pp, int vat, RV* rv, int* pmidx_out) {
    uint32_t lo = gx.vcd_lo, hi = gx.vcd_hi, a = gx.vat_a[vat];
    int pmi = (int)(gx.mat_a & 0x3F);
    int tmi[8];
    for (int t = 0; t < 4; t++) tmi[t] = (int)((gx.mat_a >> (6 + 6 * t)) & 0x3F);
    for (int t = 4; t < 8; t++) tmi[t] = (int)((gx.mat_b >> (6 * (t - 4))) & 0x3F);
    const uint8_t* p = *pp;
    if (lo & 1) pmi = *p++;
    for (int t = 0; t < 8; t++) if ((lo >> (1 + t)) & 1) tmi[t] = *p++;
    float pos[3] = { 0, 0, 0 }, nrm[3] = { 0, 0, 1 }, c0v[4] = { 1, 1, 1, 1 }, c1v[4] = { 1, 1, 1, 1 }, tcs[8][2] = { { 0 } };
    int pm = (lo >> 9) & 3, nm = (lo >> 11) & 3, cm0 = (lo >> 13) & 3, cm1 = (lo >> 15) & 3;
    if (pm) {
        int n = (a & 1) ? 3 : 2, f = (a >> 1) & 7, sh = (a >> 4) & 31;
        const uint8_t* s = fetch(&p, pm, 0, n * comp_size(f));
        for (int i = 0; i < n; i++) pos[i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    if (nm) {
        int n9 = (a >> 9) & 1, f = (a >> 10) & 7, sh = f == 1 ? 6 : f == 3 ? 14 : 0;
        int n = n9 ? 9 : 3;
        const uint8_t* s;
        if (nm == 1) { s = p; p += n * comp_size(f); }
        else { s = fetch(&p, nm, 1, 0); if (n9 && ((a >> 31) & 1)) { fetch(&p, nm, 1, 0); fetch(&p, nm, 1, 0); } }
        for (int i = 0; i < 3; i++) nrm[i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    if (cm0) { const uint8_t* s = fetch(&p, cm0, 2, 0); int f = (a >> 14) & 7; if (cm0 == 1) { s = p; p += (f == 0 || f == 3) ? 2 : (f == 1 || f == 4) ? 3 : 4; } rd_color(s, f, c0v); }
    if (cm1) { const uint8_t* s = fetch(&p, cm1, 3, 0); int f = (a >> 18) & 7; if (cm1 == 1) { s = p; p += (f == 0 || f == 3) ? 2 : (f == 1 || f == 4) ? 3 : 4; } rd_color(s, f, c1v); }
    for (int t = 0; t < 8; t++) {
        int mode = (hi >> (2 * t)) & 3;
        if (!mode) continue;
        int e, f, sh; tex_fmt(vat, t, &e, &f, &sh);
        int n = e ? 2 : 1;
        const uint8_t* s = fetch(&p, mode, 4 + t, n * comp_size(f));
        for (int i = 0; i < n; i++) tcs[t][i] = rd_comp(s + i * comp_size(f), f, sh);
    }
    *pp = p;
    *pmidx_out = pmi;

    /* matrice de position (3x4) et de normale (3x3) */
    uint32_t pa = (uint32_t)pmi * 4, na = 0x400 + (uint32_t)pmi * 3;
    float vp[3], vn[3];
    for (int r = 0; r < 3; r++) vp[r] = xff(pa + (uint32_t)r * 4) * pos[0] + xff(pa + (uint32_t)r * 4 + 1) * pos[1] + xff(pa + (uint32_t)r * 4 + 2) * pos[2] + xff(pa + (uint32_t)r * 4 + 3);
    for (int r = 0; r < 3; r++) vn[r] = xff(na + (uint32_t)r * 3) * nrm[0] + xff(na + (uint32_t)r * 3 + 1) * nrm[1] + xff(na + (uint32_t)r * 3 + 2) * nrm[2];
    float nl = sqrtf(dot3(vn, vn)); if (nl > 0) { vn[0] /= nl; vn[1] /= nl; vn[2] /= nl; }
    float A = xff(0x1020), B = xff(0x1021), C = xff(0x1022), D = xff(0x1023), E = xff(0x1024), F = xff(0x1025);
    float cx, cy, cz, cw;
    if (gx.xf[0x1026] & 1) { cx = A * vp[0] + B; cy = C * vp[1] + D; cz = E * vp[2] + F; cw = 1; }
    else { cx = A * vp[0] + B * vp[2]; cy = C * vp[1] + D * vp[2]; cz = E * vp[2] + F; cw = -vp[2]; }
    float wd = xff(0x101A), ht = xff(0x101B), zr = xff(0x101C), xo = xff(0x101D), yo = xff(0x101E), fz = xff(0x101F);
    rv->clip[0] = (2.0f * wd / EFB_W) * cx + (2.0f * (xo - (float)sco_x()) / EFB_W - 1.0f) * cw;
    rv->clip[1] = -(2.0f * ht / EFB_H) * cy - (2.0f * (yo - (float)sco_y()) / EFB_H - 1.0f) * cw;
    rv->clip[2] = 2.0f * (zr * cz + fz * cw) / 16777215.0f - cw;
    rv->clip[3] = cw;
    int nch = (int)(gx.xf[0x1009] & 3);
    float col[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    for (int ch = 0; ch < nch && ch < 2; ch++) {
        float rgb[4], al[4];
        light_channel_old(ch, 0, ch ? c1v : c0v, vp, vn, rgb);
        light_channel_old(ch, 1, ch ? c1v : c0v, vp, vn, al);
        col[ch][0] = rgb[0]; col[ch][1] = rgb[1]; col[ch][2] = rgb[2]; col[ch][3] = al[3];
    }
    memcpy(rv->c0, col[0], 16); memcpy(rv->c1, col[1], 16);
    int ntex = (int)(gx.xf[0x103F] & 15);
    for (int i = 0; i < 8; i++) { rv->t[i][0] = 0; rv->t[i][1] = 0; rv->t[i][2] = 1; }
    for (int i = 0; i < ntex && i < 8; i++) {
        uint32_t info = gx.xf[0x1040 + i];
        int proj = (info >> 1) & 1, inform = (info >> 2) & 1, type = (info >> 4) & 7, src = (info >> 7) & 31;
        float in[4] = { 0, 0, 0, 1 };
        if (src == 0) { in[0] = pos[0]; in[1] = pos[1]; in[2] = pos[2]; }
        else if (src == 1) { in[0] = nrm[0]; in[1] = nrm[1]; in[2] = nrm[2]; }
        else if (src == 2) { in[0] = col[0][0]; in[1] = col[0][1]; in[2] = 1; }
        else if (src >= 5 && src <= 12) { in[0] = tcs[src - 5][0]; in[1] = tcs[src - 5][1]; in[2] = inform ? 0 : 1; }
        float s, t, q;
        if (type == 0) {
            uint32_t m = (uint32_t)tmi[i] * 4;
            s = xff(m) * in[0] + xff(m + 1) * in[1] + xff(m + 2) * in[2] + xff(m + 3) * in[3];
            t = xff(m + 4) * in[0] + xff(m + 5) * in[1] + xff(m + 6) * in[2] + xff(m + 7) * in[3];
            q = proj ? xff(m + 8) * in[0] + xff(m + 9) * in[1] + xff(m + 10) * in[2] + xff(m + 11) * in[3] : 1.0f;
        } else { s = col[type == 3][0]; t = col[type == 3][1]; q = 1; }
        if (gx.xf[0x1012] & 1) {
            uint32_t pi = gx.xf[0x1050 + i], pb = 0x500 + (pi & 0x3F) * 4;
            float s2 = xff(pb) * s + xff(pb + 1) * t + xff(pb + 2) * q + xff(pb + 3);
            float t2 = xff(pb + 4) * s + xff(pb + 5) * t + xff(pb + 6) * q + xff(pb + 7);
            float q2 = xff(pb + 8) * s + xff(pb + 9) * t + xff(pb + 10) * q + xff(pb + 11);
            if ((pi >> 8) & 1) { float n = sqrtf(s2 * s2 + t2 * t2 + q2 * q2); if (n > 0) { s2 /= n; t2 /= n; q2 /= n; } }
            s = s2; t = t2; q = q2;
        }
        rv->t[i][0] = s; rv->t[i][1] = t; rv->t[i][2] = q == 0 ? 1.0f : q;
    }
}

#endif

/* ======================================================================== dessin */

static RV* vbuf; static size_t vbuf_cap;

static const GLenum zfunc[8] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
static const GLenum bsrc[8] = { GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };
static const GLenum bdst[8] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };

static void apply_state(Prog* pr, int nst) {
    (void)nst;
    /* Cache d'état OpenGL réinitialisé à chaque changement d'époque (copie EFB, effacement, blit, présentation) :
     * évite de réémettre ~25 appels pilote redondants à chaque changement partiel de registre BP. */
    static struct {
        uint32_t epoch;
        GLuint fbo, prog, tex[8];
        int sw, sh, cull, zfunc, zmask, blend_on, blend_eq, blend_s, blend_d;
        int cm_rgb, cm_a, scis_on, sx, sy, sw2, sh2, active_u;
    } gls;
    int reset = (gls.epoch != gl_epoch);
    if (reset) {
        memset(&gls, 0, sizeof gls);
        gls.epoch = gl_epoch;
        gls.cull = -1; gls.zfunc = -1; gls.zmask = -1;
        gls.blend_on = -1; gls.blend_eq = -1; gls.blend_s = -1; gls.blend_d = -1;
        gls.cm_rgb = -1; gls.cm_a = -1; gls.scis_on = -1; gls.active_u = -1;
    }
    GLuint fbo = draw_efb_fbo();
    if (reset || gls.fbo != fbo) { glBindFramebuffer(GL_FRAMEBUFFER, fbo); gls.fbo = fbo; }
    if (reset || gls.sw != SW || gls.sh != SH) { glViewport(0, 0, SW, SH); gls.sw = SW; gls.sh = SH; }
    uint32_t gm = gx.bp[0x00], zm = gx.bp[0x40], bl = gx.bp[0x41];
    int cull = (int)((gm >> 14) & 3);
    if (gls.cull != cull) {
        if (cull == 0) glDisable(GL_CULL_FACE);
        else {
            if (gls.cull <= 0) glEnable(GL_CULL_FACE);
            glCullFace(cull == 1 ? GL_BACK : cull == 2 ? GL_FRONT : GL_FRONT_AND_BACK);
        }
        gls.cull = cull;
    }
    if (reset) { glFrontFace(GL_CW); glEnable(GL_DEPTH_TEST); }
    int zf = (zm & 1) ? (int)((zm >> 1) & 7) : 7;
    if (gls.zfunc != zf) { glDepthFunc(zfunc[zf]); gls.zfunc = zf; }
    int zmk = (int)((zm >> 4) & 1);
    if (gls.zmask != zmk) { glDepthMask((GLboolean)zmk); gls.zmask = zmk; }
    int bon = ((bl & 1) && !((bl >> 1) & 1)) ? 1 : 0;
    if (gls.blend_on != bon) {
        if (bon) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        gls.blend_on = bon;
    }
    if (bon) {
        int sub = (int)((bl >> 11) & 1);
        GLenum eq = sub ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD;
        GLenum s = bsrc[(bl >> 8) & 7], d = bdst[(bl >> 5) & 7];
        if (sub && !PBR_ENVF("PBR_NOSUBFIX")) s = d = GL_ONE;   /* mode soustraction du GX : facteurs ignorés par le matériel (destination - source) */
        if (gls.blend_eq != (int)eq) { glBlendEquation(eq); gls.blend_eq = (int)eq; }
        if (gls.blend_s != (int)s || gls.blend_d != (int)d) { glBlendFuncSeparate(s, d, s, d); gls.blend_s = (int)s; gls.blend_d = (int)d; }
    }
    int crgb = (int)((bl >> 3) & 1), ca = (int)((bl >> 4) & 1);
    if (gls.cm_rgb != crgb || gls.cm_a != ca) {
        glColorMask((GLboolean)crgb, (GLboolean)crgb, (GLboolean)crgb, (GLboolean)ca);
        gls.cm_rgb = crgb; gls.cm_a = ca;
    }
    uint32_t stl = gx.bp[0x20], sbr = gx.bp[0x21];
    int sx = sco_x(), sy = sco_y();
    int x0 = (int)((stl >> 12) & 0xFFF) - sx, y0 = (int)(stl & 0xFFF) - sy, x1 = (int)((sbr >> 12) & 0xFFF) - sx, y1 = (int)(sbr & 0xFFF) - sy;
    if (x1 >= x0 && y1 >= y0 && x1 < 2048 && y1 < 2048 && x0 > -400 && y0 > -400) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        int rx = x0 * g_scale, ry = (EFB_H - (y1 + 1)) * g_scale, rw = (x1 - x0 + 1) * g_scale, rh = (y1 - y0 + 1) * g_scale;
        if (gls.scis_on != 1) { glEnable(GL_SCISSOR_TEST); gls.scis_on = 1; }
        if (gls.sx != rx || gls.sy != ry || gls.sw2 != rw || gls.sh2 != rh) {
            glScissor(rx, ry, rw, rh);
            gls.sx = rx; gls.sy = ry; gls.sw2 = rw; gls.sh2 = rh;
        }
    } else if (gls.scis_on != 0) { glDisable(GL_SCISSOR_TEST); gls.scis_on = 0; }

    if (gls.prog != pr->prog) { glUseProgram(pr->prog); gls.prog = pr->prog; }
    if (pr->u_konst >= 0 && (!pr->u_konst_set || memcmp(pr->u_konst_val, tev_konst, sizeof pr->u_konst_val))) {
        glUniform4fv(pr->u_konst, 4, &tev_konst[0][0]);
        memcpy(pr->u_konst_val, tev_konst, sizeof pr->u_konst_val);
        pr->u_konst_set = 1;
    }
    if (pr->u_reg >= 0 && (!pr->u_reg_set || memcmp(pr->u_reg_val, tev_reg, sizeof pr->u_reg_val))) {
        glUniform4fv(pr->u_reg, 4, &tev_reg[0][0]);
        memcpy(pr->u_reg_val, tev_reg, sizeof pr->u_reg_val);
        pr->u_reg_set = 1;
    }
    if (pr->u_indm >= 0) {   /* textures indirectes : matrices (lignes x 2^exposant / 1024 : le produit scalaire donne des texels) et echelles de coordonnees */
        float rows[24];
        for (int k = 0; k < 3; k++) {
            uint32_t ra = gx.bp[0x06 + 3 * k], rb = gx.bp[0x07 + 3 * k], rc = gx.bp[0x08 + 3 * k];
            int sc = (int)(((ra >> 22) & 3) | (((rb >> 22) & 3) << 2) | (((rc >> 22) & 3) << 4));
            float f = ldexpf(1.0f / 1024.0f, sc - 17);
            rows[8 * k + 0] = sext11(ra & 0x7FF) * f; rows[8 * k + 1] = sext11(rb & 0x7FF) * f; rows[8 * k + 2] = sext11(rc & 0x7FF) * f; rows[8 * k + 3] = 0;
            rows[8 * k + 4] = sext11((ra >> 11) & 0x7FF) * f; rows[8 * k + 5] = sext11((rb >> 11) & 0x7FF) * f; rows[8 * k + 6] = sext11((rc >> 11) & 0x7FF) * f; rows[8 * k + 7] = 0;
        }
        glUniform4fv(pr->u_indm, 6, rows);
        uint32_t s0 = gx.bp[0x25], s1 = gx.bp[0x26];
        float isc[8];
        for (int i = 0; i < 2; i++) {
            uint32_t w = i ? s1 : s0;
            isc[4 * i + 0] = 1.0f / (float)(1 << (w & 15)); isc[4 * i + 1] = 1.0f / (float)(1 << ((w >> 4) & 15));
            isc[4 * i + 2] = 1.0f / (float)(1 << ((w >> 8) & 15)); isc[4 * i + 3] = 1.0f / (float)(1 << ((w >> 12) & 15));
        }
        glUniform4fv(pr->u_indsc, 2, isc);
    }
    if (pr->u_fog >= 0) {   /* brouillard : A, B (magnitude/decalage), C et couleur ; table d'ajustement de portee (10 valeurs K en virgule fixe 4.8) */
        uint32_t p0 = gx.bp[0xEE], p3 = gx.bp[0xF1], cl = gx.bp[0xF2];
        uint32_t ab = (((p0 >> 19) & 1) << 31) | (((p0 >> 11) & 0xFF) << 23) | ((p0 & 0x7FF) << 12);
        uint32_t cb = (((p3 >> 19) & 1) << 31) | (((p3 >> 11) & 0xFF) << 23) | ((p3 & 0x7FF) << 12);
        float fa, fc; memcpy(&fa, &ab, 4); memcpy(&fc, &cb, 4);
        glUniform4f(pr->u_fog, fa, (float)(gx.bp[0xEF] & 0xFFFFFF), (float)(gx.bp[0xF0] & 31), fc);
        glUniform4f(pr->u_fogcol, ((cl >> 16) & 0xFF) / 255.0f, ((cl >> 8) & 0xFF) / 255.0f, (cl & 0xFF) / 255.0f, 1.0f);
        float k[12];
        for (int i = 0; i < 5; i++) { uint32_t r = gx.bp[0xE9 + i]; k[2 * i] = (float)(r & 0xFFF) / 256.0f; k[2 * i + 1] = (float)((r >> 12) & 0xFFF) / 256.0f; }
        k[10] = k[11] = k[9];
        glUniform4fv(pr->u_fogk, 3, k);
        float wd = fabsf(xff(0x101A)); if (wd < 1.0f) wd = 320.0f;
        glUniform4f(pr->u_fogr, (float)(gx.bp[0xE8] & 0x3FF) - 342.0f, wd, k[0] < k[9] ? 1.0f : 0.0f, 0.0f);   /* le facteur K est minimal au centre : l'indice croit avec l'ecart */
        glUniform1f(pr->u_sc, (float)g_scale);
        static int fl = -1; if (fl < 0) fl = getenv("PBR_FOGLOG") != NULL;
        static int nl; if (fl && nl++ < 40) hle_log("[fog] type=%d proj=%d A=%g B=%u/%u C=%g couleur=%06X portee=%d centre=%d K=%g %g %g %g %g %g %g %g %g %g wd=%g\n", (int)((p3 >> 21) & 7), (int)((p3 >> 20) & 1), fa, gx.bp[0xEF] & 0xFFFFFF, gx.bp[0xF0] & 31, fc, cl & 0xFFFFFF, (int)((gx.bp[0xE8] >> 18) & 1), (int)(gx.bp[0xE8] & 0x3FF), k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8], k[9], wd);
    }
    uint32_t ac = gx.bp[0xF3];
    if (!pr->u_ac_set || pr->u_ac_val != ac) {
        glUniform1f(pr->u_aref0, (ac & 0xFF) / 255.0f); glUniform1f(pr->u_aref1, ((ac >> 8) & 0xFF) / 255.0f);
        glUniform1i(pr->u_acomp0, (int)((ac >> 16) & 7)); glUniform1i(pr->u_acomp1, (int)((ac >> 19) & 7)); glUniform1i(pr->u_alogic, (int)((ac >> 22) & 3));
        pr->u_ac_val = ac; pr->u_ac_set = 1;
    }
    /* Cache par unité de texture (registres BP + tex_stamp + tex_param_ver) : évite find_texture/hash_mem/glBindTexture
     * sur les unités inchangées tout en conservant le comportement exact au bit près sur toutes les unités 0..7. */
    static struct { uint32_t im, ad, mode, m1, tl, epoch, pver; uint64_t stamp; TexEntry* e; } ucache[8];
    for (int u = 0; u < 8; u++) {
        int r = u & 3, base = u < 4 ? 0x80 : 0xA0;
        uint32_t im = gx.bp[base + 0x08 + r];
        TexEntry* e = NULL;
        if (im & 0xFFFFFF) {
            uint32_t ad = gx.bp[base + 0x14 + r], mode = gx.bp[base + r], m1 = gx.bp[base + 0x04 + r], tl = gx.bp[base + 0x18 + r];
            if (!reset && aud_on <= 0 && ucache[u].epoch == gl_epoch && ucache[u].stamp == tex_stamp && ucache[u].pver == tex_param_ver
                && ucache[u].im == im && ucache[u].ad == ad && ucache[u].mode == mode && ucache[u].m1 == m1 && ucache[u].tl == tl) {
                e = ucache[u].e;
                if (e) e->last_frame = frame_no;
            } else {
                e = find_texture(u, &gls.active_u, &gls.tex[u]);
                ucache[u].im = im; ucache[u].ad = ad; ucache[u].mode = mode; ucache[u].m1 = m1; ucache[u].tl = tl;
                ucache[u].stamp = tex_stamp; ucache[u].epoch = gl_epoch; ucache[u].pver = tex_param_ver; ucache[u].e = e;
            }
        }
        GLuint want_tex = e ? e->tex : white_tex;
        if (gls.tex[u] != want_tex) {
            if (gls.active_u != u) { glActiveTexture(GL_TEXTURE0 + (GLenum)u); gls.active_u = u; }
            glBindTexture(GL_TEXTURE_2D, want_tex);
            gls.tex[u] = want_tex;
        }
        if (pr->u_flip[u] >= 0) {
            int8_t fv = (e && e->is_copy) ? 1 : 0;
            if (pr->u_flip_val[u] != fv) { glUniform1f(pr->u_flip[u], fv ? 1.0f : 0.0f); pr->u_flip_val[u] = fv; }
        }
    }
}


static int zlog_on = -1;
static void zlog_draw(int prim, int nst) {   /* PBR_ZLOG=1 : detaille les dessins qui utilisent un mode de comparaison TEV ou des etapes indirectes (diagnostic) */
    static int cnt_c, cnt_i;
    int cmp = 0; for (int s = 0; s < nst; s++) if (((gx.bp[0xC0 + 2 * s] >> 16) & 3) == 3 || ((gx.bp[0xC1 + 2 * s] >> 16) & 3) == 3) cmp = 1;
    int ind = (int)((gx.bp[0x00] >> 16) & 7);
    if (ind) { if (cnt_i >= 6) return; cnt_i++; } else if (cmp) { if (cnt_c >= 2) return; cnt_c++; } else return;
    hle_log("[zlog] image %llu : dessin prim=%d etapes=%d ind=%d blend=%06X z=%06X genmode=%06X alpha=%06X scissor=%06X/%06X vcd=%08X%s", (unsigned long long)frame_no, prim, nst, ind, gx.bp[0x41], gx.bp[0x40], gx.bp[0x00], gx.bp[0xF3], gx.bp[0x20], gx.bp[0x21], gx.vcd_lo, "\n");
    for (int s = 0; s < nst; s++) hle_log("[zlog]  etape %d : env C=%06X A=%06X tref=%06X ksel=%06X%s", s, gx.bp[0xC0 + 2 * s], gx.bp[0xC1 + 2 * s], gx.bp[0x28 + s / 2], gx.bp[0xF6 + s / 2], "\n");
    for (int u = 0; u < 8; u++) { uint32_t im = gx.bp[(u < 4 ? 0x88 : 0xA8) + (u & 3)], ad = gx.bp[(u < 4 ? 0x94 : 0xB4) + (u & 3)]; if (im & 0x3FFFFF) hle_log("[zlog]  texture %d : addr=%08X fmt=%d %dx%d mode=%06X%s", u, (ad & 0xFFFFFF) << 5, (int)((im >> 20) & 15), (int)(im & 0x3FF) + 1, (int)((im >> 10) & 0x3FF) + 1, gx.bp[(u < 4 ? 0x80 : 0xA0) + (u & 3)], "\n"); }
    if (ind) { for (int i = 0; i < 4; i++) hle_log("[zlog]  ind cmd%d=%06X mtx=%06X %06X %06X%s", i, gx.bp[0x10 + i], gx.bp[0x06 + 3 * (i % 3)], gx.bp[0x07 + 3 * (i % 3)], gx.bp[0x08 + 3 * (i % 3)], "\n"); hle_log("[zlog]  iref=%06X imask=%06X%s", gx.bp[0x27], gx.bp[0x0F], "\n"); }
}
static void aud_draw(int prim, int nst, int vat) {
    uint32_t gm = gx.bp[0x00], bl = gx.bp[0x41];
    aud.draws++; aud.prim[prim & 7]++; aud.nst[nst & 15]++;
    if ((gm >> 16) & 7) aud.ind++;
    { int ft = (int)((gx.bp[0xF1] >> 21) & 7); if (ft) { aud.fog++; aud.fogtype[ft]++; } }
    for (int s = 0; s < nst; s++) { if (((gx.bp[0xC0 + 2 * s] >> 16) & 3) == 3) aud.cmp_c++; if (((gx.bp[0xC1 + 2 * s] >> 16) & 3) == 3) aud.cmp_a++; }
    if (bl & 2) aud.logic[(bl >> 12) & 15]++;
    if (bl & 4) aud.dither++;
    if (gx.bp[0x42] & 0x100) aud.dstalpha++;
    if (gx.bp[0xF5] & 3) aud.ztex++;
    if (!((gx.bp[0x43] >> 6) & 1)) aud.zcomp_after++;
    for (int u = 0; u < 8; u++) { uint32_t mode = gx.bp[(u < 4 ? 0x80 : 0xA0) + (u & 3)]; int mn = (int)((mode >> 5) & 7); if (mn == 1 || mn == 2 || mn == 5 || mn == 6) aud.mip++; }
    for (int i = 0; i < vc.ntex; i++) { aud.tgtype[vc.tg[i].type & 7]++; if (vc.tg[i].proj) aud.texproj++; }
    {
        int ft = (int)((gx.bp[0xF1] >> 21) & 7);
        if (ft) dv_add(&dv_fog, (uint32_t)ft, gx.bp[0xEE], gx.bp[0xEF], gx.bp[0xF0], gx.bp[0xF1], gx.bp[0xF2] ^ (gx.bp[0xE8] << 24));
        if (prim >= 5) dv_add(&dv_lw, (uint32_t)prim, gx.bp[0x22], 0, 0, 0, 0);
        dv_add(&dv_sco, gx.bp[0x59], 0, 0, 0, 0, 0);
        dv_add(&dv_pix, gx.bp[0x43] & 0x3F, 0, 0, 0, 0, 0);
        if (bl & 1) dv_add(&dv_bld, bl & 0xFFFF, 0, 0, 0, 0, 0);
        dv_add(&dv_gm, gm & 0xFFFF, 0, 0, 0, 0, 0);
        for (int s = 0; s < nst; s++) {
            uint32_t c = gx.bp[0xC0 + 2 * s], a = gx.bp[0xC1 + 2 * s];
            if (((c >> 16) & 3) == 3) dv_add(&dv_cmp, 0, (((c >> 20) & 3) << 1) | ((c >> 18) & 1), 0, 0, 0, 0);
            if (((a >> 16) & 3) == 3) dv_add(&dv_cmp, 1, (((a >> 20) & 3) << 1) | ((a >> 18) & 1), 0, 0, 0, 0);
        }
        for (int u = 0; u < 16; u++) { uint32_t v = gx.bp[0x30 + u]; if (v >> 16) dv_add(&dv_su, (uint32_t)u, v >> 16, 0, 0, 0, 0); }
        for (int i = 0; i < vc.ntex; i++) { dv_add(&dv_tgr, gx.xf[0x1040 + i], gx.xf[0x1050 + i], (uint32_t)vc.ntex, 0, 0, 0); if (vc.tg[i].type) dv_add(&dv_tgx, (uint32_t)vc.tg[i].type, (uint32_t)vc.tg[i].src, gx.xf[0x1040 + i], gx.vat_a[vat], gx.vat_b[vat], gx.vcd_hi); }
        dv_add(&dv_vtx, gx.vcd_lo, 0, 0, 0, 0, 0);
    }
}
void gxr_audit_log(void) {
    if (aud_on < 0) aud_on = getenv("PBR_GXAUDIT") != NULL;
    if (!aud_on) return;
    hle_log("[audit] dessins %llu : etapes TEV indirectes %llu, brouillard %llu (types 2:%llu 4:%llu 5:%llu 6:%llu 7:%llu), TEV comparaison couleur %llu alpha %llu, bruitage %llu, alpha dest %llu, z-texture %llu, filtres mip %llu, projection de texgen %llu, z apres texture %llu\n",
            aud.draws, aud.ind, aud.fog, aud.fogtype[2], aud.fogtype[4], aud.fogtype[5], aud.fogtype[6], aud.fogtype[7], aud.cmp_c, aud.cmp_a, aud.dither, aud.dstalpha, aud.ztex, aud.mip, aud.texproj, aud.zcomp_after);
    hle_log("[audit] operations logiques (bit actif) :"); for (int i = 0; i < 16; i++) if (aud.logic[i]) hle_log(" op%d=%llu", i, aud.logic[i]); hle_log("\n");
    hle_log("[audit] types de texgen :"); for (int i = 0; i < 8; i++) if (aud.tgtype[i]) hle_log(" t%d=%llu", i, aud.tgtype[i]); hle_log(" | primitives :"); for (int i = 0; i < 8; i++) if (aud.prim[i]) hle_log(" p%d=%llu", i, aud.prim[i]); hle_log(" | etapes TEV :"); for (int i = 0; i < 17; i++) if (aud.nst[i]) hle_log(" %d=%llu", i, aud.nst[i]); hle_log("\n");
    hle_log("[audit] copies : xfb %llu texture %llu ; formats :", aud.copy_xfb, aud.copy_tex); for (int i = 0; i < 16; i++) if (aud.copyfmt[i]) hle_log(" f%d=%llu", i, aud.copyfmt[i]); hle_log("\n");
    dv_print("brouillard [type EE EF F0 F1 F2^E8<<24]", &dv_fog); dv_print("largeur ligne/point [prim 0x22]", &dv_lw); dv_print("decalage de ciseau 0x59", &dv_sco);
    dv_print("format de pixel 0x43&3F", &dv_pix); dv_print("melange (BP41&FFFF)", &dv_bld); dv_print("genmode&FFFF", &dv_gm);
    dv_print("comparaison TEV [alpha mode]", &dv_cmp); dv_print("formats de texture [fmt tlutfmt]", &dv_tfmt); dv_print("modes de texture [mode0 hors LOD]", &dv_tmode);
    dv_print("echelle de coord SU (bits >=16) [reg val>>16]", &dv_su); dv_print("texgen non reguliers [type src proj]", &dv_tgx); dv_print("copies [yscale 4E]", &dv_ysc); dv_print("copies [val&7FFF]", &dv_cpy);
    dv_print("VCD bas", &dv_vtx); dv_print("texgen brut [info 0x1040+i, post 0x1050+i, ntex]", &dv_tgr);
    hle_log("[audit] registres BP ecrits (reg:nombre ; * = non lu par le moteur) :");
    for (int r = 0; r < 256; r++) if (gx.bp_cnt[r]) {
        int handled = r == 0x00 || r == 0x20 || r == 0x21 || (r >= 0x28 && r <= 0x2F) || r == 0x40 || r == 0x41 || r == 0x45 || r == 0x47 || r == 0x48 || (r >= 0x49 && r <= 0x4B) || (r >= 0x4F && r <= 0x52) || r == 0x64 || r == 0x65 || (r >= 0x80 && r <= 0x83) || (r >= 0x88 && r <= 0x8B) || (r >= 0x94 && r <= 0x9B) || (r >= 0xA0 && r <= 0xA3) || (r >= 0xA8 && r <= 0xAB) || (r >= 0xB4 && r <= 0xBB) || (r >= 0xC0 && r <= 0xDF) || (r >= 0xE0 && r <= 0xE7) || r == 0xF3 || (r >= 0xF6 && r <= 0xFD);
        hle_log(" %02X%s:%u", r, handled ? "" : "*", gx.bp_cnt[r]);
    }
    hle_log("\n");
}
/* Chronométrage des dessins en cycles du processeur (rdtsc, quelques ns) plutôt que QueryPerformanceCounter (~5 % du fil GP en combat
 * pour 4 appels par dessin) ; conversion en ms au moment du journal, d'après l'horloge QPC sur le même intervalle. */
static uint64_t t_build, t_gl, t_total_draw;
#define PTK() pbr_rdtsc()
static uint64_t real_now_us(void) {
#ifdef _WIN32
    static double mult;
    if (mult == 0.0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); mult = 1e6 / (double)f.QuadPart; }
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * mult);
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
#endif
}
static double tsc_per_ms(void) {
    static uint64_t last_tsc, last_us; static double ratio = 0;
    uint64_t us = real_now_us(), t = PTK();
    if (last_us && us > last_us + 5000ULL) ratio = (double)(t - last_tsc) / ((double)(us - last_us) * 0.001);
    last_us = us; last_tsc = t;
    return ratio > 0 ? ratio : 2.5e6;
}
void gxr_perf_log(void) {
    { static int n; if (++n % 5 == 0) gxr_audit_log(); }
    double r = tsc_per_ms();
    g_last_draw_ms = (float)(t_total_draw / (r * 60.0));
    hle_log("[perf] gxr_draw total %.0f ms (sommets %.0f ms, GL %.0f ms) depuis le dernier point ; etats reutilises %llu (cumul)\n", t_total_draw / r, t_build / r, t_gl / r, state_skips);
    hle_log("[perf] textures en cache : %d / %d (%.1f Mo, LRU %u, purges %u) ; programmes TEV : %d / %d (purges %u, compilation %.0f ms cumul)\n", tex_count, MAX_TEX, (double)tex_total_bytes / 1048576.0, tex_evictions, tex_purges, prog_count, MAX_PROG, prog_evictions, prog_ms);
    hle_log("[perf] dessins : recus %llu, sans sommet %llu, sans triangle %llu, sans programme %llu, emis %llu (cumul)\n", dc_in, dc_zero, dc_notri, dc_noprog, dc_issued);
    t_build = t_gl = t_total_draw = 0;
    { extern unsigned long long g_gpidle_tsc, g_swap_tsc;   /* fil GP : attente de travail (CPU en retard) et blocage dans SwapBuffers (GPU en retard) */
      hle_log("[perf] fil GP : sans travail %.0f ms, SwapBuffers %.0f ms depuis le dernier point\n", g_gpidle_tsc / r, g_swap_tsc / r); g_gpidle_tsc = g_swap_tsc = 0; }
    hle_log("[perf] copies EFB paresseuses : armees %llu, relues par le CPU %llu (cumul) ; acces dans l'image L%llu E%llu, hors image L%llu E%llu ; temps de relecture %.0f ms (cumul)\n",
            efbm_armed, efbm_flushes, efbm_stat[1][0], efbm_stat[1][1], efbm_stat[0][0], efbm_stat[0][1], efbm_ms);
    { int hotn = 0; for (int k = 0; k < EFBM_HIST; k++) if (efbm_hist[k].n > HOT_PAGE_FAULTS) hotn++;
      hle_log("[perf]   pages voisines suivies %u, chaudes %d, copies chaudes ecrites tout de suite %llu\n", efbm_hist_used, hotn, efbm_hot_eager); }
    for (int i = 0; i < MAX_PEND; i++) if (pend[i].active) hle_log("[perf]   copie gardee : guest %08X octets %zu fmt %d %dx%d\n", pend[i].addr, pend[i].nbytes, pend[i].fmt, pend[i].tw, pend[i].th);
}
static void gxr_draw_impl(int prim, int vat, int count, const uint8_t* data);
void gxr_draw(int prim, int vat, int count, const uint8_t* data) {
    uint64_t t0 = PTK();
    gxr_draw_impl(prim, vat, count, data);
    t_total_draw += PTK() - t0;
}
/* Dessins fusionnés : les dessins consécutifs d'état GX identique (mêmes registres BP/TEV, même format de texcoords) sont accumulés dans un
 * seul tampon de sommets compacts (12 flottants + 3 par jeu de texcoords utilisé) avec un tampon d'indices, puis envoyés en un appel GL.
 * L'ordre des primitives est conservé. Le tampon est vidé (batch_flush) avant tout changement d'état GL, copie EFB, effacement, relecture
 * ou présentation (voir gl_sync). PBR_NOBATCH=1 vide après chaque dessin (comparaison). */
static float* bv; static size_t bv_cap, bv_n;        /* sommets (en flottants) / nombre de sommets */
static uint32_t* bidx; static size_t bidx_cap, bidx_n;
static int b_nt = -1; static GLenum b_mode = GL_TRIANGLES;
static GLuint bvao, bvbo, bebo; static int bvao_nt = -2;
#define BATCH_MAX_VERTS 200000u
#define BATCH_MAX_IDX 600000u

static void batch_flush(void) {
    if (!bidx_n) return;
    uint64_t tg = PTK();
    int nt = b_nt;
    size_t stride = (size_t)(12 + 3 * nt) * 4;
    size_t vbytes = bv_n * stride, ibytes = bidx_n * 4;
    glBindVertexArray(bvao);
    glBindBuffer(GL_ARRAY_BUFFER, bvbo);
    if (bvao_nt != nt) {
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, (GLsizei)stride, (const void*)0);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, (GLsizei)stride, (const void*)(4 * 4));
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, (GLsizei)stride, (const void*)(8 * 4));
        for (int i = 0; i < 8; i++) {
            if (i < nt) { glEnableVertexAttribArray((GLuint)(3 + i)); glVertexAttribPointer((GLuint)(3 + i), 3, GL_FLOAT, GL_FALSE, (GLsizei)stride, (const void*)((size_t)(12 + 3 * i) * 4)); }
            else { glDisableVertexAttribArray((GLuint)(3 + i)); glVertexAttrib3f((GLuint)(3 + i), 0.0f, 0.0f, 1.0f); }
        }
        bvao_nt = nt;
    }
    /* Streaming asynchrone par orphelinage exact (GL_STREAM_DRAW) : évite tout aller-retour synchrone
     * de glMapBufferRange/glUnmapBuffer avec le fil pilote OpenGL et garantit 0 blocage dans SwapBuffers. */
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)vbytes, bv, GL_STREAM_DRAW);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr_)ibytes, bidx, GL_STREAM_DRAW);
    glDrawElements(b_mode, (GLsizei)bidx_n, GL_UNSIGNED_INT, (const void*)0);
    bv_n = 0; bidx_n = 0;
    t_gl += PTK() - tg;
}

/* Lignes et points GX : largeur en 1/6 de pixel (BP 0x22 : lignes bits 0-7, points bits 8-15). OpenGL 3.3 (profil core) ne garantit que des lignes
 * de 1 pixel : chaque segment devient un rectangle (deux triangles) de la largeur voulue, multipliee par l'echelle interne ; le sens des
 * triangles suit le mode de culling pour que la ligne ne soit jamais eliminee (le materiel ne cull pas les lignes). */
static int expand_lines(int prim, int* pcount, uint32_t* tidx, int cull) {
    int count = *pcount;
    uint32_t lp = gx.bp[0x22];
    float hw = (prim == 7 ? (float)((lp >> 8) & 0xFF) : (float)(lp & 0xFF)) / 12.0f * (float)g_scale;
    int segs = prim == 5 ? count / 2 : prim == 6 ? (count > 1 ? count - 1 : 0) : count;
    if (segs <= 0) return 0;
    size_t base = (size_t)count, need = base + (size_t)segs * 4;
    if (need > vbuf_cap) { vbuf_cap = need * 2 + 64; vbuf = (RV*)realloc(vbuf, vbuf_cap * sizeof(RV)); }
    float sx = 2.0f / (float)SW, sy = 2.0f / (float)SH;
    int n = 0, nv = 0;
    for (int sgi = 0; sgi < segs; sgi++) {
        int ia, ib;
        if (prim == 5) { ia = sgi * 2; ib = sgi * 2 + 1; } else if (prim == 6) { ia = sgi; ib = sgi + 1; } else { ia = ib = sgi; }
        const RV* a = &vbuf[ia]; const RV* b = &vbuf[ib];
        if (a->clip[3] <= 0.0f || b->clip[3] <= 0.0f) continue;
        float ox, oy, oyp;   /* decalages en NDC : perpendiculaire (ox,oy) et, pour un point, axe vertical (oyp) */
        float ax = a->clip[0] / a->clip[3], ay = a->clip[1] / a->clip[3], bx = b->clip[0] / b->clip[3], by = b->clip[1] / b->clip[3];
        if (prim == 7) { ox = hw * sx; oy = 0; oyp = hw * sy; }
        else {
            float dx = (bx - ax) / sx, dy = (by - ay) / sy, l = sqrtf(dx * dx + dy * dy);
            if (l < 1e-6f) { dx = 1; dy = 0; l = 1; }
            ox = -dy / l * hw * sx; oy = dx / l * hw * sy; oyp = 0;
        }
        RV* q = &vbuf[base + (size_t)nv];
        q[0] = *a; q[1] = *a; q[2] = *b; q[3] = *b;
        if (prim == 7) {   /* coins du carre : (-,-) (+,-) (+,+) (-,+) */
            q[0].clip[0] += (-ox) * a->clip[3]; q[0].clip[1] += (-oyp) * a->clip[3];
            q[1].clip[0] += ( ox) * a->clip[3]; q[1].clip[1] += (-oyp) * a->clip[3];
            q[2].clip[0] += ( ox) * a->clip[3]; q[2].clip[1] += ( oyp) * a->clip[3];
            q[3].clip[0] += (-ox) * a->clip[3]; q[3].clip[1] += ( oyp) * a->clip[3];
        } else {
            q[0].clip[0] += ox * a->clip[3]; q[0].clip[1] += oy * a->clip[3];
            q[1].clip[0] -= ox * a->clip[3]; q[1].clip[1] -= oy * a->clip[3];
            q[2].clip[0] += ox * b->clip[3]; q[2].clip[1] += oy * b->clip[3];
            q[3].clip[0] -= ox * b->clip[3]; q[3].clip[1] -= oy * b->clip[3];
        }
        /* orientation de (0,1,2) en NDC : on garde l'ordre qui survit au culling */
        float p0x = q[0].clip[0] / q[0].clip[3], p0y = q[0].clip[1] / q[0].clip[3], p1x = q[1].clip[0] / q[1].clip[3], p1y = q[1].clip[1] / q[1].clip[3];
        float p2x = q[2].clip[0] / q[2].clip[3], p2y = q[2].clip[1] / q[2].clip[3];
        float cr = (p1x - p0x) * (p2y - p0y) - (p1y - p0y) * (p2x - p0x);
        int want_cw = cull != 2;   /* glFrontFace(GL_CW) ; cull 1 = dos elimine -> avant (sens horaire) conserve ; cull 2 = avant elimine */
        int is_cw = cr < 0.0f;
        uint32_t o = (uint32_t)(base + (size_t)nv);
        if (prim == 7) {   /* carre dans l'ordre (0,1,2,3) */
            uint32_t t0 = o, t1 = o + 1, t2 = o + 2, t3 = o + 3;
            if (is_cw != want_cw) { t1 = o + 3; t3 = o + 1; }
            tidx[n++] = t0; tidx[n++] = t1; tidx[n++] = t2; tidx[n++] = t0; tidx[n++] = t2; tidx[n++] = t3;
        } else {
            /* rectangle : (0,1,2) puis (2,1,3) ; si le sens est mauvais on echange les deux premiers sommets de chaque triangle */
            if (is_cw == want_cw) { tidx[n++] = o; tidx[n++] = o + 1; tidx[n++] = o + 2; tidx[n++] = o + 2; tidx[n++] = o + 1; tidx[n++] = o + 3; }
            else { tidx[n++] = o + 1; tidx[n++] = o; tidx[n++] = o + 2; tidx[n++] = o + 1; tidx[n++] = o + 2; tidx[n++] = o + 3; }
        }
        nv += 4;
    }
    *pcount = (int)(base + (size_t)nv);
    return n;
}

static void gxr_draw_impl(int prim, int vat, int count, const uint8_t* data) {
    dc_in++;
    if (!gl_ok || count <= 0 || prim == 1) { dc_zero++; return; }
    static int no_batch = -1; if (no_batch < 0) no_batch = getenv("PBR_NOBATCH") != NULL;
    static long long ta = -2, tf = -2, tr = -2, probe_tex = -2;
    if (__builtin_expect(ta == -2, 0)) {
        const char* e;
        e = getenv("PBR_TEXTRACE"); ta = e ? (long long)strtoul(e, NULL, 16) : -1;
        e = getenv("PBR_DRAWTRACE"); tf = e ? atoll(e) : -1;
        e = getenv("PBR_DRAWTRACE_READ"); tr = e ? atoll(e) : -1;
        e = getenv("PBR_PIXPROBE"); probe_tex = e ? (long long)strtoul(e, NULL, 16) : -1;
    }
    if (__builtin_expect(tr >= 0, 0)) {
        extern int input_reads_count(void);
        if (input_reads_count() >= tr) { tf = (long long)frame_no; tr = -1; hle_log("[textrace] lecture %d -> image %llu\n", input_reads_count(), (unsigned long long)frame_no); }
    }
    uint64_t tb = PTK();
    const uint8_t* p = data;
    vctx_setup();
    static VLayout vl; static uint32_t vk[8]; static int vl_valid;
    {   /* disposition du sommet : recalculée seulement si VCD/VAT/matrices par défaut ont changé */
        uint32_t k[8] = { gx.vcd_lo, gx.vcd_hi, gx.mat_a, gx.mat_b, gx.vat_a[vat], gx.vat_b[vat], gx.vat_c[vat], (uint32_t)vat };
        if (!vl_valid || memcmp(k, vk, sizeof k)) { vlayout_setup(&vl, vat); memcpy(vk, k, sizeof k); vl_valid = 1; }
    }

    int nst = (int)((gx.bp[0x00] >> 10) & 15) + 1;
    int nt = vc.ntex;
    size_t stride_f = (size_t)(12 + 3 * nt);
    int dbg_vbuf = (prim >= 5) || (ta >= 0) || (tf >= 0 && (long long)frame_no == tf) || (probe_tex >= 0);
#ifdef PBR_VERTCHECK
    dbg_vbuf = 1;
#endif
    static struct { uint32_t bp_ver; float konst[16], reg[16]; uint32_t epoch; uint64_t frame; Prog* pr; int valid; } last;
    /* Chemin rapide (98,5 % des dessins : quads, triangles, strips, fans hors diagnostic) :
     * écrit directement les sommets compacts dans `bv` et les indices dans `bidx` sans passer par `vbuf` ni `tidx`. */
    if (__builtin_expect(!dbg_vbuf, 1)) {
        size_t n = 0;
        if (prim == 0) n = (size_t)(count / 4) * 6;
        else if (prim == 2) n = (size_t)(count / 3) * 3;
        else if (prim == 3) n = count >= 3 ? (size_t)(count - 2) * 3 : 0;
        else if (prim == 4) n = count >= 3 ? (size_t)(count - 2) * 3 : 0;
        else return;
        if (!n) { dc_notri++; return; }
        if (__builtin_expect(aud_on != 0, 0)) { if (aud_on < 0) aud_on = getenv("PBR_GXAUDIT") != NULL; if (aud_on) aud_draw(prim, nst, vat); }
        if (__builtin_expect(zlog_on != 0, 0)) { if (zlog_on < 0) zlog_on = getenv("PBR_ZLOG") != NULL; if (zlog_on) zlog_draw(prim, nst); }
        uint64_t ts0 = PTK();
        t_build += ts0 - tb;
        if (last.valid && last.frame == frame_no && last.epoch == gl_epoch && last.bp_ver == gx.bp_ver
            && !memcmp(last.konst, tev_konst, sizeof last.konst) && !memcmp(last.reg, tev_reg, sizeof last.reg)) {
            state_skips++;
        } else {
            batch_flush();
            uint64_t t_ap = PTK();
            Prog* pr = get_program(nst);
            if (!pr) { dc_noprog++; t_gl += PTK() - t_ap; return; }
            apply_state(pr, nst);
            t_gl += PTK() - t_ap;
            last.bp_ver = gx.bp_ver; memcpy(last.konst, tev_konst, sizeof last.konst); memcpy(last.reg, tev_reg, sizeof last.reg);
            last.frame = frame_no; last.epoch = gl_epoch; last.pr = pr; last.valid = 1;
        }
        if (bidx_n && (nt != b_nt || GL_TRIANGLES != b_mode || bv_n + (size_t)count > BATCH_MAX_VERTS || bidx_n + n > BATCH_MAX_IDX)) batch_flush();
        uint64_t tv0 = PTK();
        if ((bv_n + (size_t)count) * stride_f > bv_cap) { bv_cap = (bv_n + (size_t)count) * stride_f * 2 + 4096; bv = (float*)realloc(bv, bv_cap * 4); }
        if (bidx_n + n > bidx_cap) { bidx_cap = (bidx_n + n) * 2 + 4096; bidx = (uint32_t*)realloc(bidx, bidx_cap * 4); }
        build_vertices(&p, &vl, NULL, bv + bv_n * stride_f, stride_f, count);
        uint32_t base = (uint32_t)bv_n;
        uint32_t* idst = bidx + bidx_n;
        size_t o = 0;
        switch (prim) {
        case 0: for (uint32_t i = 0; i + 3 < (uint32_t)count; i += 4) { uint32_t b = base + i; idst[o++] = b; idst[o++] = b + 1; idst[o++] = b + 2; idst[o++] = b; idst[o++] = b + 2; idst[o++] = b + 3; } break;
        case 2: for (uint32_t i = 0; i + 2 < (uint32_t)count; i += 3) { uint32_t b = base + i; idst[o++] = b; idst[o++] = b + 1; idst[o++] = b + 2; } break;
        case 3: for (uint32_t i = 0; i + 2 < (uint32_t)count; i++) { uint32_t b = base + i; if (i & 1) { idst[o++] = b + 1; idst[o++] = b; } else { idst[o++] = b; idst[o++] = b + 1; } idst[o++] = b + 2; } break;
        case 4: for (uint32_t i = 1; i + 1 < (uint32_t)count; i++) { idst[o++] = base; idst[o++] = base + i; idst[o++] = base + i + 1; } break;
        }
        bv_n += (size_t)count; bidx_n += o; b_nt = nt; b_mode = GL_TRIANGLES;
        t_build += PTK() - tv0;
        dc_issued++;
        if (no_batch) batch_flush();
        return;
    }

    if ((size_t)count > vbuf_cap) { vbuf_cap = (size_t)count * 2 + 64; vbuf = (RV*)realloc(vbuf, vbuf_cap * sizeof(RV)); }
    build_vertices(&p, &vl, vbuf, NULL, 0, count);
#ifdef PBR_VERTCHECK
    {
        static unsigned long long nchk, nbad; static RV* ref; static size_t refcap;
        if ((size_t)count > refcap) { refcap = (size_t)count * 2 + 64; ref = (RV*)realloc(ref, refcap * sizeof(RV)); }
        const uint8_t* q = data;
        for (int i = 0; i < count; i++) { int pm; build_vertex_old(&q, vat, &ref[i], &pm); }
        for (int i = 0; i < count; i++) {
            nchk++;
            if (memcmp(&ref[i], &vbuf[i], sizeof(RV))) {
                if (nbad++ < 12) { const float* f1 = (const float*)&ref[i]; const float* f2 = (const float*)&vbuf[i]; int k; for (k = 0; k < (int)(sizeof(RV) / 4); k++) if (memcmp(&f1[k], &f2[k], 4)) break;
                    hle_log("[vertcheck] DIFFERENCE sommet %d/%d champ %d : ancien %g nouveau %g | clip ancien %g %g %g %g nouveau %g %g %g %g | vc ortho=%d kx=%g ox=%g A=%g B=%g xf_ver=%u vat=%d prim=%d\n", i, count, k, f1[k], f2[k], f1[0], f1[1], f1[2], f1[3], f2[0], f2[1], f2[2], f2[3], vc.ortho, vc.kx, vc.ox, vc.A, vc.B, gx.xf_ver, vat, prim); }
            }
        }
        static unsigned long long lastlog; if (nchk - lastlog > 2000000) { lastlog = nchk; hle_log("[vertcheck] %llu sommets compares, %llu differences\n", nchk, nbad); }
    }
#endif
    /* indices du dessin (relatifs au premier sommet du dessin) */
    size_t need = (size_t)count * 6 + 8;
    static uint32_t* tidx; static size_t tidx_cap;
    if (need > tidx_cap) { tidx_cap = need * 2; tidx = (uint32_t*)realloc(tidx, tidx_cap * 4); }
    size_t n = 0; GLenum mode = GL_TRIANGLES;
    switch (prim) {
    case 0: for (int i = 0; i + 3 < count; i += 4) { tidx[n++] = (uint32_t)i; tidx[n++] = (uint32_t)i + 1; tidx[n++] = (uint32_t)i + 2; tidx[n++] = (uint32_t)i; tidx[n++] = (uint32_t)i + 2; tidx[n++] = (uint32_t)i + 3; } break;
    case 2: for (int i = 0; i + 2 < count; i += 3) { tidx[n++] = (uint32_t)i; tidx[n++] = (uint32_t)i + 1; tidx[n++] = (uint32_t)i + 2; } break;
    case 3: for (int i = 0; i + 2 < count; i++) { if (i & 1) { tidx[n++] = (uint32_t)i + 1; tidx[n++] = (uint32_t)i; } else { tidx[n++] = (uint32_t)i; tidx[n++] = (uint32_t)i + 1; } tidx[n++] = (uint32_t)i + 2; } break;
    case 4: for (int i = 1; i + 1 < count; i++) { tidx[n++] = 0; tidx[n++] = (uint32_t)i; tidx[n++] = (uint32_t)i + 1; } break;
    case 5: case 6: case 7: n = (size_t)expand_lines(prim, &count, tidx, (int)((gx.bp[0x00] >> 14) & 3)); break;
    default: return;
    }
    if (!n) { dc_notri++; return; }
    uint64_t tg = PTK();
    t_build += tg - tb;
    if (__builtin_expect(aud_on != 0, 0)) { if (aud_on < 0) aud_on = getenv("PBR_GXAUDIT") != NULL; if (aud_on) aud_draw(prim, nst, vat); }
    if (__builtin_expect(zlog_on != 0, 0)) { if (zlog_on < 0) zlog_on = getenv("PBR_ZLOG") != NULL; if (zlog_on) zlog_draw(prim, nst); }
    {
        batch_flush();
        Prog* pr = get_program(nst);
        if (!pr) { dc_noprog++; return; }
        apply_state(pr, nst);
        last.valid = 0;
    }
    {
        if (ta >= 0 || (tf >= 0 && (long long)frame_no == tf)) for (int u = 0; u < 8; u++) {
            uint32_t ad = (gx.bp[(u < 4 ? 0x94 : 0xB4) + (u & 3)] & 0xFFFFFF) << 5;
            if (!(tf >= 0 && (long long)frame_no == tf && u == 0) && ad != (uint32_t)ta) continue;
            if (tf >= 0 && (long long)frame_no == tf) hle_log("[textrace] tex1 %08X img1 %06X mode1 %06X%c", (gx.bp[0x95] & 0xFFFFFF) << 5, gx.bp[0x89], gx.bp[0x81], 10), hle_log("[textrace] tex0 %08X vp %.1f %.1f %.1f %.1f %.1f %.1f proj %g %g %g %g %g %g o%u sco %05X%c", ad,
                    xff(0x101A), xff(0x101B), xff(0x101C), xff(0x101D), xff(0x101E), xff(0x101F), xff(0x1020), xff(0x1021), xff(0x1022), xff(0x1023), xff(0x1024), xff(0x1025), gx.xf[0x1026] & 1, gx.bp[0x59], 10);
            if (tf >= 0 && (long long)frame_no == tf) { uint32_t pm = (gx.xf[0x1018] & 0x3F) * 4;
                hle_log("[textrace] pmtx %u : %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f%c", pm / 4, xff(pm), xff(pm + 1), xff(pm + 2), xff(pm + 3), xff(pm + 4), xff(pm + 5), xff(pm + 6), xff(pm + 7), xff(pm + 8), xff(pm + 9), xff(pm + 10), xff(pm + 11), 10); }
            static int nlog; static int ncap = -1; if (ncap < 0) { const char* e = getenv("PBR_TRACECAP"); ncap = e ? atoi(e) : 3000; } if (nlog++ > ncap) break;
            hle_log("[textrace] image %llu unite %d prim %d n=%d nst=%d blend=%06X z=%06X acmp=%06X genmode=%06X cmask=%06X | c0 %.3f %.3f %.3f %.3f clip %.3f %.3f %.3f %.3f t0 %.3f %.3f %.3f\n",
                    (unsigned long long)frame_no, u, prim, count, nst, gx.bp[0x41], gx.bp[0x40], gx.bp[0xF3], gx.bp[0x00], gx.bp[0x42],
                    vbuf[0].c0[0], vbuf[0].c0[1], vbuf[0].c0[2], vbuf[0].c0[3], vbuf[0].clip[0], vbuf[0].clip[1], vbuf[0].clip[2], vbuf[0].clip[3], vbuf[0].t[0][0], vbuf[0].t[0][1], vbuf[0].t[0][2]);
            for (int s = 0; s < nst; s++) hle_log("[textrace]   etage %d : C=%06X A=%06X ordre=%06X ksel=%06X\n", s, gx.bp[0xC0 + 2 * s], gx.bp[0xC1 + 2 * s], gx.bp[0x28 + s / 2], gx.bp[0xF6 + s / 2]);
            hle_log("[textrace]   konst %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f ; reg0 %.3f %.3f %.3f %.3f ; tex mode %06X image %06X\n", tev_konst[0][0], tev_konst[0][1], tev_konst[0][2], tev_konst[0][3],
                    tev_konst[1][0], tev_konst[1][1], tev_konst[1][2], tev_konst[1][3], tev_reg[0][0], tev_reg[0][1], tev_reg[0][2], tev_reg[0][3], gx.bp[(u < 4 ? 0x80 : 0xA0) + (u & 3)], gx.bp[(u < 4 ? 0x88 : 0xA8) + (u & 3)]);
            break;
        }
    }
    int probe = 0, ppx = 0, ppy = 0; float pdz = 0;
    if (probe_tex >= 0 && count > 0 && (long long)((gx.bp[0x94] & 0xFFFFFF) << 5) == probe_tex) {
        static int nprobe; if (nprobe++ < 60) {
            float sx = 0, sy = 0, sz = 0; for (int i = 0; i < count; i++) { float w = vbuf[i].clip[3]; if (w == 0) w = 1e-6f; sx += vbuf[i].clip[0] / w; sy += vbuf[i].clip[1] / w; sz += vbuf[i].clip[2] / w; }
            sx /= count; sy /= count; sz /= count;
            ppx = (int)((sx + 1) * 0.5f * SW); ppy = (int)((sy + 1) * 0.5f * SH); pdz = (sz + 1) * 0.5f;
            if (ppx >= 0 && ppx < SW && ppy >= 0 && ppy < SH) probe = 1;
        }
    }
    if (probe) {
        batch_flush(); glFinish();
        uint8_t px[4]; float dz = -1;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(ppx, ppy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); glReadPixels(ppx, ppy, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &dz);
        hle_log("[probe] image %llu avant : pixel %d,%d rgba %u %u %u %u profondeur %.6f ; sommets profondeur %.6f n=%d c0 %.3f %.3f %.3f %.3f blend=%06X z=%06X genmode=%06X cmask=%06X\n", (unsigned long long)frame_no, ppx, ppy,
                px[0], px[1], px[2], px[3], dz, pdz, count, vbuf[0].c0[0], vbuf[0].c0[1], vbuf[0].c0[2], vbuf[0].c0[3], gx.bp[0x41], gx.bp[0x40], gx.bp[0x00], gx.bp[0x42]);
    }
    if (bidx_n && (nt != b_nt || mode != b_mode || bv_n + (size_t)count > BATCH_MAX_VERTS || bidx_n + n > BATCH_MAX_IDX)) batch_flush();
    if ((bv_n + (size_t)count) * stride_f > bv_cap) { bv_cap = (bv_n + (size_t)count) * stride_f * 2 + 4096; bv = (float*)realloc(bv, bv_cap * 4); }
    if (bidx_n + n > bidx_cap) { bidx_cap = (bidx_n + n) * 2 + 4096; bidx = (uint32_t*)realloc(bidx, bidx_cap * 4); }
    for (int i = 0; i < count; i++) {
        memcpy(bv + (bv_n + (size_t)i) * stride_f, &vbuf[i], stride_f * 4);
    }
    for (size_t k = 0; k < n; k++) bidx[bidx_n + k] = (uint32_t)bv_n + tidx[k];
    bv_n += (size_t)count; bidx_n += n; b_nt = nt; b_mode = mode;
    if (probe) {
        batch_flush(); glFinish();
        uint8_t px[4]; float dz = -1;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(ppx, ppy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); glReadPixels(ppx, ppy, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &dz);
        hle_log("[probe]   apres : rgba %u %u %u %u profondeur %.6f\n", px[0], px[1], px[2], px[3], dz);
    }
    {   /* PBR_BISECT=image : pour cette image, vide le tampon après chaque dessin et journalise les changements de luminance de l'EFB (recherche du dessin qui rend l'écran noir) */
        static long long bis = -2; if (bis == -2) { const char* e = getenv("PBR_BISECT"); bis = e ? atoll(e) : -1; }
        static unsigned dn; static long long lastlum = -1; static long long bisn = -1; if (bisn < 0) { const char* e = getenv("PBR_BISECT_N"); bisn = e ? atoll(e) : 6; }
        if (bis >= 0 && (long long)frame_no >= bis && (long long)frame_no < bis + bisn) {
            batch_flush(); glFinish();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
            unsigned long long sum = 0; unsigned cnt = 0; uint8_t px[4];
            for (int yy = 30; yy < EFB_H; yy += 60) for (int xx = 30; xx < EFB_W; xx += 60) { glReadPixels(xx, yy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); sum += (unsigned)px[0] + px[1] + px[2]; cnt++; }
            long long lum = (long long)(sum / (3ull * cnt));
            dn++;
            if ((lum - lastlum > 4 || lastlum - lum > 4 || dn < 4) && dn < 100000)
                hle_log("[bisect] image %llu dessin %u : prim %d vat %d n=%d etapes TEV=%d blend=%06X z=%06X genmode=%06X tex0=%06X/%06X luminance %lld (avant %lld)\n", (unsigned long long)frame_no, dn, prim, vat, count, nst,
                        gx.bp[0x41], gx.bp[0x40], gx.bp[0x00], gx.bp[0x88], gx.bp[0x94], lum, lastlum);
            lastlum = lum;
        } else dn = 0;
    }
    dc_issued++;
    batch_flush();
    t_gl += PTK() - tg;
}

/* ======================================================================== BP : copies EFB, TLUT, registres TEV */

static void clear_efb(void) {
    gl_sync();
    uint32_t ar = gx.bp[0x4F], gb = gx.bp[0x50], z = gx.bp[0x51], bl = gx.bp[0x41], zm = gx.bp[0x40];
    glBindFramebuffer(GL_FRAMEBUFFER, draw_efb_fbo());
    glDisable(GL_SCISSOR_TEST);
    glColorMask((bl >> 3) & 1, (bl >> 3) & 1, (bl >> 3) & 1, (bl >> 4) & 1);
    glDepthMask((zm >> 4) & 1);
    glClearColor((ar & 0xFF) / 255.0f, ((gb >> 8) & 0xFF) / 255.0f, (gb & 0xFF) / 255.0f, ((ar >> 8) & 0xFF) / 255.0f);
    glClearDepth(z / 16777215.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

/* Copie de la profondeur EFB vers une texture (formats GX Z8, Z16, Z24X8) : le jeu la relit ensuite comme texture I8 / IA8 / RGBA8. La profondeur
 * 24 bits est decoupee en octets (Z16 = 16 bits de poids fort : octet haut -> alpha, octet bas -> intensite, comme le decodage IA8). */
static void zcopy(GLuint dst_fbo, int x, int y, int w, int h, int tw, int th, int mode) {
    static GLuint prog, u_depth, u_src, u_mode;
    if (!prog) {
        const char* vs = "#version 330 core\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        const char* fs = "#version 330 core\nuniform sampler2D u_depth; uniform vec4 u_src; uniform int u_mode; out vec4 o;\n"
                         "void main(){ ivec2 p=ivec2(floor(u_src.xy+gl_FragCoord.xy*u_src.zw)); float d=texelFetch(u_depth,p,0).r; uint z=uint(d*16777215.0+0.5);\n"
                         " float b2=float((z>>16)&255u)/255.0, b1=float((z>>8)&255u)/255.0, b0=float(z&255u)/255.0;\n"
                         " if(u_mode==0) o=vec4(b1,b1,b1,b2); else if(u_mode==1) o=vec4(b2); else o=vec4(b2,b1,b0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        u_depth = (GLuint)glGetUniformLocation(prog, "u_depth"); u_src = (GLuint)glGetUniformLocation(prog, "u_src"); u_mode = (GLuint)glGetUniformLocation(prog, "u_mode");
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, tw, th);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, efb_depth);
    glUniform1i((GLint)u_depth, 0); glUniform1i((GLint)u_mode, mode);
    glUniform4f((GLint)u_src, (float)(x * g_scale), (float)((EFB_H - (y + h)) * g_scale), (float)(w * g_scale) / (float)tw, (float)(h * g_scale) / (float)th);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* Formats de copie EFB -> texture : le materiel convertit les pixels a l'ecriture (intensite Y = 16 + (66 R + 129 G + 25 B) / 256 si le bit
 * d'intensite est leve, sinon canal rouge ; quantification I4, IA4, RGB565, RGB5A3). Le jeu relit la texture avec le decodeur du format : cette
 * passe reproduit decode(encode(couleur)) sur le GPU. Sans elle une copie IA8 d'un fond noir donne S=T=0 au lieu de Y=16 : les decalages des
 * textures indirectes (matrice calibree pour annuler cette valeur de base) deplaceraient toute l'image. */
static GLuint conv_tex, conv_fbo; static int conv_w, conv_h;
static void conv_prepare(int tw, int th) {
    if (!conv_fbo) glGenFramebuffers(1, &conv_fbo);
    if (!conv_tex || tw > conv_w || th > conv_h) {
        if (tw > conv_w) conv_w = tw;
        if (th > conv_h) conv_h = th;
        if (!conv_tex) glGenTextures(1, &conv_tex);
        glBindTexture(GL_TEXTURE_2D, conv_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, conv_w, conv_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, conv_fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, conv_tex, 0);
    }
}
static void fmtconv(GLuint dst_fbo, int tw, int th, int rfmt, int inten) {
    static GLuint prog, u_src, u_fmt, u_int;
    if (!prog) {
        const char* vs = "#version 330 core\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        const char* fs = "#version 330 core\nuniform sampler2D u_src; uniform int u_fmt; uniform int u_int; out vec4 o;\n"
                         "void main(){ ivec4 p=ivec4(floor(texelFetch(u_src,ivec2(gl_FragCoord.xy),0)*255.0+0.5));\n"
                         " int Y=(u_int!=0) ? 16+(66*p.r+129*p.g+25*p.b)/256 : p.r; ivec4 q;\n"
                         " if(u_fmt==0){ int v=(Y>>4)*17; q=ivec4(v); }\n"
                         " else if(u_fmt==1){ q=ivec4(Y); }\n"
                         " else if(u_fmt==2){ int v=(Y>>4)*17; q=ivec4(v,v,v,(p.a>>4)*17); }\n"
                         " else if(u_fmt==3){ q=ivec4(Y,Y,Y,p.a); }\n"
                         " else if(u_fmt==4){ q=ivec4(((p.r>>3)*255)/31,((p.g>>2)*255)/63,((p.b>>3)*255)/31,255); }\n"
                         " else if(u_fmt==7){ q=ivec4(p.a); }\n"
                         " else if(u_fmt==8){ q=ivec4(p.r); }\n"
                         " else if(u_fmt==9){ q=ivec4(p.g); }\n"
                         " else if(u_fmt==10){ q=ivec4(p.b); }\n"
                         " else if(u_fmt==11){ q=ivec4(p.g,p.g,p.g,p.r); }\n"
                         " else if(u_fmt==12){ q=ivec4(p.b,p.b,p.b,p.g); }\n"
                         " else if(p.a>=224){ q=ivec4(((p.r>>3)*255)/31,((p.g>>3)*255)/31,((p.b>>3)*255)/31,255); }\n"
                         " else { q=ivec4((p.r>>4)*17,(p.g>>4)*17,(p.b>>4)*17,((p.a>>5)*255)/7); }\n"
                         " o=vec4(q)/255.0; }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        u_src = (GLuint)glGetUniformLocation(prog, "u_src"); u_fmt = (GLuint)glGetUniformLocation(prog, "u_fmt"); u_int = (GLuint)glGetUniformLocation(prog, "u_int");
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, tw, th);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, conv_tex);
    glUniform1i((GLint)u_src, 0); glUniform1i((GLint)u_fmt, rfmt); glUniform1i((GLint)u_int, inten);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void ssao_apply(int ex, int ey, int ew, int eh);
static void ssao_release(void);
static void flow_update(void);
static int xfb_aux_w, xfb_aux_h;
static void ensure_xfb_aux(void) {
    if (!xfb_prev_tex) {
        glGenTextures(1, &xfb_prev_tex); glGenFramebuffers(1, &xfb_prev_fbo);
        glGenTextures(1, &xfb_interp_tex); glGenFramebuffers(1, &xfb_interp_fbo);
    }
    if (xfb_aux_w != SW || xfb_aux_h != SH) {
        xfb_aux_w = SW; xfb_aux_h = SH;
        glBindTexture(GL_TEXTURE_2D, xfb_prev_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, xfb_prev_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, xfb_prev_tex, 0);
        glBindTexture(GL_TEXTURE_2D, xfb_interp_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, xfb_interp_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, xfb_interp_tex, 0);
        xfb_have_prev = 0;
    }
}
static void release_xfb_aux(void) {
    if (xfb_prev_fbo) { glDeleteFramebuffers(1, &xfb_prev_fbo); xfb_prev_fbo = 0; }
    if (xfb_prev_tex) { glDeleteTextures(1, &xfb_prev_tex); xfb_prev_tex = 0; }
    if (xfb_interp_fbo) { glDeleteFramebuffers(1, &xfb_interp_fbo); xfb_interp_fbo = 0; }
    if (xfb_interp_tex) { glDeleteTextures(1, &xfb_interp_tex); xfb_interp_tex = 0; }
    xfb_aux_w = xfb_aux_h = 0;
    xfb_have_prev = 0;
}

static void efb_copy(uint32_t val) {
    gl_sync();
    msaa_resolve();
    uint32_t tl = gx.bp[0x49], wh = gx.bp[0x4A];
    int x = (int)(tl & 0x3FF), y = (int)((tl >> 10) & 0x3FF), w = (int)(wh & 0x3FF) + 1, h = (int)((wh >> 10) & 0x3FF) + 1;
    int to_xfb = (val >> 14) & 1, clear = (val >> 11) & 1, half = (val >> 9) & 1;
    if (aud_on > 0) { dv_add(&dv_ysc, gx.bp[0x4E], to_xfb, 0, 0, 0, 0); dv_add(&dv_cpy, val & 0x7FFF, 0, 0, 0, 0, 0); if (to_xfb) aud.copy_xfb++; else { aud.copy_tex++; int fr = (int)((val >> 3) & 15); aud.copyfmt[(fr / 2 + (fr & 1) * 8) & 15]++; } }
    if (x + w > EFB_W) w = EFB_W - x;
    if (y + h > EFB_H) h = EFB_H - y;
    if (w <= 0 || h <= 0) { if (clear) clear_efb(); return; }
    { static int sq = -1; if (sq < 0) sq = getenv("PBR_SEQLOG") != NULL;   /* PBR_SEQLOG=1 : ordre des copies (avec PBR_TEXTRACE : ordre dessins/copies) */
      if (sq) hle_log("[seq] copie %s image %llu clear %d EFB %d,%d %dx%d\n", to_xfb ? "XFB" : "texture", (unsigned long long)frame_no, clear, x, y, w, h); }
    if (to_xfb) {   /* PBR_XFBDUMP=dossier + PBR_COPYFROM=image : contenu de l'EFB au moment de la copie vers l'XFB (diagnostic) */
        static const char* xd; static int xi, xn; static long long xf = -2;
        if (!xi) { xi = 1; xd = getenv("PBR_XFBDUMP"); const char* e = getenv("PBR_COPYFROM"); xf = e ? atoll(e) : 0; }
        if (xd && xn < 8 && (long long)frame_no >= xf) {
            int pw = w * g_scale, ph = h * g_scale; uint8_t* px = (uint8_t*)malloc((size_t)pw * ph * 4);
            if (px) {
                glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
                glReadPixels(x * g_scale, (EFB_H - (y + h)) * g_scale, pw, ph, GL_BGRA, GL_UNSIGNED_BYTE, px);
                char path[512]; snprintf(path, sizeof path, "%s\\x%02d_%llu.bmp", xd, xn++, (unsigned long long)frame_no);
                FILE* f = fopen(path, "wb");
                if (f) { uint32_t sz = 54 + (uint32_t)pw * ph * 4; uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40; memcpy(hd + 18, &pw, 4); memcpy(hd + 22, &ph, 4); hd[26] = 1; hd[28] = 32; fwrite(hd, 1, 54, f); fwrite(px, 1, (size_t)pw * ph * 4, f); fclose(f); }
                free(px);
            }
        }
    }
    if (to_xfb) {
        {   /* PBR_GXLOG=1 : état du rendu à chaque 120e image présentée et luminance de l'EFB avant la copie (diagnostic des écrans noirs) */
            static int lg = -1; if (lg < 0) lg = getenv("PBR_GXLOG") != NULL;
            static long long gfrom = -2; if (gfrom == -2) { const char* e = getenv("PBR_GXFROM"); gfrom = e ? atoll(e) : -1; }
            static unsigned long long last_issued; unsigned long long dnow = dc_issued - last_issued;
            if (lg && (((frame_no % 120) == 0) || (gfrom >= 0 && (long long)frame_no >= gfrom && (long long)frame_no < gfrom + 30))) {
                last_issued = dc_issued;
                glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
                unsigned long long sum = 0; unsigned n = 0; uint8_t px[4];
                for (int yy = 40; yy < EFB_H; yy += 100) for (int xx = 40; xx < EFB_W; xx += 100) { glReadPixels(xx, yy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); sum += (unsigned)px[0] + px[1] + px[2]; n++; }
                hle_log("[gxlog] image %llu : copie XFB %d,%d %dx%d clear=%d | blend=%06X z=%06X clearARGB=%06X/%06X scissor=%06X/%06X | luminance EFB=%llu | dessins emis depuis la copie precedente : %llu\n", (unsigned long long)frame_no, x, y, w, h, clear,
                        gx.bp[0x41], gx.bp[0x40], gx.bp[0x4F], gx.bp[0x50], gx.bp[0x20], gx.bp[0x21], n ? sum / (3ull * n) : 0, dnow);
            }
        }
        {
            extern int g_det;
            int need_aux = !g_det && (g_set.framegen > 0 || g_set.upscale == 5);
            if (need_aux) {
                ensure_xfb_aux();
                if (frame_no > 0 && xfb_w == w && xfb_h == h) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, xfb_fbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, xfb_prev_fbo);
                    glDisable(GL_SCISSOR_TEST);
                    glBlitFramebuffer(0, 0, w * g_scale, h * g_scale, 0, 0, w * g_scale, h * g_scale, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    xfb_have_prev = 1;
                } else {
                    xfb_have_prev = 0;
                }
            } else {
                if (xfb_prev_tex) release_xfb_aux();
                xfb_have_prev = 0;
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, xfb_fbo);
            glDisable(GL_SCISSOR_TEST);
            glBlitFramebuffer(x * g_scale, (EFB_H - (y + h)) * g_scale, (x + w) * g_scale, (EFB_H - y) * g_scale, 0, 0, w * g_scale, h * g_scale, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            xfb_w = w; xfb_h = h;
            if (!g_det && g_set.ssao > 0) ssao_apply(x, y, w, h);
            else ssao_release();
            {
                uint64_t now = host_now_us();
                if (xfb_last_us && now > xfb_last_us) {
                    uint64_t dt = now - xfb_last_us;
                    if (dt >= 8000 && dt <= 40000) xfb_dt_us = (xfb_dt_us * 3 + dt) / 4;
                }
                xfb_last_us = now;
            }
            if (need_aux && xfb_have_prev) flow_update();
            frame_ready = 1; frame_no++; tex_stamp++;
            tex_drain_dead();
            tex_evict_lru();
            if (tex_count >= (MAX_TEX * 7) / 8) tex_purge(0);
        }
    } else {
        int tw = half ? w / 2 : w, th = half ? h / 2 : h; if (tw < 1) tw = 1; if (th < 1) th = 1;
        uint32_t addr = (gx.bp[0x4B] & 0xFFFFFF) << 5;
        int fmtraw = (int)((val >> 3) & 15), rfmt = fmtraw / 2 + (fmtraw & 1) * 8;
        TexEntry* e = NULL;
        for (int j = tex_head[tex_bucket(addr, tw, th)]; j; j = tex_next[j - 1]) if (texes[j - 1].addr == addr && texes[j - 1].w == tw && texes[j - 1].h == th) { e = &texes[j - 1]; break; }
        if (!e) {
            if (tex_count >= MAX_TEX) tex_purge(0);
            e = &texes[tex_count++]; memset(e, 0, sizeof *e); e->addr = addr; e->w = tw; e->h = th; e->fmt = rfmt;
            tex_index_add(tex_count - 1);
            glGenTextures(1, &e->tex);
        }
        /* Copie de profondeur seulement si l'EFB est au format Z24 (règle du matériel, comme Dolphin) ; sinon les codes 9 et 11 sont les
         * copies couleur G8 et RG8. Le code 14 n'a pas de sens en couleur : toujours Z24X8. */
        int isz = (gx.bp[0x43] & 7) == 3;
        int zmode = rfmt == 14 ? 2 : !isz ? -1 : rfmt == 11 ? 0 : rfmt == 9 ? 1 : -1;   /* copie de profondeur : Z16 / Z8 / Z24X8 */
        /* Format de texture équivalent : A8/R8/G8/B8 se relisent en I8, RG8/GB8 en IA8 (A = premier canal). Sans cette correspondance, une
         * copie R8 (code 8) était rangée comme une texture C4 (format 8) et le jeu, qui la lit en I8, décodait la mémoire brute (nom de la
         * jauge de PV 3D rayé). */
        int tfmt = zmode == 0 ? 3 : zmode == 1 ? 1 : zmode == 2 ? 6 : (rfmt >= 7 && rfmt <= 10) ? 1 : (rfmt == 11 || rfmt == 12) ? 3 : rfmt;
        e->fmt = tfmt; e->tlut_off = 0; e->tlut_fmt = 0;   /* un Z16 est relu comme une texture IA8, un Z8 comme I8, un Z24X8 comme RGBA8 */
        if (rfmt == 11) { static int zc; if (zc++ < 6) hle_log("[zlog] copie Z16 addr=%08X %dx%d (EFB %d,%d %dx%d) demi=%d val=%05X zmode=%06X pixfmt=%X\n", addr, tw, th, x, y, w, h, half, (unsigned)val, gx.bp[0x40], gx.bp[0x43]); }
        { static int lg = -1; if (lg < 0) lg = getenv("PBR_COPYLOG") != NULL; if (lg) hle_log("[copie-texture] image %llu addr=%08X %dx%d (EFB %d,%d %dx%d) fmt=%d demi=%d pixfmt=%X clear=%06X/%06X\n", (unsigned long long)frame_no, addr, tw, th, x, y, w, h, rfmt, half, gx.bp[0x43], gx.bp[0x4F], gx.bp[0x50]); }
        {   /* PBR_COPYDUMP=dossier[:largeur] : écrit le contenu EFB copié (RGBA, avant conversion) en BMP 32 bits, pour le diagnostic */
            static const char* dir; static int init, n, onlyw;
            if (!init) { init = 1; dir = getenv("PBR_COPYDUMP"); if (dir) { const char* c2 = strrchr(dir, ':'); if (c2 && c2 > dir + 1) { onlyw = atoi(c2 + 1); static char d2[400]; snprintf(d2, sizeof d2, "%.*s", (int)(c2 - dir), dir); dir = d2; } } }
            static long long from = -2; if (from == -2) { const char* e = getenv("PBR_COPYFROM"); from = e ? atoll(e) : 0; }
            if (dir && n < 64 && (!onlyw || w == onlyw) && (long long)frame_no >= from) {
                int pw = w * g_scale, ph = h * g_scale; uint8_t* px = (uint8_t*)malloc((size_t)pw * ph * 4);
                if (px) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
                    glReadPixels(x * g_scale, (EFB_H - (y + h)) * g_scale, pw, ph, GL_BGRA, GL_UNSIGNED_BYTE, px);
                    char path[512]; snprintf(path, sizeof path, "%s\\c%02d_%08X_%dx%d_f%d_px%X.bmp", dir, n++, addr, w, h, rfmt, gx.bp[0x43] & 7);
                    FILE* f = fopen(path, "wb");
                    if (f) { uint32_t sz = 54 + (uint32_t)pw * ph * 4; uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40; memcpy(hd + 18, &pw, 4); memcpy(hd + 22, &ph, 4); hd[26] = 1; hd[28] = 32; fwrite(hd, 1, 54, f); fwrite(px, 1, (size_t)pw * ph * 4, f); fclose(f); }
                    free(px);
                }
            }
        }
        glBindTexture(GL_TEXTURE_2D, e->tex);
        if (e->alloc_w != tw || e->alloc_h != th || e->mips) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            e->alloc_w = tw; e->alloc_h = th; e->mips = 0;
            tex_set_bytes(e, tex_est_bytes(tw, th, 0));
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
        GLuint tmp_fbo = 0; (void)tmp_fbo;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, xfb_fbo);
        /* copie via FBO temporaire : lecture EFB -> texture */
        static GLuint copy_fbo;
        if (!copy_fbo) glGenFramebuffers(1, &copy_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copy_fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->tex, 0);
        glDisable(GL_SCISSOR_TEST);
        int conv = zmode < 0 && rfmt >= 0 && (rfmt <= 5 || (rfmt >= 7 && rfmt <= 12)) && !PBR_ENVF("PBR_NOFMTCONV");   /* conversion de format a l'ecriture de la copie (voir fmtconv) */
        if (conv) { conv_prepare(tw, th); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, conv_fbo); }
        if (zmode >= 0) zcopy(copy_fbo, x, y, w, h, tw, th, zmode);
        else glBlitFramebuffer(x * g_scale, (EFB_H - (y + h)) * g_scale, (x + w) * g_scale, (EFB_H - y) * g_scale, 0, 0, tw, th, GL_COLOR_BUFFER_BIT, (half || g_scale > 1) ? GL_LINEAR : GL_NEAREST);
        if (zmode < 0 && (gx.bp[0x43] & 7) != 1) { glColorMask(0, 0, 0, 1); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); }
        if (conv) fmtconv(copy_fbo, tw, th, rfmt, (int)((val >> 15) & 1));   /* format de pixel sans alpha (RGB8_Z24, RGB565_Z16...) : le materiel copie alpha = 0xFF */
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        e->is_copy = 1; e->checked = tex_stamp; e->last_frame = frame_no; e->wrap_s = -1;
        if (copy_encodable(tfmt)) pend_arm(e, addr, tfmt, tw, th, conv ? 0 : (int)((val >> 15) & 1));   /* texture deja convertie : pas de seconde conversion Y a la relecture */
        else e->hash = hash_mem(PPC_MEM(addr), tex_bytes(tfmt, tw, th));
    }
    if (clear) clear_efb();
}

void gxr_bp(uint32_t reg, uint32_t val) {
    if (!gl_ok) return;
    if (reg == 0x52) { efb_copy(val); return; }
    if (reg == 0x66) { gl_sync(); tex_stamp++; tex_invals++; return; }
    if (reg >= 0xE0 && reg <= 0xE7) {
        int i = (int)((reg - 0xE0) >> 1), konst = (val >> 23) & 1;
        float* dst = konst ? tev_konst[i] : tev_reg[i];
        if (konst) { if (reg & 1) { dst[2] = (val & 0xFF) / 255.0f; dst[1] = ((val >> 12) & 0xFF) / 255.0f; } else { dst[0] = (val & 0xFF) / 255.0f; dst[3] = ((val >> 12) & 0xFF) / 255.0f; } }
        else if (reg & 1) { dst[2] = sext11(val & 0x7FF) / 255.0f; dst[1] = sext11((val >> 12) & 0x7FF) / 255.0f; }
        else { dst[0] = sext11(val & 0x7FF) / 255.0f; dst[3] = sext11((val >> 12) & 0x7FF) / 255.0f; }
        return;
    }
    if (reg == 0x65) {                               /* chargement de TLUT : adresse dans 0x64 */
        gl_sync();
        /* Adresse physique sur 24 bits (<< 5), comme les adresses d'image de texture : un masque sur 21 bits perdait le bit de la MEM2
         * (0x1xxxxxxx) et les palettes placées en MEM2 étaient lues en MEM1 (faces des boutons du menu de Pokétopia noires, sans icône). */
        uint32_t src = (gx.bp[0x64] & 0xFFFFFF) << 5, off = val & 0x3FF, cnt = (val >> 10) & 0x7FF;
        for (uint32_t i = 0; i < cnt * 16 && i < 16384; i++) tlut_mem[(off * 256 + i) & (sizeof tlut_mem / 2 - 1)] = rd16(src + 2 * i);
        return;
    }
}


/* Signature de l'écran (dernière image copiée en XFB) : luminance moyenne de 32x24 cases, haut en bas ; sert aux scénarios réactifs (--auto, WAITIMG). */
int gxr_screen_sig(uint8_t* sig) {
    if (!gl_ok) return 0;
    gl_sync();
    int w = xfb_w * g_scale, h = xfb_h * g_scale; if (w <= 0 || h <= 0) return 0;
    uint8_t* px = (uint8_t*)malloc((size_t)w * h * 4); if (!px) return 0;
    GLint prev = 0; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, xfb_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev);
    for (int cy = 0; cy < 24; cy++) for (int cx = 0; cx < 32; cx++) {
        unsigned long long sum = 0; int n = 0;
        int y0 = cy * h / 24, y1 = (cy + 1) * h / 24, x0 = cx * w / 32, x1 = (cx + 1) * w / 32;
        for (int y = y0; y < y1; y += 2) for (int x = x0; x < x1; x += 2) {
            const uint8_t* q = px + ((size_t)(h - 1 - y) * w + x) * 4;   /* GL : ligne 0 = bas */
            sum += (unsigned)q[0] + q[1] + q[2]; n++;
        }
        sig[cy * 32 + cx] = (uint8_t)(n ? sum / (3ull * (unsigned)n) : 0);
    }
    free(px);
    return 1;
}

/* ======================================================================== présentation */

int gxr_frame_ready(void) { return frame_ready; }

/* ---- Réglages modifiables en direct (menu) : appliqués sur le fil qui présente, entre deux images. ---- */
static volatile int pend_scale, pend_aniso, pend_flag, pend_msaa = -1;
void gxr_request_quality(int scale, int aniso) { pend_scale = scale; pend_aniso = aniso; pend_flag = 1; }
void gxr_request_msaa(int samples) { pend_msaa = (samples == 2 || samples == 4 || samples == 8) ? samples : 0; pend_flag = 1; }
void gxr_force_redraw(void) { if (xfb_w > 0 && xfb_h > 0) frame_ready = 1; }   /* menu ouvert : l'image figée est redessinée */
void gxr_invalidate_state(void) { gl_epoch++; }
int gxr_can_interp(void) { return gl_ok && xfb_have_prev && xfb_w > 0 && xfb_h > 0 && xfb_prev_tex && xfb_interp_tex; }
uint64_t gxr_last_xfb_us(void) { return xfb_last_us; }
uint64_t gxr_xfb_dt_us(void) { return xfb_dt_us ? xfb_dt_us : 16667; }
float gxr_last_draw_ms(void) { return g_last_draw_ms; }
unsigned gxr_last_frame_draws(void) { return g_last_frame_dc; }

/* Redimensionne l'EFB et l'XFB ; l'image déjà copiée en XFB est conservée (agrandie ou réduite) pour que l'écran ne clignote pas. */
static void resize_targets(int ns) {
    gl_sync();
    int ow = xfb_w * g_scale, oh = xfb_h * g_scale;
    GLuint tmp = 0, tf = 0;
    if (ow > 0 && oh > 0) {
        glGenTextures(1, &tmp); glBindTexture(GL_TEXTURE_2D, tmp);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glGenFramebuffers(1, &tf); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, tf);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, xfb_fbo);
        glBlitFramebuffer(0, 0, ow, oh, 0, 0, ow, oh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    int old = g_scale; g_scale = ns;
    glBindTexture(GL_TEXTURE_2D, efb_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, efb_depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, SW, SH, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
    glBindTexture(GL_TEXTURE_2D, xfb_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (tmp) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, tf); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, xfb_fbo);
        glBlitFramebuffer(0, 0, ow, oh, 0, 0, xfb_w * ns, xfb_h * ns, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &tf); glDeleteTextures(1, &tmp);
    }
    xfb_have_prev = 0;
    msaa_rebuild();
    hle_log("[gx] resolution interne %dx -> %dx (EFB %dx%d)%s\n", old, ns, SW, SH, glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE ? "" : " ECHEC FBO");
    gl_epoch++;
}

void gxr_apply_pending(void) {
    if (!pend_flag) return;
    pend_flag = 0;
    int ns = pend_scale < 1 ? g_scale : pend_scale > 8 ? 8 : pend_scale;
    int na = pend_aniso < 0 ? g_aniso : pend_aniso > 16 ? 16 : pend_aniso;
    if (pend_msaa >= 0 && pend_msaa != g_msaa) {
        g_msaa = pend_msaa;
        pend_msaa = -1;
        msaa_rebuild();
        gl_epoch++;
    }
    if (na != g_aniso) {
        int redecode = !na || !g_aniso;   /* les mipmaps n'existent que si l'anisotropie était active au décodage */
        g_aniso = na;
        for (int i = 0; i < tex_count; i++) {
            texes[i].wrap_s = -1;
            if (redecode && !texes[i].is_copy) { texes[i].hash = 0; texes[i].checked = 0; }
        }
        hle_log("[gx] anisotrope %d (%d textures a rafraichir)\n", na, redecode ? tex_count : 0);
        gl_epoch++;
    }
    if (ns != g_scale) resize_targets(ns);
}

/* Mise à l'échelle finale : 0 = bilinéaire, 1 = AMD FSR 1 (EASU+RCAS), 2 = NVIDIA NIS, 3 = AMD CAS, 4 = Qualcomm SGSR v1, 5 = Temporal TSR, 6 = Lanczos-3. */
#include "fsr1_glsl.h"
#include "postfx_glsl.h"
static volatile int g_upscale, g_sharp_idx = 2;
void gxr_set_upscale(int mode, int sharp) { g_upscale = mode < 0 ? 0 : mode > 6 ? 6 : mode; g_sharp_idx = sharp < 0 ? 0 : sharp > 4 ? 4 : sharp; }

/* ---- SSAO (ombres de contact 3D depuis efb_depth) ---- */
static GLuint ssao_fbo, ssao_tmp; static int ssao_tw, ssao_th;
static void ssao_release(void) {
    if (ssao_fbo) { glDeleteFramebuffers(1, &ssao_fbo); ssao_fbo = 0; }
    if (ssao_tmp) { glDeleteTextures(1, &ssao_tmp); ssao_tmp = 0; }
    ssao_tw = ssao_th = 0;
}
static void ssao_apply(int ex, int ey, int ew, int eh) {
    static GLuint prog; static int bad;
    static GLint u_inv, u_uvmax, u_dep_org, u_str;
    int pw = ew * g_scale, ph = eh * g_scale;
    if (bad || pw <= 0 || ph <= 0) return;
    if (!prog) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, SSAO_FS);
        if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); bad = 1; return; }
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(prog); prog = 0; bad = 1; return; }
        u_inv = glGetUniformLocation(prog, "u_inv"); u_uvmax = glGetUniformLocation(prog, "u_uvmax");
        u_dep_org = glGetUniformLocation(prog, "u_dep_org"); u_str = glGetUniformLocation(prog, "u_str");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_col"), 0); glUniform1i(glGetUniformLocation(prog, "u_dep"), 1);
    }
    if (!ssao_fbo) { glGenFramebuffers(1, &ssao_fbo); glGenTextures(1, &ssao_tmp); }
    if (ssao_tw != SW || ssao_th != SH) {
        ssao_tw = SW; ssao_th = SH;
        glBindTexture(GL_TEXTURE_2D, ssao_tmp);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, ssao_fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssao_tmp, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, ssao_fbo);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, pw, ph);
    glUseProgram(prog);
    glUniform2f(u_inv, 1.0f / (float)SW, 1.0f / (float)SH);
    glUniform2f(u_uvmax, (float)ew / (float)EFB_W, (float)eh / (float)EFB_H);
    glUniform2f(u_dep_org, (float)ex / (float)EFB_W, (float)(EFB_H - (ey + eh)) / (float)EFB_H);
    glUniform1f(u_str, g_set.ssao >= 2 ? 0.52f : 0.28f);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, xfb_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, efb_depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ssao_fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, xfb_fbo);
    glBlitFramebuffer(0, 0, pw, ph, 0, 0, pw, ph, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl_epoch++;
}

/* ---- Flux optique GPU (quart de résolution 160x132, RG16F/RGBA16F) : alimente la génération d'images > 60 i/s et le TSR ---- */
#define FLOW_W 160
#define FLOW_H 132
static GLuint flow_fbo_raw, flow_tex_raw, flow_fbo, flow_tex;
static GLuint flow_est_prog, flow_sm_prog, flow_warp_prog;
static GLint fl_uvmax, fl_step, fl_rad, fs_inv, fw_uvmax, fw_alpha, fw_cut;
static int flow_ready, flow_bad, flow_cut;
static void flow_init(void) {
    if (flow_ready || flow_bad) return;
    const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
    GLuint v = compile(GL_VERTEX_SHADER, vs);
    GLuint fe = compile(GL_FRAGMENT_SHADER, FLOW_EST_FS), fs = compile(GL_FRAGMENT_SHADER, FLOW_SMOOTH_FS), fw = compile(GL_FRAGMENT_SHADER, FLOW_WARP_FS);
    if (!v || !fe || !fs || !fw) { if (v) glDeleteShader(v); if (fe) glDeleteShader(fe); if (fs) glDeleteShader(fs); if (fw) glDeleteShader(fw); flow_bad = 1; hle_log("[flow] shaders flux optique indisponibles\n"); return; }
    flow_est_prog = glCreateProgram(); glAttachShader(flow_est_prog, v); glAttachShader(flow_est_prog, fe); glLinkProgram(flow_est_prog);
    flow_sm_prog = glCreateProgram(); glAttachShader(flow_sm_prog, v); glAttachShader(flow_sm_prog, fs); glLinkProgram(flow_sm_prog);
    flow_warp_prog = glCreateProgram(); glAttachShader(flow_warp_prog, v); glAttachShader(flow_warp_prog, fw); glLinkProgram(flow_warp_prog);
    glDeleteShader(v); glDeleteShader(fe); glDeleteShader(fs); glDeleteShader(fw);
    GLint ok1 = 0, ok2 = 0, ok3 = 0;
    glGetProgramiv(flow_est_prog, GL_LINK_STATUS, &ok1); glGetProgramiv(flow_sm_prog, GL_LINK_STATUS, &ok2); glGetProgramiv(flow_warp_prog, GL_LINK_STATUS, &ok3);
    if (!ok1 || !ok2 || !ok3) { flow_bad = 1; hle_log("[flow] edition de liens flux optique echouee\n"); return; }
    fl_uvmax = glGetUniformLocation(flow_est_prog, "u_uvmax"); fl_step = glGetUniformLocation(flow_est_prog, "u_step"); fl_rad = glGetUniformLocation(flow_est_prog, "u_rad");
    glUseProgram(flow_est_prog); glUniform1i(glGetUniformLocation(flow_est_prog, "u_prev"), 0); glUniform1i(glGetUniformLocation(flow_est_prog, "u_curr"), 1);
    fs_inv = glGetUniformLocation(flow_sm_prog, "u_inv");
    glUseProgram(flow_sm_prog); glUniform1i(glGetUniformLocation(flow_sm_prog, "u_flow"), 0);
    fw_uvmax = glGetUniformLocation(flow_warp_prog, "u_uvmax"); fw_alpha = glGetUniformLocation(flow_warp_prog, "u_alpha"); fw_cut = glGetUniformLocation(flow_warp_prog, "u_cut");
    glUseProgram(flow_warp_prog); glUniform1i(glGetUniformLocation(flow_warp_prog, "u_prev"), 0); glUniform1i(glGetUniformLocation(flow_warp_prog, "u_curr"), 1); glUniform1i(glGetUniformLocation(flow_warp_prog, "u_flow"), 2);
    glGenTextures(1, &flow_tex_raw); glBindTexture(GL_TEXTURE_2D, flow_tex_raw);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, FLOW_W, FLOW_H, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &flow_fbo_raw); glBindFramebuffer(GL_FRAMEBUFFER, flow_fbo_raw);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, flow_tex_raw, 0);
    glGenTextures(1, &flow_tex); glBindTexture(GL_TEXTURE_2D, flow_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, FLOW_W, FLOW_H, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &flow_fbo); glBindFramebuffer(GL_FRAMEBUFFER, flow_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, flow_tex, 0);
    flow_ready = 1;
}
static void flow_update(void) {
    flow_init();
    if (!flow_ready || !xfb_have_prev) return;
    float ux = (float)xfb_w / (float)EFB_W, uy = (float)xfb_h / (float)EFB_H;
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, flow_fbo_raw);
    glViewport(0, 0, FLOW_W, FLOW_H);
    glUseProgram(flow_est_prog);
    glUniform2f(fl_uvmax, ux, uy);
    glUniform2f(fl_step, ux / (float)FLOW_W, uy / (float)FLOW_H);
    glUniform1i(fl_rad, g_set.framegen >= 2 ? 6 : 4);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, xfb_prev_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, xfb_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    /* Passe 2 : filtrage bilatéral 3x3 du champ de vecteurs */
    glBindFramebuffer(GL_FRAMEBUFFER, flow_fbo);
    glViewport(0, 0, FLOW_W, FLOW_H);
    glUseProgram(flow_sm_prog);
    glUniform2f(fs_inv, 1.0f / (float)FLOW_W, 1.0f / (float)FLOW_H);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, flow_tex_raw);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    /* Détecteur rapide de coupure de scène : échantillonne 4x3 points du canal d'erreur de flux */
    {
        float pts[4]; float sum_err = 0.0f; int cnt = 0;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, flow_fbo); glReadBuffer(GL_COLOR_ATTACHMENT0);
        for (int gy = 22; gy < FLOW_H; gy += 36) for (int gx = 20; gx < FLOW_W; gx += 40) {
            glReadPixels(gx, gy, 1, 1, GL_RGBA, GL_FLOAT, pts);
            sum_err += pts[2]; cnt++;
        }
        flow_cut = (cnt > 0 && (sum_err / (float)cnt) > 0.16f) ? 1 : 0;
    }
    gl_epoch++;
}

static GLuint fsr_fbo, fsr_tex; static int fsr_tw, fsr_th;
static void fsr_release(void) {
    if (fsr_fbo) { glDeleteFramebuffers(1, &fsr_fbo); fsr_fbo = 0; }
    if (fsr_tex) { glDeleteTextures(1, &fsr_tex); fsr_tex = 0; }
    fsr_tw = fsr_th = 0;
}
static int fsr_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint pe, pr; static int bad;
    static GLint e_c0, e_c1, e_c2, e_c3, e_org, r_sharp, r_org;
    if (bad) return 0;
    if (!pe) {
        const char* vs = "#version 330 core\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), fe = compile(GL_FRAGMENT_SHADER, FSR1_EASU_FS), fr = compile(GL_FRAGMENT_SHADER, FSR1_RCAS_FS);
        if (!v || !fe || !fr) { if (v) glDeleteShader(v); if (fe) glDeleteShader(fe); if (fr) glDeleteShader(fr); bad = 1; hle_log("[fsr] shaders indisponibles : mise a l'echelle bilineaire\n"); return 0; }
        pe = glCreateProgram(); glAttachShader(pe, v); glAttachShader(pe, fe); glLinkProgram(pe);
        pr = glCreateProgram(); glAttachShader(pr, v); glAttachShader(pr, fr); glLinkProgram(pr);
        glDeleteShader(v); glDeleteShader(fe); glDeleteShader(fr);
        { GLint okE = 0, okR = 0; glGetProgramiv(pe, GL_LINK_STATUS, &okE); glGetProgramiv(pr, GL_LINK_STATUS, &okR);
          if (!okE || !okR) { char lg[1024] = ""; glGetProgramInfoLog(okE ? pr : pe, sizeof lg, NULL, lg); hle_log("[fsr] edition de liens : %s", lg); glDeleteProgram(pe); glDeleteProgram(pr); pe = pr = 0; bad = 1; return 0; } }
        e_c0 = glGetUniformLocation(pe, "u_con0"); e_c1 = glGetUniformLocation(pe, "u_con1"); e_c2 = glGetUniformLocation(pe, "u_con2"); e_c3 = glGetUniformLocation(pe, "u_con3");
        e_org = glGetUniformLocation(pe, "u_org"); r_sharp = glGetUniformLocation(pr, "u_sharp"); r_org = glGetUniformLocation(pr, "u_org");
        glUseProgram(pe); glUniform1i(glGetUniformLocation(pe, "u_tex"), 0);
        glUseProgram(pr); glUniform1i(glGetUniformLocation(pr, "u_tex"), 0);
    }
    if (!fsr_fbo) { glGenFramebuffers(1, &fsr_fbo); glGenTextures(1, &fsr_tex); }
    if (fsr_tw != dw || fsr_th != dh) {   /* image intermédiaire EASU à la taille d'affichage */
        fsr_tw = dw; fsr_th = dh;
        glBindTexture(GL_TEXTURE_2D, fsr_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, fsr_fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fsr_tex, 0);
    }
    GLint isw = 0, ish = 0;
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);   /* texture complète (sans mipmaps) : sinon texelFetch renvoie 0 */
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &isw); glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &ish);
    float ivw = (float)(xfb_w * g_scale), ivh = (float)(xfb_h * g_scale);
    if (isw <= 0 || ish <= 0) return 0;
    /* FsrEasuCon (ffx_fsr1.h) */
    float c0[4] = { ivw / dw, ivh / dh, 0.5f * ivw / dw - 0.5f, 0.5f * ivh / dh - 0.5f };
    float c1[4] = { 1.0f / isw, 1.0f / ish, 1.0f / isw, -1.0f / ish };
    float c2[4] = { -1.0f / isw, 2.0f / ish, 1.0f / isw, 2.0f / ish };
    float c3[4] = { 0.0f, 4.0f / ish, 0.0f, 0.0f };
    glBindFramebuffer(GL_FRAMEBUFFER, fsr_fbo);
    glViewport(0, 0, dw, dh);
    glUseProgram(pe);
    glUniform4fv(e_c0, 1, c0); glUniform4fv(e_c1, 1, c1); glUniform4fv(e_c2, 1, c2); glUniform4fv(e_c3, 1, c3); glUniform2f(e_org, 0.0f, 0.0f);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x0, y0, dw, dh);
    glUseProgram(pr);
    static const float stops[5] = { 0.0f, 0.2f, 0.5f, 1.0f, 2.0f };   /* netteté RCAS en crans (0 = maximale), FsrRcasCon : exp2(-crans) */
    glUniform1f(r_sharp, exp2f(-stops[g_sharp_idx])); glUniform2f(r_org, (float)x0, (float)y0);
    glBindTexture(GL_TEXTURE_2D, fsr_tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}

/* NVIDIA Image Scaling (nis_glsl.h) : mise à l'échelle spatiale avec netteté, de 1x à 2x. Au-delà de 2x (limite de NIS), NIS produit une
 * image intermédiaire à 2x, agrandie ensuite en bilinéaire. Netteté : les 5 crans du réglage commun (0 = maximale) donnent 1 ; 0,75 ; 0,5 ;
 * 0,25 ; 0 sur le curseur de NIS. Paramètres calculés comme NVScalerUpdateConfig (NIS_Config.h), mode SDR. */
#include "nis_glsl.h"
static void nis_config(float sharpness, float k[10]) {
    float s = sharpness < 0 ? 0 : sharpness > 1 ? 1 : sharpness, sl = s - 0.5f;
    float MaxScale = sl >= 0 ? 1.25f : 1.75f, MinScale = sl >= 0 ? 1.25f : 1.0f, LimitScale = sl >= 0 ? 1.25f : 1.0f;
    float kSharpStrengthMin = fmaxf(0.0f, 0.4f + sl * MinScale * 1.2f), kSharpStrengthMax = 1.6f + sl * MaxScale * 1.8f;
    float kSharpLimitMin = fmaxf(0.1f, 0.14f + sl * LimitScale * 0.32f), kSharpLimitMax = 0.5f + sl * LimitScale * 0.6f;
    k[0] = 2 * 1127.f / 1024.f; k[1] = 64.0f / 1024.0f; k[2] = 2.0f; k[3] = 1.0f / (10.0f - 2.0f);
    k[4] = 0.45f; k[5] = 1.0f / (0.9f - 0.45f);
    k[6] = kSharpStrengthMin; k[7] = kSharpStrengthMax - kSharpStrengthMin; k[8] = kSharpLimitMin; k[9] = kSharpLimitMax - kSharpLimitMin;
}
static GLuint nis_fbo, nis_tex; static int nis_tw, nis_th;
static void nis_release(void) {
    if (nis_fbo) { glDeleteFramebuffers(1, &nis_fbo); nis_fbo = 0; }
    if (nis_tex) { glDeleteTextures(1, &nis_tex); nis_tex = 0; }
    nis_tw = nis_th = 0;
}
static int nis_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint pn, pc, coef; static int bad;
    static GLint n_org, n_scale, n_norm, n_imax, n_k, c_org, c_size;
    if (bad) return 0;
    if (!pn) {
        const char* vs = "#version 330 core\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        const char* fs = "#version 330 core\nuniform sampler2D u_tex; uniform vec2 u_org, u_size; out vec4 o;\n"
                         "void main(){ o=vec4(texture(u_tex,(gl_FragCoord.xy-u_org)/u_size).rgb,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), fn = compile(GL_FRAGMENT_SHADER, NIS_SCALER_FS), fc = compile(GL_FRAGMENT_SHADER, fs);
        if (!v || !fn || !fc) { if (v) glDeleteShader(v); if (fn) glDeleteShader(fn); if (fc) glDeleteShader(fc); bad = 1; hle_log("[nis] shaders indisponibles : mise a l'echelle bilineaire\n"); return 0; }
        pn = glCreateProgram(); glAttachShader(pn, v); glAttachShader(pn, fn); glLinkProgram(pn);
        pc = glCreateProgram(); glAttachShader(pc, v); glAttachShader(pc, fc); glLinkProgram(pc);
        glDeleteShader(v); glDeleteShader(fn); glDeleteShader(fc);
        { GLint ok1 = 0, ok2 = 0; glGetProgramiv(pn, GL_LINK_STATUS, &ok1); glGetProgramiv(pc, GL_LINK_STATUS, &ok2);
          if (!ok1 || !ok2) { char lg[1024] = ""; glGetProgramInfoLog(ok1 ? pc : pn, sizeof lg, NULL, lg); hle_log("[nis] edition de liens : %s", lg); glDeleteProgram(pn); glDeleteProgram(pc); pn = pc = 0; bad = 1; return 0; } }
        n_org = glGetUniformLocation(pn, "u_org"); n_scale = glGetUniformLocation(pn, "u_scale"); n_norm = glGetUniformLocation(pn, "u_norm");
        n_imax = glGetUniformLocation(pn, "u_imax"); n_k = glGetUniformLocation(pn, "u_k");
        c_org = glGetUniformLocation(pc, "u_org"); c_size = glGetUniformLocation(pc, "u_size");
        glUseProgram(pn); glUniform1i(glGetUniformLocation(pn, "u_tex"), 0); glUniform1i(glGetUniformLocation(pn, "u_coef"), 1);
        glUseProgram(pc); glUniform1i(glGetUniformLocation(pc, "u_tex"), 0);
        float cf[64][12];
        for (int ph = 0; ph < 64; ph++) for (int i = 0; i < 6; i++) { cf[ph][i] = NIS_COEF_SCALE[ph][i]; cf[ph][6 + i] = NIS_COEF_USM[ph][i]; }
        glGenTextures(1, &coef); glBindTexture(GL_TEXTURE_2D, coef);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 12, 64, 0, GL_RED, GL_FLOAT, cf);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    GLint isw = 0, ish = 0;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);   /* texture complète (sans mipmaps) */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &isw); glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &ish);
    int ivw = xfb_w * g_scale, ivh = xfb_h * g_scale;
    if (isw <= 0 || ish <= 0 || ivw <= 0 || ivh <= 0) return 0;
    int nw = dw < 2 * ivw ? dw : 2 * ivw, nh = dh < 2 * ivh ? dh : 2 * ivh, direct = nw == dw && nh == dh;
    if (!direct) {
        if (!nis_fbo) { glGenFramebuffers(1, &nis_fbo); glGenTextures(1, &nis_tex); }
        if (nis_tw != nw || nis_th != nh) {   /* image intermédiaire à 2x quand l'agrandissement dépasse la limite de NIS */
            nis_tw = nw; nis_th = nh;
            glBindTexture(GL_TEXTURE_2D, nis_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, nw, nh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, nis_fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, nis_tex, 0);
            glBindTexture(GL_TEXTURE_2D, src_tex);
        }
    } else if (nis_tex) {
        nis_release();
        glBindTexture(GL_TEXTURE_2D, src_tex);
    }
    static int k_sharp = -1; static float k[10];
    if (k_sharp != g_sharp_idx) { k_sharp = g_sharp_idx; nis_config(1.0f - 0.25f * (float)g_sharp_idx, k); }
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, coef); glActiveTexture(GL_TEXTURE0);
    glUseProgram(pn);
    glUniform2f(n_scale, (float)ivw / nw, (float)ivh / nh); glUniform2f(n_norm, 1.0f / isw, 1.0f / ish);
    glUniform2i(n_imax, ivw - 1, ivh - 1); glUniform1fv(n_k, 10, k);
    glBindVertexArray(vao);
    if (direct) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(x0, y0, dw, dh); glUniform2f(n_org, (float)x0, (float)y0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        return 1;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, nis_fbo); glViewport(0, 0, nw, nh); glUniform2f(n_org, 0.0f, 0.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(x0, y0, dw, dh);
    glUseProgram(pc); glUniform2f(c_org, (float)x0, (float)y0); glUniform2f(c_size, (float)dw, (float)dh);
    glBindTexture(GL_TEXTURE_2D, nis_tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}

/* ---- AMD FidelityFX CAS (upscale == 3) ---- */
static int cas_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint prog; static GLint u_scale, u_inv, u_sharp; static int bad;
    if (bad) return 0;
    if (!prog) {
        const char* vs = "#version 330 core\nuniform vec2 u_scale; out vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p*u_scale; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, CAS_FS);
        if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); bad = 1; return 0; }
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(prog); prog = 0; bad = 1; return 0; }
        u_scale = glGetUniformLocation(prog, "u_scale"); u_inv = glGetUniformLocation(prog, "u_inv"); u_sharp = glGetUniformLocation(prog, "u_sharp");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x0, y0, dw, dh);
    glUseProgram(prog);
    glUniform2f(u_scale, (float)xfb_w / (float)EFB_W, (float)xfb_h / (float)EFB_H);
    glUniform2f(u_inv, 1.0f / (float)SW, 1.0f / (float)SH);
    glUniform1f(u_sharp, 1.0f - 0.25f * (float)g_sharp_idx);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}

/* ---- Qualcomm Snapdragon GSR v1 (upscale == 4) ---- */
static int sgsr_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint prog; static GLint u_scale, u_src, u_inv, u_sharp; static int bad;
    if (bad) return 0;
    if (!prog) {
        const char* vs = "#version 330 core\nuniform vec2 u_scale; out vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p*u_scale; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, SGSR_FS);
        if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); bad = 1; return 0; }
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(prog); prog = 0; bad = 1; return 0; }
        u_scale = glGetUniformLocation(prog, "u_scale"); u_src = glGetUniformLocation(prog, "u_src");
        u_inv = glGetUniformLocation(prog, "u_inv"); u_sharp = glGetUniformLocation(prog, "u_sharp");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x0, y0, dw, dh);
    glUseProgram(prog);
    glUniform2f(u_scale, (float)xfb_w / (float)EFB_W, (float)xfb_h / (float)EFB_H);
    glUniform2f(u_src, (float)SW, (float)SH);
    glUniform2f(u_inv, 1.0f / (float)SW, 1.0f / (float)SH);
    glUniform1f(u_sharp, 1.0f - 0.25f * (float)g_sharp_idx);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}

/* ---- Temporal Super Resolution (upscale == 5 : reprojection temporelle par flux optique + clamping YCoCg) ---- */
static GLuint tsr_fbo[2], tsr_tex[2]; static int tsr_tw, tsr_th, tsr_have_hist;
static void tsr_release(void) {
    if (tsr_fbo[0] || tsr_fbo[1]) { glDeleteFramebuffers(2, tsr_fbo); tsr_fbo[0] = tsr_fbo[1] = 0; }
    if (tsr_tex[0] || tsr_tex[1]) { glDeleteTextures(2, tsr_tex); tsr_tex[0] = tsr_tex[1] = 0; }
    tsr_tw = tsr_th = tsr_have_hist = 0;
}
static int tsr_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint prog; static int cur_idx, bad;
    static GLint u_uvmax, u_inv, u_reset, u_sharp;
    if (bad) return 0;
    flow_init();
    if (!flow_ready) return 0;
    if (!prog) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, TSR_FS);
        if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); bad = 1; return 0; }
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(prog); prog = 0; bad = 1; return 0; }
        u_uvmax = glGetUniformLocation(prog, "u_uvmax"); u_inv = glGetUniformLocation(prog, "u_inv");
        u_reset = glGetUniformLocation(prog, "u_reset"); u_sharp = glGetUniformLocation(prog, "u_sharp");
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "u_curr"), 0);
        glUniform1i(glGetUniformLocation(prog, "u_hist"), 1);
        glUniform1i(glGetUniformLocation(prog, "u_flow"), 2);
    }
    if (!tsr_fbo[0]) { glGenFramebuffers(2, tsr_fbo); glGenTextures(2, tsr_tex); }
    if (tsr_tw != dw || tsr_th != dh) {
        tsr_tw = dw; tsr_th = dh; tsr_have_hist = 0;
        for (int i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, tsr_tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, tsr_fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tsr_tex[i], 0);
        }
    }
    int prev_idx = cur_idx ^ 1;
    glBindFramebuffer(GL_FRAMEBUFFER, tsr_fbo[cur_idx]);
    glViewport(0, 0, dw, dh);
    glUseProgram(prog);
    glUniform2f(u_uvmax, (float)xfb_w / (float)EFB_W, (float)xfb_h / (float)EFB_H);
    glUniform2f(u_inv, 1.0f / (float)SW, 1.0f / (float)SH);
    glUniform1f(u_reset, (!tsr_have_hist || flow_cut) ? 1.0f : 0.0f);
    glUniform1f(u_sharp, 1.0f - 0.25f * (float)g_sharp_idx);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, tsr_tex[prev_idx]);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, flow_tex);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, tsr_fbo[cur_idx]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, dw, dh, x0, y0, x0 + dw, y0 + dh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    tsr_have_hist = 1;
    cur_idx = prev_idx;
    return 1;
}

/* ---- Lanczos-3 (upscale == 6 : filtre sinc 3 lobes haute netteté avec anti-ringing) ---- */
static int lanczos_present(GLuint src_tex, int x0, int y0, int dw, int dh) {
    static GLuint prog; static GLint u_scale, u_src, u_inv, u_uvmax, u_sharp; static int bad;
    if (bad) return 0;
    if (!prog) {
        const char* vs = "#version 330 core\nuniform vec2 u_scale; out vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p*u_scale; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, LANCZOS_FS);
        if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); bad = 1; return 0; }
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(prog); prog = 0; bad = 1; return 0; }
        u_scale = glGetUniformLocation(prog, "u_scale"); u_src = glGetUniformLocation(prog, "u_src");
        u_inv = glGetUniformLocation(prog, "u_inv"); u_uvmax = glGetUniformLocation(prog, "u_uvmax");
        u_sharp = glGetUniformLocation(prog, "u_sharp");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x0, y0, dw, dh);
    glUseProgram(prog);
    float ux = (float)xfb_w / (float)EFB_W, uy = (float)xfb_h / (float)EFB_H;
    glUniform2f(u_scale, ux, uy);
    glUniform2f(u_src, (float)SW, (float)SH);
    glUniform2f(u_inv, 1.0f / (float)SW, 1.0f / (float)SH);
    glUniform2f(u_uvmax, ux, uy);
    glUniform1f(u_sharp, 1.0f - 0.25f * (float)g_sharp_idx);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}

/* Texture plein-écran partagée entre bloom_post, color_post, smaa_post et aa_post (évite 4 copies RGBA8 dw x dh simultanées). */
static GLuint post_copy_tex; static int post_copy_w, post_copy_h;
static GLuint post_copy_acquire(int x0, int y0, int dw, int dh, GLint filter) {
    if (!post_copy_tex) glGenTextures(1, &post_copy_tex);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, post_copy_tex);
    if (post_copy_w != dw || post_copy_h != dh) {
        post_copy_w = dw; post_copy_h = dh;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x0, y0, dw, dh);
    return post_copy_tex;
}
static void post_copy_release(void) {
    if (post_copy_tex) { glDeleteTextures(1, &post_copy_tex); post_copy_tex = 0; post_copy_w = post_copy_h = 0; }
}

/* ---- Bloom léger 2 passes (quart de résolution : zéro coût quand g_set.bloom == 0) ---- */
static GLuint bloom_btex[2], bloom_bfbo[2]; static int bloom_bw, bloom_bh;
static void bloom_release(void) {
    if (bloom_bfbo[0] || bloom_bfbo[1]) { glDeleteFramebuffers(2, bloom_bfbo); bloom_bfbo[0] = bloom_bfbo[1] = 0; }
    if (bloom_btex[0] || bloom_btex[1]) { glDeleteTextures(2, bloom_btex); bloom_btex[0] = bloom_btex[1] = 0; }
    bloom_bw = bloom_bh = 0;
}
static void bloom_post(int x0, int y0, int dw, int dh) {
    extern Settings g_set;
    if (g_set.bloom <= 0 || dw < 64 || dh < 64) { if (bloom_btex[0]) bloom_release(); return; }
    static GLuint p_ext, p_blur, p_comp;
    static GLint e_inv, e_thr, b_off, c_str;
    static int bad;
    if (bad) return;
    if (!p_ext) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), fe = compile(GL_FRAGMENT_SHADER, BLOOM_EXT_FS);
        GLuint fb = compile(GL_FRAGMENT_SHADER, BLOOM_BLUR_FS), fc = compile(GL_FRAGMENT_SHADER, BLOOM_COMP_FS);
        if (!v || !fe || !fb || !fc) { if (v) glDeleteShader(v); if (fe) glDeleteShader(fe); if (fb) glDeleteShader(fb); if (fc) glDeleteShader(fc); bad = 1; return; }
        p_ext = glCreateProgram(); glAttachShader(p_ext, v); glAttachShader(p_ext, fe); glLinkProgram(p_ext);
        p_blur = glCreateProgram(); glAttachShader(p_blur, v); glAttachShader(p_blur, fb); glLinkProgram(p_blur);
        p_comp = glCreateProgram(); glAttachShader(p_comp, v); glAttachShader(p_comp, fc); glLinkProgram(p_comp);
        glDeleteShader(v); glDeleteShader(fe); glDeleteShader(fb); glDeleteShader(fc);
        GLint o1 = 0, o2 = 0, o3 = 0;
        glGetProgramiv(p_ext, GL_LINK_STATUS, &o1); glGetProgramiv(p_blur, GL_LINK_STATUS, &o2); glGetProgramiv(p_comp, GL_LINK_STATUS, &o3);
        if (!o1 || !o2 || !o3) { glDeleteProgram(p_ext); glDeleteProgram(p_blur); glDeleteProgram(p_comp); p_ext = p_blur = p_comp = 0; bad = 1; return; }
        e_inv = glGetUniformLocation(p_ext, "u_inv"); e_thr = glGetUniformLocation(p_ext, "u_thr");
        b_off = glGetUniformLocation(p_blur, "u_off"); c_str = glGetUniformLocation(p_comp, "u_str");
        glUseProgram(p_ext); glUniform1i(glGetUniformLocation(p_ext, "u_tex"), 0);
        glUseProgram(p_blur); glUniform1i(glGetUniformLocation(p_blur, "u_tex"), 0);
        glUseProgram(p_comp); glUniform1i(glGetUniformLocation(p_comp, "u_tex"), 0); glUniform1i(glGetUniformLocation(p_comp, "u_bloom"), 1);
    }
    int nbw = dw / 4, nbh = dh / 4;
    if (!bloom_bfbo[0]) { glGenTextures(2, bloom_btex); glGenFramebuffers(2, bloom_bfbo); }
    if (bloom_bw != nbw || bloom_bh != nbh) {
        bloom_bw = nbw; bloom_bh = nbh;
        for (int i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, bloom_btex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bloom_bw, bloom_bh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, bloom_bfbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloom_btex[i], 0);
        }
    }
    GLuint src_tex = post_copy_acquire(x0, y0, dw, dh, GL_LINEAR);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, bloom_bfbo[0]); glViewport(0, 0, bloom_bw, bloom_bh);
    glUseProgram(p_ext);
    glUniform2f(e_inv, 1.0f / (float)dw, 1.0f / (float)dh);
    glUniform1f(e_thr, g_set.bloom >= 2 ? 0.68f : 0.78f);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    /* Flou séparable H puis V */
    glBindFramebuffer(GL_FRAMEBUFFER, bloom_bfbo[1]); glViewport(0, 0, bloom_bw, bloom_bh);
    glUseProgram(p_blur); glUniform2f(b_off, 1.5f / (float)bloom_bw, 0.0f);
    glBindTexture(GL_TEXTURE_2D, bloom_btex[0]); glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, bloom_bfbo[0]); glViewport(0, 0, bloom_bw, bloom_bh);
    glUniform2f(b_off, 0.0f, 1.5f / (float)bloom_bh);
    glBindTexture(GL_TEXTURE_2D, bloom_btex[1]); glDrawArrays(GL_TRIANGLES, 0, 3);
    /* Composition sur l'écran */
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(x0, y0, dw, dh);
    glUseProgram(p_comp); glUniform1f(c_str, g_set.bloom >= 2 ? 0.42f : 0.22f);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, bloom_btex[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
}

/* Vide les dessins fusionnés en attente vers l'EFB. À appeler avant tout changement de framebuffer hors du moteur : la présentation
 * (retrace VI) peut tomber au milieu du flux de dessins du jeu ; sans cela, les derniers dessins en attente (le curseur Poké Ball, dessiné
 * en fin d'image) étaient émis dans la fenêtre puis effacés, au lieu de l'EFB. */
void gxr_sync(void) { if (gl_ok) gl_sync(); }
/* Réglages d'image du joueur (luminosité, contraste, saturation, gamma, vibrance, tone mapping, CRT, débandement, daltonisme, vignette, grain).
 * Aucune passe quand tout est neutre (0 coût par défaut et en mode déterministe). */
static int color_post_active(void) {
    extern Settings g_set;
    return !(g_set.bright == 100 && g_set.contrast == 100 && g_set.satur == 100 && g_set.gamma == 100 &&
             g_set.vibrance == 100 && g_set.tonemap == 0 && g_set.crt == 0 &&
             g_set.deband == 0 && g_set.colorblind == 0 && g_set.vignette == 0 && g_set.grain == 0);
}
static void color_post(int x0, int y0, int dw, int dh) {
    extern Settings g_set;
    if (!color_post_active()) return;
    static GLuint prog, u_p, u_p2, u_p3, u_inv;
    if (!prog) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, COLOR_POST_V14_FS);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        u_p = (GLuint)glGetUniformLocation(prog, "u_p");
        u_p2 = (GLuint)glGetUniformLocation(prog, "u_p2");
        u_p3 = (GLuint)glGetUniformLocation(prog, "u_p3");
        u_inv = (GLuint)glGetUniformLocation(prog, "u_inv");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    post_copy_acquire(x0, y0, dw, dh, GL_NEAREST);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glViewport(x0, y0, dw, dh);
    glUseProgram(prog);
    glUniform4f((GLint)u_p, g_set.bright / 100.0f, g_set.contrast / 100.0f, g_set.satur / 100.0f, g_set.gamma / 100.0f);
    glUniform4f((GLint)u_p2, g_set.vibrance / 100.0f, (float)g_set.tonemap, (float)g_set.crt, (float)(frame_no & 1023u));
    glUniform4f((GLint)u_p3, g_set.deband ? 1.0f : 0.0f, (float)g_set.colorblind, g_set.vignette / 100.0f, g_set.grain / 100.0f);
    glUniform2f((GLint)u_inv, 1.0f / (float)dw, 1.0f / (float)dh);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* Antialiasage post-traitement : aa == 1 FXAA 3.11 standard, aa == 2 FXAA 3.11 fort, aa == 3 SMAA (2 passes morphologiques). */
static GLuint smaa_edge_tex, smaa_edge_fbo; static int smaa_tw, smaa_th;
static void smaa_release(void) {
    if (smaa_edge_fbo) { glDeleteFramebuffers(1, &smaa_edge_fbo); smaa_edge_fbo = 0; }
    if (smaa_edge_tex) { glDeleteTextures(1, &smaa_edge_tex); smaa_edge_tex = 0; }
    smaa_tw = smaa_th = 0;
}
static void smaa_post(int x0, int y0, int dw, int dh) {
    static GLuint pe, pb; static int bad;
    static GLint e_pix, b_pix;
    if (bad) return;
    if (!pe) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), fe = compile(GL_FRAGMENT_SHADER, SMAA_EDGE_FS), fb = compile(GL_FRAGMENT_SHADER, SMAA_BLEND_FS);
        if (!v || !fe || !fb) { if (v) glDeleteShader(v); if (fe) glDeleteShader(fe); if (fb) glDeleteShader(fb); bad = 1; return; }
        pe = glCreateProgram(); glAttachShader(pe, v); glAttachShader(pe, fe); glLinkProgram(pe);
        pb = glCreateProgram(); glAttachShader(pb, v); glAttachShader(pb, fb); glLinkProgram(pb);
        glDeleteShader(v); glDeleteShader(fe); glDeleteShader(fb);
        GLint ok1 = 0, ok2 = 0; glGetProgramiv(pe, GL_LINK_STATUS, &ok1); glGetProgramiv(pb, GL_LINK_STATUS, &ok2);
        if (!ok1 || !ok2) { glDeleteProgram(pe); glDeleteProgram(pb); pe = pb = 0; bad = 1; return; }
        e_pix = glGetUniformLocation(pe, "u_pix"); b_pix = glGetUniformLocation(pb, "u_pix");
        glUseProgram(pe); glUniform1i(glGetUniformLocation(pe, "u_tex"), 0);
        glUseProgram(pb); glUniform1i(glGetUniformLocation(pb, "u_tex"), 0); glUniform1i(glGetUniformLocation(pb, "u_edge"), 1);
    }
    if (!smaa_edge_fbo) { glGenTextures(1, &smaa_edge_tex); glGenFramebuffers(1, &smaa_edge_fbo); }
    if (smaa_tw != dw || smaa_th != dh) {
        smaa_tw = dw; smaa_th = dh;
        glBindTexture(GL_TEXTURE_2D, smaa_edge_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, smaa_edge_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, smaa_edge_tex, 0);
    }
    GLuint src_tex = post_copy_acquire(x0, y0, dw, dh, GL_LINEAR);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, smaa_edge_fbo); glViewport(0, 0, dw, dh);
    glUseProgram(pe); glUniform2f(e_pix, 1.0f / (float)dw, 1.0f / (float)dh);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(x0, y0, dw, dh);
    glUseProgram(pb); glUniform2f(b_pix, 1.0f / (float)dw, 1.0f / (float)dh);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, src_tex);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, smaa_edge_tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
}

static void aa_post(int x0, int y0, int dw, int dh) {
    extern Settings g_set;
    if (g_set.aa != 3 && smaa_edge_tex) smaa_release();
    if (g_set.aa <= 0) return;
    if (g_set.aa == 3) { smaa_post(x0, y0, dw, dh); return; }
    static GLuint prog, u_pix, u_cfg;
    if (!prog) {
        const char* vs = "#version 330 core\nout vec2 v_uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        const char* fs = "#version 330 core\nin vec2 v_uv; out vec4 o; uniform sampler2D u_tex; uniform vec2 u_pix; uniform vec4 u_cfg;\n"
                         "float lum(vec3 c){ return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
                         "void main(){\n"
                         " vec3 rgbM=texture(u_tex,v_uv).rgb;\n"
                         " float lM=lum(rgbM);\n"
                         " float lNW=lum(texture(u_tex,v_uv+vec2(-u_pix.x,-u_pix.y)).rgb);\n"
                         " float lNE=lum(texture(u_tex,v_uv+vec2( u_pix.x,-u_pix.y)).rgb);\n"
                         " float lSW=lum(texture(u_tex,v_uv+vec2(-u_pix.x, u_pix.y)).rgb);\n"
                         " float lSE=lum(texture(u_tex,v_uv+vec2( u_pix.x, u_pix.y)).rgb);\n"
                         " float lMin=min(lM,min(min(lNW,lNE),min(lSW,lSE)));\n"
                         " float lMax=max(lM,max(max(lNW,lNE),max(lSW,lSE)));\n"
                         " float range=lMax-lMin;\n"
                         " if (range < max(u_cfg.z, lMax*u_cfg.y)) { o=vec4(rgbM,1.0); return; }\n"
                         " vec2 dir=vec2(-((lNW+lNE)-(lSW+lSE)), ((lNW+lSW)-(lNE+lSE)));\n"
                         " float dirRed=max((lNW+lNE+lSW+lSE)*(0.25/8.0), 1.0/128.0);\n"
                         " float rcpMin=1.0/(min(abs(dir.x),abs(dir.y))+dirRed);\n"
                         " dir=clamp(dir*rcpMin, vec2(-u_cfg.x), vec2(u_cfg.x))*u_pix;\n"
                         " vec3 rgbA=0.5*(texture(u_tex,v_uv+dir*(1.0/3.0-0.5)).rgb+texture(u_tex,v_uv+dir*(2.0/3.0-0.5)).rgb);\n"
                         " vec3 rgbB=rgbA*0.5+0.25*(texture(u_tex,v_uv+dir*(-0.5)).rgb+texture(u_tex,v_uv+dir*0.5).rgb);\n"
                         " float lB=lum(rgbB);\n"
                         " o=vec4((lB<lMin || lB>lMax) ? rgbA : rgbB, 1.0);\n"
                         "}\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        u_pix = (GLuint)glGetUniformLocation(prog, "u_pix"); u_cfg = (GLuint)glGetUniformLocation(prog, "u_cfg");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    post_copy_acquire(x0, y0, dw, dh, GL_LINEAR);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glViewport(x0, y0, dw, dh);
    glUseProgram(prog);
    glUniform2f((GLint)u_pix, 1.0f / dw, 1.0f / dh);
    if (g_set.aa == 2) glUniform4f((GLint)u_cfg, 8.0f, 0.125f, 0.0312f, 0.0f);
    else               glUniform4f((GLint)u_cfg, 4.0f, 0.166f, 0.0625f, 0.0f);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void postfx_cleanup_unused(int up, int need_up) {
    if (up != 1 || !need_up) fsr_release();
    if (up != 2 || !need_up) nis_release();
    if (up != 5) tsr_release();
    if (g_set.bloom <= 0 && !color_post_active() && g_set.aa <= 0) post_copy_release();
}

static void present_tex_to_screen(GLuint src_tex, int w, int h) {
    extern void platform_display_rect(int, int, int*, int*, int*, int*);
    int x0, y0, dw, dh;
    platform_display_rect(w, h, &x0, &y0, &dw, &dh);   /* 4:3, 16:9, 21:9, étiré ou pixels entiers */
    int os = g_set.overscan;
    int rx = x0, ry = y0, rw = dw, rh = dh;
    if (os > 0 && os <= 8) {
        /* Rognage overscan propre (supprime les fines bordures noires Wii 480p) : agrandit le viewport tout en scissant sur [x0,y0,dw,dh]. */
        int px = dw * os / 100, py = dh * os / 100;
        rx = x0 - px; ry = y0 - py; rw = dw + 2 * px; rh = dh + 2 * py;
    }
    int up = g_upscale;
    int need_up = (rw > xfb_w * g_scale || rh > xfb_h * g_scale);
    postfx_cleanup_unused(up, need_up);
    if (up && (need_up || up == 3 || up == 5 || up == 6)) {
        glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
        glActiveTexture(GL_TEXTURE0);
        int ok = 0;
        if (os > 0 && os <= 8) { glEnable(GL_SCISSOR_TEST); glScissor(x0, y0, dw, dh); }
        if (up == 1 && need_up) ok = fsr_present(src_tex, rx, ry, rw, rh);
        else if (up == 2 && need_up) ok = nis_present(src_tex, rx, ry, rw, rh);
        else if (up == 3) ok = cas_present(src_tex, rx, ry, rw, rh);
        else if (up == 4 && need_up) ok = sgsr_present(src_tex, rx, ry, rw, rh);
        else if (up == 5) ok = tsr_present(src_tex, rx, ry, rw, rh);
        else if (up == 6) ok = lanczos_present(src_tex, rx, ry, rw, rh);
        if (os > 0 && os <= 8) glDisable(GL_SCISSOR_TEST);
        if (ok) { bloom_post(x0, y0, dw, dh); color_post(x0, y0, dw, dh); aa_post(x0, y0, dw, dh); return; }
    }
    /* Dessin d'un triangle plein écran texturé (plus fiable que glBlitFramebuffer vers le tampon par défaut). */
    static GLuint prog, u_scale;
    if (!prog) {
        const char* vs = "#version 330 core\nuniform vec2 u_scale; out vec2 v_uv;\n"
                         "void main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); v_uv=p*u_scale; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
        const char* fs = "#version 330 core\nin vec2 v_uv; out vec4 o; uniform sampler2D u_tex;\n"
                         "void main(){ o=vec4(texture(u_tex,v_uv).rgb,1.0); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
        glDeleteShader(v); glDeleteShader(f);
        u_scale = (GLuint)glGetUniformLocation(prog, "u_scale");
        glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1);
    if (os > 0 && os <= 8) { glEnable(GL_SCISSOR_TEST); glScissor(x0, y0, dw, dh); }
    glViewport(rx, ry, rw, rh);
    glUseProgram(prog);
    glUniform2f((GLint)u_scale, (float)xfb_w / EFB_W, (float)xfb_h / EFB_H);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    {   /* mise à l'échelle nette (pixels du rendu interne visibles) ou lisse */
        extern Settings g_set; GLint f = g_set.pixfilter ? GL_NEAREST : GL_LINEAR;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (os > 0 && os <= 8) glDisable(GL_SCISSOR_TEST);
    bloom_post(x0, y0, dw, dh);
    color_post(x0, y0, dw, dh);
    aa_post(x0, y0, dw, dh);
}

void gxr_blit_to_screen(int w, int h) {
    gl_sync();
    g_last_frame_dc = (unsigned)(dc_issued - g_prev_dc_issued);
    g_prev_dc_issued = dc_issued;
    present_tex_to_screen(xfb_tex, w, h);
    frame_ready = 0;
    gl_epoch++;
}

/* Synthèse d'une image intermédiaire à t = alpha ∈ [0,1] entre xfb_prev_tex et xfb_tex par flux optique GPU. */
void gxr_blit_interp(int w, int h, float alpha) {
    gl_sync();
    if (!gxr_can_interp() || !flow_ready) { present_tex_to_screen(xfb_tex, w, h); gl_epoch++; return; }
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    glBindFramebuffer(GL_FRAMEBUFFER, xfb_interp_fbo);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, xfb_w * g_scale, xfb_h * g_scale);
    glUseProgram(flow_warp_prog);
    glUniform2f(fw_uvmax, (float)xfb_w / (float)EFB_W, (float)xfb_h / (float)EFB_H);
    glUniform1f(fw_alpha, alpha);
    glUniform1f(fw_cut, (float)flow_cut);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, xfb_prev_tex);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, xfb_tex);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, flow_tex);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
    present_tex_to_screen(xfb_interp_tex, w, h);
    gl_epoch++;
}

static uint32_t shc_tag(void) {
    char t[1024]; snprintf(t, sizeof t, "PBRSHC2|%s|%s|%s|%s %s|%d|%d", (const char*)glGetString(0x1F01), (const char*)glGetString(0x1F02), VS, __DATE__, __TIME__, getenv("PBR_TEVFLOAT") ? 1 : 0, getenv("PBR_NOIND") ? 1 : 0);
    return prog_key_hash((const uint32_t*)t, (int)(strlen(t) / 4));
}
static void shc_open(void) {
    if (getenv("PBR_NOSHADERCACHE")) return;
#ifdef _WIN32
    pGetProgramBinary = (PFN_GetProgramBinary)(void*)wglGetProcAddress("glGetProgramBinary");
    pProgramBinary = (PFN_ProgramBinary)(void*)wglGetProcAddress("glProgramBinary");
    pProgramParameteri = (PFN_ProgramParameteri)(void*)wglGetProcAddress("glProgramParameteri");
#elif defined(__ANDROID__)
    pGetProgramBinary = (PFN_GetProgramBinary)glGetProgramBinary;
    pProgramBinary = (PFN_ProgramBinary)glProgramBinary;
    pProgramParameteri = (PFN_ProgramParameteri)glProgramParameteri;
#elif defined(__APPLE__)
    /* macOS OpenGL 3.3 Core ne fournit pas ARB_get_program_binary : compilation a la volee. */
    pGetProgramBinary = NULL; pProgramBinary = NULL; pProgramParameteri = NULL;
#else
    extern void* SDL_GL_GetProcAddress(const char*);
    pGetProgramBinary = (PFN_GetProgramBinary)SDL_GL_GetProcAddress("glGetProgramBinary");
    pProgramBinary = (PFN_ProgramBinary)SDL_GL_GetProcAddress("glProgramBinary");
    pProgramParameteri = (PFN_ProgramParameteri)SDL_GL_GetProcAddress("glProgramParameteri");
#endif
    if (!pGetProgramBinary || !pProgramBinary || !pProgramParameteri) { hle_log("[gl] binaires de programmes indisponibles : pas de cache de shaders\n"); return; }
#ifdef _WIN32
    const char* path = getenv("PBR_SHADERCACHE"); if (!path) path = "build\\recomp\\shader-cache.bin";
    FILE* f = _fsopen(path, "r+b", _SH_DENYRW);
    if (!f) f = _fsopen(path, "w+b", _SH_DENYRW);
#else
    const char* path = getenv("PBR_SHADERCACHE"); if (!path) path = "build/recomp/shader-cache.bin";
    FILE* f = fopen(path, "r+b");
    if (!f) f = fopen(path, "w+b");
#endif
    if (!f) { hle_log("[gl] cache de shaders occupe par une autre instance : non utilise\n"); return; }
    uint32_t tag = shc_tag(), ftag[2] = { 0, 0 };
    uint64_t t0_us = host_now_us();
    long good = 0;
    if (fread(ftag, 4, 2, f) == 2 && ftag[0] == 0x32485350u && ftag[1] == tag) {
        good = 8;
        uint32_t hd[4];
        while (fread(hd, 4, 4, f) == 4 && hd[0] > 0 && hd[0] <= PROG_KEY_MAX && hd[2] > 0 && hd[2] < (1u << 24) && prog_count < MAX_PROG) {
            Prog* p = &progs[prog_count]; memset(p, 0, sizeof *p);
            if (fread(p->key, 4, hd[0], f) != hd[0]) break;
            uint8_t* buf = (uint8_t*)malloc(hd[2]); if (!buf || fread(buf, 1, hd[2], f) != hd[2]) { free(buf); break; }
            if (shc_crc(p->key, (int)hd[0], buf, hd[2]) != hd[3]) { free(buf); shc_rejected++; break; }
            good = ftell(f);
            p->nkey = (int)hd[0];
            uint32_t ph = prog_key_hash(p->key, p->nkey) & (PROG_HASH - 1), dup = 0;
            for (uint32_t h = ph; prog_hash[h]; h = (h + 1) & (PROG_HASH - 1)) { Prog* q = &progs[prog_hash[h] - 1]; if (q->nkey == p->nkey && !memcmp(q->key, p->key, (size_t)p->nkey * 4)) dup = 1; }
            if (dup) { free(buf); continue; }
            p->prog = glCreateProgram();
            pProgramBinary(p->prog, (GLenum)hd[1], buf, (GLsizei)hd[2]); free(buf);
            GLint ok = 0; glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
            if (!ok) { glDeleteProgram(p->prog); shc_rejected++; continue; }
            prog_setup(p, ph); shc_loaded++;
        }
    }
    if (!good) { uint32_t hdr[2] = { 0x32485350u, tag }; fseek(f, 0, SEEK_SET); fwrite(hdr, 4, 2, f); good = 8; }
    fflush(f);
#ifdef _WIN32
    _chsize(_fileno(f), good);
#else
    if (ftruncate(fileno(f), (off_t)good) != 0) {}
#endif
    fseek(f, good, SEEK_SET);
    shc_f = f;
    hle_log("[gl] cache de shaders : %u programmes recharges, %u rejetes, %.0f ms (%s)\n", shc_loaded, shc_rejected, (double)(host_now_us() - t0_us) * 0.001, path);
}

int gxr_init(void) {
    if (gl_ok) return 0;
    glGenTextures(1, &efb_tex); glBindTexture(GL_TEXTURE_2D, efb_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &efb_depth); glBindTexture(GL_TEXTURE_2D, efb_depth);   /* profondeur en texture : relue par les copies Z (copie EFB -> texture Z16/Z8/Z24X8) */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, SW, SH, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &efb_fbo); glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, efb_tex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, efb_depth, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { hle_log("[gl] FBO EFB incomplet\n"); return -1; }
    glGenTextures(1, &xfb_tex); glBindTexture(GL_TEXTURE_2D, xfb_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SW, SH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &xfb_fbo); glBindFramebuffer(GL_FRAMEBUFFER, xfb_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, xfb_tex, 0);
    glGenTextures(1, &white_tex); glBindTexture(GL_TEXTURE_2D, white_tex);
    uint32_t white = 0xFFFFFFFFu;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    for (int i = 0; i < 11; i++) {
        int comps = i == 0 || i == 1 || i == 2 ? 4 : 3;
        size_t off = i == 0 ? 0 : i == 1 ? 4 : i == 2 ? 8 : 12 + (size_t)(i - 3) * 3;
        glEnableVertexAttribArray((GLuint)i);
        glVertexAttribPointer((GLuint)i, comps, GL_FLOAT, GL_FALSE, sizeof(RV), (const void*)(off * 4));
    }
    glGenVertexArrays(1, &bvao); glBindVertexArray(bvao);
    glGenBuffers(1, &bvbo); glBindBuffer(GL_ARRAY_BUFFER, bvbo);
    glGenBuffers(1, &bebo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bebo);
    for (int i = 0; i < 3; i++) glEnableVertexAttribArray((GLuint)i);
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    msaa_rebuild();
    /* Profondeur bornée comme sur GX : le matériel sature la profondeur à 0xFFFFFF au lieu de découper au plan lointain. Sans cela, le quadrilatère
     * d'effacement de profondeur que le jeu pose exactement au plan lointain (avant la jauge de PV 3D) donnait z/w = 1,0000001 et était découpé. */
#ifndef PBR_GLES
    glEnable(GL_DEPTH_CLAMP);
#endif
    gl_ok = 1;
    shc_open();
    hle_log("[gx] moteur de rendu OpenGL initialise (EFB %dx%d, echelle %d, anisotrope %d, MSAA %dx)\n", SW, SH, g_scale, g_aniso, g_msaa_real);
    return 0;
}
