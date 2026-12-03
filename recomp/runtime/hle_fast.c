/* Remplacements natifs bit-exacts (HLE) pour les fonctions mémoire et matrices les plus chaudes
 * identifiées par --hostprof (memcpy, memset, memmove, memcmp, PSMTXCopy, PSMTXConcat, PSMTXMultVec).
 * Les arrondis flottants paired-single (fma double -> float) reproduisent exactement le code PowerPC. */
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "hle.h"

static inline __attribute__((always_inline)) float fast_be_f32(const uint8_t* p) {
    uint32_t u;
    memcpy(&u, p, 4);
    u = __builtin_bswap32(u);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static inline __attribute__((always_inline)) uint32_t fast_f32_be(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return __builtin_bswap32(u);
}

HLE(memcpy) {
    uint32_t dst = ARG(0), src = ARG(1), n = ARG(2);
    if (__builtin_expect(n != 0, 1)) memmove(PPC_MEM(dst), PPC_MEM(src), n);
    RET(dst);
}

HLE(memmove) {
    uint32_t dst = ARG(0), src = ARG(1), n = ARG(2);
    if (__builtin_expect(n != 0, 1)) memmove(PPC_MEM(dst), PPC_MEM(src), n);
    RET(dst);
}

HLE(memset) {
    uint32_t dst = ARG(0), val = ARG(1), n = ARG(2);
    if (__builtin_expect(n != 0, 1)) memset(PPC_MEM(dst), (int)(val & 0xFFu), n);
    RET(dst);
}

HLE(memcmp) {
    uint32_t a = ARG(0), b = ARG(1), n = ARG(2);
    if (!n) { RET(0); return; }
    int r = memcmp(PPC_MEM(a), PPC_MEM(b), n);
    RET(r < 0 ? 0xFFFFFFFFu : r > 0 ? 1u : 0u);
}

HLE(PSMTXCopy) {
    uint32_t src = ARG(0), dst = ARG(1);
    if (src != dst) memmove(PPC_MEM(dst), PPC_MEM(src), 48);
}

/* Reproduit exactement les instructions paired-single de PSMTXConcat (0x8027BF8C) :
 * ps_muls0 / ps_madds1 / ps_madds0 avec arrondi simple précision à chaque étape. */
HLE(PSMTXConcat) {
    const uint8_t* pa = PPC_MEM(ARG(0));
    const uint8_t* pb = PPC_MEM(ARG(1));
    uint8_t* pd = PPC_MEM(ARG(2));
    double a[12], b[12];
    for (int i = 0; i < 12; i++) a[i] = (double)fast_be_f32(pa + i * 4);
    for (int i = 0; i < 12; i++) b[i] = (double)fast_be_f32(pb + i * 4);
    uint32_t out[12];
    for (int r = 0; r < 3; r++) {
        double a0 = a[r * 4 + 0], a1 = a[r * 4 + 1], a2 = a[r * 4 + 2], a3 = a[r * 4 + 3];
        double c0 = (double)(float)(b[0] * a0);
        double c1 = (double)(float)(b[1] * a0);
        double c2 = (double)(float)(b[2] * a0);
        double c3 = (double)(float)(b[3] * a0);
        c0 = (double)(float)fma(b[4], a1, c0);
        c1 = (double)(float)fma(b[5], a1, c1);
        c2 = (double)(float)fma(b[6], a1, c2);
        c3 = (double)(float)fma(b[7], a1, c3);
        c0 = (double)(float)fma(b[8], a2, c0);
        c1 = (double)(float)fma(b[9], a2, c1);
        c2 = (double)(float)fma(b[10], a2, c2);
        c3 = (double)(float)fma(b[11], a2, c3);
        c2 = (double)(float)fma(0.0, a3, c2);
        c3 = (double)(float)fma(1.0, a3, c3);
        out[r * 4 + 0] = fast_f32_be((float)c0);
        out[r * 4 + 1] = fast_f32_be((float)c1);
        out[r * 4 + 2] = fast_f32_be((float)c2);
        out[r * 4 + 3] = fast_f32_be((float)c3);
    }
    memcpy(pd, out, 48);
}

/* Reproduit exactement PSMTXMultVec (0x8027C9FC). */
HLE(PSMTXMultVec) {
    const uint8_t* pm = PPC_MEM(ARG(0));
    const uint8_t* pv = PPC_MEM(ARG(1));
    uint8_t* pd = PPC_MEM(ARG(2));
    double x = (double)fast_be_f32(pv + 0);
    double y = (double)fast_be_f32(pv + 4);
    double z = (double)fast_be_f32(pv + 8);
    uint32_t out[3];
    for (int r = 0; r < 3; r++) {
        double m0 = (double)fast_be_f32(pm + r * 16 + 0);
        double m1 = (double)fast_be_f32(pm + r * 16 + 4);
        double m2 = (double)fast_be_f32(pm + r * 16 + 8);
        double m3 = (double)fast_be_f32(pm + r * 16 + 12);
        double t0 = (double)(float)(m0 * x);
        double t1 = (double)(float)(m1 * y);
        double s0 = (double)(float)fma(m2, z, t0);
        double s1 = (double)(float)fma(m3, 1.0, t1);
        out[r] = fast_f32_be((float)(s0 + s1));
    }
    memcpy(pd, out, 12);
}
