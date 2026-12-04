/* Remplacements natifs bit-exacts (HLE) pour les fonctions mémoire, chaînes, caches, matrices, vecteurs,
 * chargement GX en bloc et réverbération AXFX les plus chaudes identifiées par --hostprof.
 * Les arrondis flottants paired-single (fma double -> float) reproduisent exactement le code PowerPC. */
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "gx.h"
#include "hle.h"

static inline __attribute__((always_inline)) float fast_be_f32(const uint8_t* p) {
    uint32_t u;
    memcpy(&u, p, 4);
    u = __builtin_bswap32(u);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static inline __attribute__((always_inline)) uint32_t fast_be_u32(const uint8_t* p) {
    uint32_t u;
    memcpy(&u, p, 4);
    return __builtin_bswap32(u);
}

static inline __attribute__((always_inline)) uint32_t fast_f32_be(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return __builtin_bswap32(u);
}

static inline __attribute__((always_inline)) void fast_wr_be_f32(uint8_t* p, float f) {
    uint32_t u = fast_f32_be(f);
    memcpy(p, &u, 4);
}

static inline __attribute__((always_inline)) void fast_wr_be_u32(uint8_t* p, uint32_t v) {
    uint32_t u = __builtin_bswap32(v);
    memcpy(p, &u, 4);
}

static inline __attribute__((always_inline)) int32_t fast_fctiwz(double x) {
    if (isnan(x)) return INT32_MIN;
    double r = trunc(x);
    return r >= 2147483647.0 ? INT32_MAX : r <= -2147483648.0 ? INT32_MIN : (int32_t)r;
}

/* ======================================================================== mémoire et chaînes */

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

HLE(memchr) {
    uint32_t a = ARG(0), ch = ARG(1) & 0xFFu, n = ARG(2);
    if (!n) { RET(0); return; }
    const uint8_t* base = PPC_MEM(a);
    const uint8_t* found = (const uint8_t*)memchr(base, (int)ch, n);
    RET(found ? a + (uint32_t)(found - base) : 0u);
}

HLE(strlen) {
    RET((uint32_t)strlen((const char*)PPC_MEM(ARG(0))));
}

HLE(strcpy) {
    uint32_t dst = ARG(0);
    strcpy((char*)PPC_MEM(dst), (const char*)PPC_MEM(ARG(1)));
    RET(dst);
}

HLE(strncpy) {
    uint32_t dst = ARG(0), n = ARG(2);
    if (n) strncpy((char*)PPC_MEM(dst), (const char*)PPC_MEM(ARG(1)), n);
    RET(dst);
}

HLE(strcmp) {
    const uint8_t* a = PPC_MEM(ARG(0));
    const uint8_t* b = PPC_MEM(ARG(1));
    while (*a && *a == *b) { a++; b++; }
    RET((uint32_t)((int)*a - (int)*b));
}

HLE(strncmp) {
    const uint8_t* a = PPC_MEM(ARG(0));
    const uint8_t* b = PPC_MEM(ARG(1));
    uint32_t n = ARG(2);
    while (n--) {
        uint8_t ca = *a++, cb = *b++;
        if (ca != cb) { RET((uint32_t)((int)ca - (int)cb)); return; }
        if (!ca) break;
    }
    RET(0u);
}

/* ======================================================================== caches PowerPC (sans effet sur l'hôte sauf DCZeroRange) */

HLE(PPCSync) { (void)c; }
HLE(DCInvalidateRange) { (void)c; }
HLE(DCFlushRange) { (void)c; }
HLE(DCStoreRange) { (void)c; }
HLE(DCFlushRangeNoSync) { (void)c; }
HLE(DCStoreRangeNoSync) { (void)c; }
HLE(ICInvalidateRange) { (void)c; }

HLE(DCZeroRange) {
    uint32_t a = ARG(0), n = ARG(1);
    if (!n) return;
    uint32_t cnt = (n + (a & 31u) + 31u) >> 5;
    memset(PPC_MEM(a & ~31u), 0, (size_t)cnt * 32u);
}

/* ======================================================================== matrices (PSMTX*) */

HLE(PSMTXIdentity) {
    static const uint32_t ident[12] = {
        0x0000803Fu, 0, 0, 0,
        0, 0x0000803Fu, 0, 0,
        0, 0, 0x0000803Fu, 0
    };
    memcpy(PPC_MEM(ARG(0)), ident, 48);
}

HLE(PSMTXCopy) {
    uint32_t src = ARG(0), dst = ARG(1);
    if (src != dst) memmove(PPC_MEM(dst), PPC_MEM(src), 48);
}

HLE(PSMTXTranspose) {
    uint32_t s[12];
    memcpy(s, PPC_MEM(ARG(0)), 48);
    uint32_t o[12] = {
        s[0], s[4], s[8],  0u,
        s[1], s[5], s[9],  0u,
        s[2], s[6], s[10], 0u
    };
    memcpy(PPC_MEM(ARG(1)), o, 48);
}

HLE(PSMTXTrans) {
    uint32_t o[12] = {
        0x0000803Fu, 0u, 0u, fast_f32_be((float)F(1)),
        0u, 0x0000803Fu, 0u, fast_f32_be((float)F(2)),
        0u, 0u, 0x0000803Fu, fast_f32_be((float)F(3))
    };
    memcpy(PPC_MEM(ARG(0)), o, 48);
}

HLE(PSMTXTransApply) {
    const uint8_t* ps = PPC_MEM(ARG(0));
    uint8_t* pd = PPC_MEM(ARG(1));
    uint32_t o[12];
    memcpy(o, ps, 48);
    double tx = (double)(float)F(1), ty = (double)(float)F(2), tz = (double)(float)F(3);
    o[3]  = fast_f32_be((float)(tx + (double)fast_be_f32(ps + 12)));
    o[7]  = fast_f32_be((float)(ty + (double)fast_be_f32(ps + 28)));
    o[11] = fast_f32_be((float)(tz + (double)fast_be_f32(ps + 44)));
    memcpy(pd, o, 48);
}

HLE(PSMTXScale) {
    uint32_t o[12] = {
        fast_f32_be((float)F(1)), 0u, 0u, 0u,
        0u, fast_f32_be((float)F(2)), 0u, 0u,
        0u, 0u, fast_f32_be((float)F(3)), 0u
    };
    memcpy(PPC_MEM(ARG(0)), o, 48);
}

HLE(PSMTXScaleApply) {
    const uint8_t* ps = PPC_MEM(ARG(0));
    uint8_t* pd = PPC_MEM(ARG(1));
    double sx = (double)(float)F(1), sy = (double)(float)F(2), sz = (double)(float)F(3);
    uint32_t o[12];
    for (int i = 0; i < 4; i++) o[i]     = fast_f32_be((float)((double)fast_be_f32(ps + i * 4) * sx));
    for (int i = 0; i < 4; i++) o[4 + i] = fast_f32_be((float)((double)fast_be_f32(ps + 16 + i * 4) * sy));
    for (int i = 0; i < 4; i++) o[8 + i] = fast_f32_be((float)((double)fast_be_f32(ps + 32 + i * 4) * sz));
    memcpy(pd, o, 48);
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

/* Reproduit exactement PSMTXInverse (0x8027C0A8). */
HLE(PSMTXInverse) {
    const uint8_t* ps = PPC_MEM(ARG(0));
    uint8_t* pd = PPC_MEM(ARG(1));
    double a0 = (double)fast_be_f32(ps + 0),  a1 = (double)fast_be_f32(ps + 4),  a2 = (double)fast_be_f32(ps + 8);
    double b0 = (double)fast_be_f32(ps + 16), b1 = (double)fast_be_f32(ps + 20), b2 = (double)fast_be_f32(ps + 24);
    double c0 = (double)fast_be_f32(ps + 32), c1 = (double)fast_be_f32(ps + 36), c2 = (double)fast_be_f32(ps + 40);

    double f11_0 = (double)(float)fma(a1, b2, -(double)(float)(b1 * a2));
    double f11_1 = (double)(float)fma(a2, b0, -(double)(float)(b2 * a0));
    double f13_0 = (double)(float)fma(b1, c2, -(double)(float)(c1 * b2));
    double f13_1 = (double)(float)fma(b2, c0, -(double)(float)(c2 * b0));
    double f12_0 = (double)(float)fma(c1, a2, -(double)(float)(a1 * c2));
    double f12_1 = (double)(float)fma(c2, a0, -(double)(float)(a2 * c0));
    double f10_0 = (double)(float)fma(b0, c1, -(double)(float)(b1 * c0));
    double f9_0  = (double)(float)fma(a1, c0, -(double)(float)(a0 * c1));
    double f8_0  = (double)(float)fma(a0, b1, -(double)(float)(a1 * b0));

    double det = (double)(float)(a0 * f13_0);
    det = (double)(float)fma(b0, f12_0, det);
    det = (double)(float)fma(c0, f11_0, det);
    if (det == 0.0) { RET(0u); return; }

    double r0 = (double)(1.0f / (float)det);
    double inv = (double)(float)(-fma(det, (double)(float)(r0 * r0), -(double)(float)(r0 + r0)));

    double a3 = (double)fast_be_f32(ps + 12);
    double b3 = (double)fast_be_f32(ps + 28);
    double c3 = (double)fast_be_f32(ps + 44);

    f13_0 = (double)(float)(f13_0 * inv); f13_1 = (double)(float)(f13_1 * inv);
    f12_0 = (double)(float)(f12_0 * inv); f12_1 = (double)(float)(f12_1 * inv);
    f11_0 = (double)(float)(f11_0 * inv); f11_1 = (double)(float)(f11_1 * inv);
    f10_0 = (double)(float)(f10_0 * inv);
    f9_0  = (double)(float)(f9_0  * inv);
    f8_0  = (double)(float)(f8_0  * inv);

    double t0 = (double)(float)(-fma(f11_0, c3, (double)(float)fma(f12_0, b3, (double)(float)(f13_0 * a3))));
    double t1 = (double)(float)(-fma(f11_1, c3, (double)(float)fma(f12_1, b3, (double)(float)(f13_1 * a3))));
    double t2 = (double)(float)(-fma(f8_0,  c3, (double)(float)fma(f9_0,  b3, (double)(float)(f10_0 * a3))));

    uint32_t out[12] = {
        fast_f32_be((float)f13_0), fast_f32_be((float)f12_0), fast_f32_be((float)f11_0), fast_f32_be((float)t0),
        fast_f32_be((float)f13_1), fast_f32_be((float)f12_1), fast_f32_be((float)f11_1), fast_f32_be((float)t1),
        fast_f32_be((float)f10_0), fast_f32_be((float)f9_0),  fast_f32_be((float)f8_0),  fast_f32_be((float)t2)
    };
    memcpy(pd, out, 48);
    RET(1u);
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

/* Reproduit exactement PSMTXMultVecSR (0x8027CA50). */
HLE(PSMTXMultVecSR) {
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
        double t0 = (double)(float)(m0 * x);
        double t1 = (double)(float)(m1 * y);
        double s0 = (double)(float)(t0 + t1);
        out[r] = fast_f32_be((float)fma(m2, z, s0));
    }
    memcpy(pd, out, 12);
}

/* ======================================================================== vecteurs (PSVEC*) */

HLE(PSVECAdd) {
    const uint8_t* pa = PPC_MEM(ARG(0));
    const uint8_t* pb = PPC_MEM(ARG(1));
    uint8_t* pd = PPC_MEM(ARG(2));
    uint32_t out[3];
    for (int i = 0; i < 3; i++)
        out[i] = fast_f32_be((float)((double)fast_be_f32(pa + i * 4) + (double)fast_be_f32(pb + i * 4)));
    memcpy(pd, out, 12);
}

HLE(PSVECSubtract) {
    const uint8_t* pa = PPC_MEM(ARG(0));
    const uint8_t* pb = PPC_MEM(ARG(1));
    uint8_t* pd = PPC_MEM(ARG(2));
    uint32_t out[3];
    for (int i = 0; i < 3; i++)
        out[i] = fast_f32_be((float)((double)fast_be_f32(pa + i * 4) - (double)fast_be_f32(pb + i * 4)));
    memcpy(pd, out, 12);
}

HLE(PSVECScale) {
    const uint8_t* ps = PPC_MEM(ARG(0));
    uint8_t* pd = PPC_MEM(ARG(1));
    double sc = F(1);
    uint32_t out[3];
    for (int i = 0; i < 3; i++)
        out[i] = fast_f32_be((float)((double)fast_be_f32(ps + i * 4) * sc));
    memcpy(pd, out, 12);
}

HLE(PSVECSquareMag) {
    const uint8_t* pv = PPC_MEM(ARG(0));
    double x = (double)fast_be_f32(pv + 0);
    double y = (double)fast_be_f32(pv + 4);
    double z = (double)fast_be_f32(pv + 8);
    double xx = (double)(float)(x * x);
    double yy = (double)(float)(y * y);
    double xzz = (double)(float)fma(z, z, xx);
    double r = (double)(float)(xzz + yy);
    F(1) = r; P1(1) = yy;
}

HLE(PSVECMag) {
    const uint8_t* pv = PPC_MEM(ARG(0));
    double x = (double)fast_be_f32(pv + 0);
    double y = (double)fast_be_f32(pv + 4);
    double z = (double)fast_be_f32(pv + 8);
    double xx = (double)(float)(x * x);
    double yy = (double)(float)(y * y);
    double mag2 = (double)(float)((double)(float)fma(z, z, xx) + yy);
    if (mag2 == 0.0) { F(1) = mag2; P1(1) = yy; return; }
    double r = ppc_frsqrte(mag2);
    double r2 = (double)(float)(r * r);
    double half_r = (double)(float)(r * 0.5);
    double corr = (double)(float)(-fma(r2, mag2, -3.0));
    double inv = (double)(float)(corr * half_r);
    double res = (double)(float)(mag2 * inv);
    F(1) = res; P1(1) = res;
}

HLE(PSVECNormalize) {
    const uint8_t* ps = PPC_MEM(ARG(0));
    uint8_t* pd = PPC_MEM(ARG(1));
    double x = (double)fast_be_f32(ps + 0);
    double y = (double)fast_be_f32(ps + 4);
    double z = (double)fast_be_f32(ps + 8);
    double xx = (double)(float)(x * x);
    double yy = (double)(float)(y * y);
    double mag2 = (double)(float)((double)(float)fma(z, z, xx) + yy);
    double r = ppc_frsqrte(mag2);
    double r2 = (double)(float)(r * r);
    double half_r = (double)(float)(r * 0.5);
    double corr = (double)(float)(-fma(r2, mag2, -3.0));
    double inv = (double)(float)(corr * half_r);
    uint32_t out[3] = {
        fast_f32_be((float)(x * inv)),
        fast_f32_be((float)(y * inv)),
        fast_f32_be((float)(z * inv))
    };
    memcpy(pd, out, 12);
}

HLE(PSVECDotProduct) {
    const uint8_t* pa = PPC_MEM(ARG(0));
    const uint8_t* pb = PPC_MEM(ARG(1));
    double ax = (double)fast_be_f32(pa + 0), ay = (double)fast_be_f32(pa + 4), az = (double)fast_be_f32(pa + 8);
    double bx = (double)fast_be_f32(pb + 0), by = (double)fast_be_f32(pb + 4), bz = (double)fast_be_f32(pb + 8);
    double yz0 = (double)(float)(ay * by);
    double yz1 = (double)(float)(az * bz);
    double xy = (double)(float)fma(ax, bx, yz0);
    double r = (double)(float)(xy + yz1);
    F(1) = r; P1(1) = yz1;
}

HLE(PSVECCrossProduct) {
    const uint8_t* pa = PPC_MEM(ARG(0));
    const uint8_t* pb = PPC_MEM(ARG(1));
    uint8_t* pd = PPC_MEM(ARG(2));
    double ax = (double)fast_be_f32(pa + 0), ay = (double)fast_be_f32(pa + 4), az = (double)fast_be_f32(pa + 8);
    double bx = (double)fast_be_f32(pb + 0), by = (double)fast_be_f32(pb + 4), bz = (double)fast_be_f32(pb + 8);
    double f4_0 = (double)(float)(bx * az), f4_1 = (double)(float)(by * az);
    double f7_0 = (double)(float)(bx * ax), f7_1 = (double)(float)(by * ax);
    double f5_0 = (double)(float)fma(ax, bz, -f4_0);
    double f5_1 = (double)(float)fma(ay, bz, -f4_1);
    double f8_1 = (double)(float)fma(ay, bx, -f7_1);
    (void)f7_0;
    uint32_t out[3] = {
        fast_f32_be((float)f5_1),
        fast_f32_be((float)(-f5_0)),
        fast_f32_be((float)(-f8_1))
    };
    memcpy(pd, out, 12);
}

/* ======================================================================== GXProject + chargements GX en bloc */

HLE(GXProject) {
    double ox = F(1), oy = F(2), oz = F(3);
    const uint8_t* mv = PPC_MEM(ARG(0));
    const uint8_t* pm = PPC_MEM(ARG(1));
    const uint8_t* vp = PPC_MEM(ARG(2));

    double m00 = (double)fast_be_f32(mv + 0),  m01 = (double)fast_be_f32(mv + 4),  m02 = (double)fast_be_f32(mv + 8),  m03 = (double)fast_be_f32(mv + 12);
    double m10 = (double)fast_be_f32(mv + 16), m11 = (double)fast_be_f32(mv + 20), m12 = (double)fast_be_f32(mv + 24), m13 = (double)fast_be_f32(mv + 28);
    double m20 = (double)fast_be_f32(mv + 32), m21 = (double)fast_be_f32(mv + 36), m22 = (double)fast_be_f32(mv + 40), m23 = (double)fast_be_f32(mv + 44);

    double ex = (double)(float)(m03 + (double)(float)((double)(float)(m02 * oz) + (double)(float)((double)(float)(m00 * ox) + (double)(float)(m01 * oy))));
    double ey = (double)(float)(m13 + (double)(float)((double)(float)(m12 * oz) + (double)(float)((double)(float)(m10 * ox) + (double)(float)(m11 * oy))));
    double ez = (double)(float)(m23 + (double)(float)((double)(float)(m22 * oz) + (double)(float)((double)(float)(m20 * ox) + (double)(float)(m21 * oy))));

    double p0 = (double)fast_be_f32(pm + 0);
    double p1 = (double)fast_be_f32(pm + 4), p2 = (double)fast_be_f32(pm + 8);
    double p3 = (double)fast_be_f32(pm + 12), p4 = (double)fast_be_f32(pm + 16);
    double p5 = (double)fast_be_f32(pm + 20), p6 = (double)fast_be_f32(pm + 24);

    double cx, cy, cz, invw;
    if (p0 == 0.0) {
        invw = (double)(float)(1.0 / (-ez));
        cx = (double)(float)((double)(float)(ex * p1) + (double)(float)(ez * p2));
        cy = (double)(float)((double)(float)(ey * p3) + (double)(float)(ez * p4));
        cz = (double)(float)(p6 + (double)(float)(ez * p5));
    } else {
        invw = 1.0;
        cx = (double)(float)(p2 + (double)(float)(ex * p1));
        cy = (double)(float)(p4 + (double)(float)(ey * p3));
        cz = (double)(float)(p6 + (double)(float)(ez * p5));
    }

    double vx = (double)fast_be_f32(vp + 0),  vy = (double)fast_be_f32(vp + 4);
    double vw = (double)fast_be_f32(vp + 8),  vh = (double)fast_be_f32(vp + 12);
    double vn = (double)fast_be_f32(vp + 16), vf = (double)fast_be_f32(vp + 20);

    double half_w = (double)(float)(vw * 0.5);
    double half_h = (double)(float)(vh * 0.5);
    double sx = (double)(float)(half_w + (double)(float)(vx + (double)(float)(invw * (double)(float)((double)(float)(cx * vw) * 0.5))));
    double sy = (double)(float)(half_h + (double)(float)(vy + (double)(float)(invw * (double)(float)((double)(float)((-cy) * vh) * 0.5))));
    double sz = (double)(float)(vf + (double)(float)(invw * (double)(float)(cz * (double)(float)(vf - vn))));

    fast_wr_be_f32(PPC_MEM(ARG(3)), (float)sx);
    fast_wr_be_f32(PPC_MEM(ARG(4)), (float)sy);
    fast_wr_be_f32(PPC_MEM(ARG(5)), (float)sz);
}

/* Chargements directs en mémoire XF : copie brute big-endian -> FIFO sans 12-16 aller-retours psq_l/psq_st/gx_hw_store. */
HLE(GXLoadPosMtxImm) {
    uint8_t pkt[5 + 48];
    uint32_t hdr = __builtin_bswap32(0x000B0000u | (ARG(1) << 2));
    pkt[0] = 0x10u;
    memcpy(pkt + 1, &hdr, 4);
    memcpy(pkt + 5, PPC_MEM(ARG(0)), 48);
    gx_wgpipe_bytes(pkt, sizeof pkt);
}

HLE(GXLoadNrmMtxImm) {
    const uint8_t* src = PPC_MEM(ARG(0));
    uint8_t pkt[5 + 36];
    uint32_t hdr = __builtin_bswap32(0x00080000u | (0x400u + ARG(1) * 3u));
    pkt[0] = 0x10u;
    memcpy(pkt + 1, &hdr, 4);
    memcpy(pkt + 5,      src + 0,  12);
    memcpy(pkt + 5 + 12, src + 16, 12);
    memcpy(pkt + 5 + 24, src + 32, 12);
    gx_wgpipe_bytes(pkt, sizeof pkt);
}

HLE(GXLoadTexMtxImm) {
    uint32_t id = ARG(1), type = ARG(2);
    uint32_t addr = id >= 0x40u ? (0x500u + ((id - 0x40u) << 2)) : (id << 2);
    uint32_t words = (type == 0u) ? 12u : 8u;
    uint8_t pkt[5 + 48];
    uint32_t hdr = __builtin_bswap32(((words - 1u) << 16) | addr);
    pkt[0] = 0x10u;
    memcpy(pkt + 1, &hdr, 4);
    size_t nbytes = (size_t)words * 4u;
    memcpy(pkt + 5, PPC_MEM(ARG(0)), nbytes);
    gx_wgpipe_bytes(pkt, 5u + nbytes);
}

HLE(GXLoadLightObjImm) {
    uint32_t id = ARG(1);
    uint32_t idx = (31u - ppc_cntlzw(id));
    uint32_t addr = 0x600u + ((idx << 4) & 0x70u);
    uint8_t pkt[5 + 64];
    uint32_t hdr = __builtin_bswap32(0x000F0000u | addr);
    pkt[0] = 0x10u;
    memcpy(pkt + 1, &hdr, 4);
    memset(pkt + 5, 0, 12);
    memcpy(pkt + 5 + 12, PPC_MEM(ARG(0) + 0x0Cu), 52);
    gx_wgpipe_bytes(pkt, sizeof pkt);
    /* bpSentNot = 1 dans le contexte GX (__GXData @ r2 - 0x5F30) */
    uint32_t gx_ctx = rd32_ram(c->r[2] + 0xFFFFA0D0u);
    wr16(gx_ctx + 2u, 1u);
}

/* ======================================================================== réverbération AXFX (16,4 % du profil --hostprof) */

static inline __attribute__((always_inline)) int32_t fast_fctiwz_f(float x) {
    if (isnan(x)) return INT32_MIN;
    if (x >= 2147483647.0f) return INT32_MAX;
    if (x <= -2147483648.0f) return INT32_MIN;
    return (int32_t)x;
}

/* Remplacement C natif bit-exact de AXFXReverbHiExpCallback (0x802928E4).
 * Reproduit à l'identique les 96 échantillons x 3 canaux en flottants simple précision natifs (sans aller-retours double),
 * et délègue au fil auxiliaire dédié (ax_aux.c) en jeu temps réel. */
void axfx_reverb_hi_exp_exec(uint32_t data_a, uint32_t rev_a) {
    uint8_t* rm = PPC_MEM(rev_a);
    uint32_t active = fast_be_u32(rm + 0x10Cu);
    if (active != 0u) {
        fast_wr_be_u32(rm + 0x10Cu, active & 0xFFFFFFFDu);
        return;
    }

    uint8_t* dm = PPC_MEM(data_a);
    uint8_t* ch_ptr[3] = {
        PPC_MEM(fast_be_u32(dm + 0)),
        PPC_MEM(fast_be_u32(dm + 4)),
        PPC_MEM(fast_be_u32(dm + 8))
    };
    uint32_t bus_in = fast_be_u32(rm + 0x138u);
    uint8_t* in_ptr[3] = { NULL, NULL, NULL };
    if (bus_in) {
        uint8_t* bi = PPC_MEM(bus_in);
        in_ptr[0] = PPC_MEM(fast_be_u32(bi + 0));
        in_ptr[1] = PPC_MEM(fast_be_u32(bi + 4));
        in_ptr[2] = PPC_MEM(fast_be_u32(bi + 8));
    }
    uint32_t bus_out = fast_be_u32(rm + 0x13Cu);
    uint8_t* out_ptr[3] = { NULL, NULL, NULL };
    if (bus_out) {
        uint8_t* bo = PPC_MEM(bus_out);
        out_ptr[0] = PPC_MEM(fast_be_u32(bo + 0));
        out_ptr[1] = PPC_MEM(fast_be_u32(bo + 4));
        out_ptr[2] = PPC_MEM(fast_be_u32(bo + 8));
    }

    float f_damp = fast_be_f32(rm + 0x108u);
    float f_1mdamp = 1.0f - f_damp;
    float f_color = 0.6f * fast_be_f32(rm + 0x134u);
    float f_ap_g = fast_be_f32(rm + 0xF8u);
    float f_half_cross = 0.5f * fast_be_f32(rm + 0x12Cu);
    float f_out_gain = fast_be_f32(rm + 0x140u);
    float f_bus_gain = fast_be_f32(rm + 0x144u);

    uint8_t* early_buf[3];
    uint8_t* pre_buf[3];
    uint8_t* comb_buf[3][3];
    uint8_t* ap_buf[3][2];
    uint8_t* ap2_buf[3];
    uint32_t ap2_pos[3], ap2_len[3];
    float lpf_hist[3];

    for (int ch = 0; ch < 3; ch++) {
        early_buf[ch] = PPC_MEM(fast_be_u32(rm + (size_t)ch * 4u));
        pre_buf[ch] = PPC_MEM(fast_be_u32(rm + 0x2Cu + (size_t)ch * 4u));
        for (int j = 0; j < 3; j++) comb_buf[ch][j] = PPC_MEM(fast_be_u32(rm + 0x44u + (size_t)ch * 12u + (size_t)j * 4u));
        for (int j = 0; j < 2; j++) ap_buf[ch][j] = PPC_MEM(fast_be_u32(rm + 0x98u + (size_t)ch * 8u + (size_t)j * 4u));
        ap2_buf[ch] = PPC_MEM(fast_be_u32(rm + 0xC8u + (size_t)ch * 4u));
        ap2_pos[ch] = fast_be_u32(rm + 0xD4u + (size_t)ch * 4u);
        ap2_len[ch] = fast_be_u32(rm + 0xE0u + (size_t)ch * 4u);
        lpf_hist[ch] = fast_be_f32(rm + 0xFCu + (size_t)ch * 4u);
    }

    uint32_t early_pos[3] = { fast_be_u32(rm + 0x0Cu), fast_be_u32(rm + 0x10u), fast_be_u32(rm + 0x14u) };
    uint32_t early_len = fast_be_u32(rm + 0x18u);
    float early_g[3] = { fast_be_f32(rm + 0x20u), fast_be_f32(rm + 0x24u), fast_be_f32(rm + 0x28u) };

    uint32_t pre_pos = fast_be_u32(rm + 0x38u);
    uint32_t pre_len = fast_be_u32(rm + 0x3Cu);

    uint32_t comb_pos[3] = { fast_be_u32(rm + 0x68u), fast_be_u32(rm + 0x6Cu), fast_be_u32(rm + 0x70u) };
    uint32_t comb_len[3] = { fast_be_u32(rm + 0x74u), fast_be_u32(rm + 0x78u), fast_be_u32(rm + 0x7Cu) };
    float comb_g[3] = { fast_be_f32(rm + 0x8Cu), fast_be_f32(rm + 0x90u), fast_be_f32(rm + 0x94u) };

    uint32_t ap_pos[2] = { fast_be_u32(rm + 0xB0u), fast_be_u32(rm + 0xB4u) };
    uint32_t ap_len[2] = { fast_be_u32(rm + 0xB8u), fast_be_u32(rm + 0xBCu) };

    for (int s = 0; s < 96; s++) {
        float ch_out[3];
        for (int ch = 0; ch < 3; ch++) {
            int32_t in_s;
            if (bus_in) {
                uint32_t a = fast_be_u32(in_ptr[ch]);
                in_ptr[ch] += 4;
                uint32_t b = fast_be_u32(ch_ptr[ch]);
                in_s = (int32_t)(b + a);
            } else {
                in_s = (int32_t)fast_be_u32(ch_ptr[ch]);
            }
            float in_f = (float)in_s;

            float e0 = fast_be_f32(early_buf[ch] + (size_t)early_pos[0] * 4u);
            float e1 = fast_be_f32(early_buf[ch] + (size_t)early_pos[1] * 4u);
            float e2 = fast_be_f32(early_buf[ch] + (size_t)early_pos[2] * 4u);
            float esum = early_g[2] * e2 + (early_g[0] * e0 + early_g[1] * e1);

            float pre_out;
            if (pre_len) {
                uint8_t* pp = pre_buf[ch] + (size_t)pre_pos * 4u;
                pre_out = fast_be_f32(pp);
                fast_wr_be_f32(pp, in_f);
            } else {
                pre_out = in_f;
            }

            float csum = 0.0f;
            for (int j = 0; j < 3; j++) {
                uint8_t* cp = comb_buf[ch][j] + (size_t)comb_pos[j] * 4u;
                float cb = fast_be_f32(cp);
                float fb = cb * comb_g[j];
                csum += cb;
                fast_wr_be_f32(cp, pre_out + fb);
            }

            uint8_t* ap0p = ap_buf[ch][0] + (size_t)ap_pos[0] * 4u;
            float a0 = fast_be_f32(ap0p);
            float w0 = csum + a0 * f_ap_g;
            fast_wr_be_f32(ap0p, w0);
            float out0 = a0 - w0 * f_ap_g;

            uint8_t* ap1p = ap_buf[ch][1] + (size_t)ap_pos[1] * 4u;
            float a1 = fast_be_f32(ap1p);
            float w1 = out0 + a1 * f_ap_g;
            fast_wr_be_f32(ap1p, w1);
            float out1 = a1 - w1 * f_ap_g;

            float lp = f_1mdamp * out1 + f_damp * lpf_hist[ch];
            lpf_hist[ch] = lp;

            uint32_t p2 = ap2_pos[ch];
            uint8_t* ap2p = ap2_buf[ch] + (size_t)p2 * 4u;
            float a2 = fast_be_f32(ap2p);
            float w2 = lp + a2 * f_ap_g;
            fast_wr_be_f32(ap2p, w2);
            float out2 = a2 - w2 * f_ap_g;
            if (++p2 >= ap2_len[ch]) p2 = 0u;
            ap2_pos[ch] = p2;

            ch_out[ch] = out2 * f_color + esum;
        }

        float o0 = ch_out[0] + (ch_out[1] + ch_out[2]) * f_half_cross;
        float o1 = ch_out[1] + (ch_out[0] + ch_out[2]) * f_half_cross;
        float o2 = ch_out[2] + (ch_out[0] + ch_out[1]) * f_half_cross;

        fast_wr_be_u32(ch_ptr[0], (uint32_t)fast_fctiwz_f(o0 * f_out_gain)); ch_ptr[0] += 4;
        fast_wr_be_u32(ch_ptr[1], (uint32_t)fast_fctiwz_f(o1 * f_out_gain)); ch_ptr[1] += 4;
        fast_wr_be_u32(ch_ptr[2], (uint32_t)fast_fctiwz_f(o2 * f_out_gain)); ch_ptr[2] += 4;

        if (bus_out) {
            fast_wr_be_u32(out_ptr[0], (uint32_t)fast_fctiwz_f(o0 * f_bus_gain)); out_ptr[0] += 4;
            fast_wr_be_u32(out_ptr[1], (uint32_t)fast_fctiwz_f(o1 * f_bus_gain)); out_ptr[1] += 4;
            fast_wr_be_u32(out_ptr[2], (uint32_t)fast_fctiwz_f(o2 * f_bus_gain)); out_ptr[2] += 4;
        }

        if (++early_pos[0] >= early_len) early_pos[0] = 0u;
        if (++early_pos[1] >= early_len) early_pos[1] = 0u;
        if (++early_pos[2] >= early_len) early_pos[2] = 0u;
        if (pre_len && ++pre_pos >= pre_len) pre_pos = 0u;
        if (++comb_pos[0] >= comb_len[0]) comb_pos[0] = 0u;
        if (++comb_pos[1] >= comb_len[1]) comb_pos[1] = 0u;
        if (++comb_pos[2] >= comb_len[2]) comb_pos[2] = 0u;
        if (++ap_pos[0] >= ap_len[0]) ap_pos[0] = 0u;
        if (++ap_pos[1] >= ap_len[1]) ap_pos[1] = 0u;
    }

    fast_wr_be_u32(rm + 0x0Cu, early_pos[0]);
    fast_wr_be_u32(rm + 0x10u, early_pos[1]);
    fast_wr_be_u32(rm + 0x14u, early_pos[2]);
    if (pre_len) fast_wr_be_u32(rm + 0x38u, pre_pos);
    fast_wr_be_u32(rm + 0x68u, comb_pos[0]);
    fast_wr_be_u32(rm + 0x6Cu, comb_pos[1]);
    fast_wr_be_u32(rm + 0x70u, comb_pos[2]);
    fast_wr_be_u32(rm + 0xB0u, ap_pos[0]);
    fast_wr_be_u32(rm + 0xB4u, ap_pos[1]);
    for (int ch = 0; ch < 3; ch++) {
        fast_wr_be_u32(rm + 0xD4u + (size_t)ch * 4u, ap2_pos[ch]);
        fast_wr_be_f32(rm + 0xFCu + (size_t)ch * 4u, lpf_hist[ch]);
    }
}

HLE(AXFXReverbHiExpCallback) {
    extern int aux_offload(ppc_ctx* c);
    if (aux_offload(c)) return;
    axfx_reverb_hi_exp_exec(ARG(0), ARG(1));
}
