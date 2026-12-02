/* Mods : remplacement de textures au format Dolphin (tex1_<L>x<H>[_m]_<hash>[_<tlut>|$]_<fmt>.png).
 * Sources prises en charge (sans dépendance externe, chemins Unicode complets) :
 *   1. Fichiers PNG dans mods/textures/ (ou PBR_MODS=dossier), sous-dossiers compris (hors *.disabled).
 *   2. Archives ZIP / .otr / .o2r dans mods/ et mods/textures/ (méthodes Store 0 et Deflate 8, décodage PNG en mémoire par WIC),
 *      compatibles avec RecompLauncher ("mods": { "loader": "otr" }).
 * Vidage pour créer un pack : PBR_TEXDUMP_PNG=dossier. Export aussi mods_save_png() pour les captures F12. */
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <wincodec.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mods.h"
#include "hle.h"

/* ---- XXH64 (algorithme public de Yann Collet, réécrit ici) ---- */
static const uint64_t P1 = 11400714785074694791ULL, P2 = 14029467366897019727ULL, P3 = 1609587929392839161ULL, P4 = 9650029242287828579ULL, P5 = 2870177450012600261ULL;
static uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static uint64_t rd64le(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd32le(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16le(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint64_t round1(uint64_t acc, uint64_t in) { acc += in * P2; acc = rotl(acc, 31); return acc * P1; }
static uint64_t merge(uint64_t acc, uint64_t v) { v = round1(0, v); acc ^= v; return acc * P1 + P4; }
uint64_t mods_xxh64(const void* data, size_t len, uint64_t seed) {
    const uint8_t* p = (const uint8_t*)data; const uint8_t* end = p + len; uint64_t h;
    if (len >= 32) {
        uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const uint8_t* lim = end - 32;
        do { v1 = round1(v1, rd64le(p)); v2 = round1(v2, rd64le(p + 8)); v3 = round1(v3, rd64le(p + 16)); v4 = round1(v4, rd64le(p + 24)); p += 32; } while (p <= lim);
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(h, v1); h = merge(h, v2); h = merge(h, v3); h = merge(h, v4);
    } else h = seed + P5;
    h += (uint64_t)len;
    while (p + 8 <= end) { h ^= round1(0, rd64le(p)); h = rotl(h, 27) * P1 + P4; p += 8; }
    if (p + 4 <= end) { h ^= (uint64_t)rd32le(p) * P1; h = rotl(h, 23) * P2 + P3; p += 4; }
    while (p < end) { h ^= (*p) * P5; h = rotl(h, 11) * P1; p++; }
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

/* ---- Mini décompresseur RFC 1951 (Deflate brut pour entrées ZIP / .otr / .o2r) ---- */
typedef struct { const uint8_t* src; size_t len, pos; uint32_t bb; int bc; } bitr_t;
static uint32_t br_bits(bitr_t* b, int n) {
    while (b->bc < n) { if (b->pos >= b->len) return 0; b->bb |= (uint32_t)b->src[b->pos++] << b->bc; b->bc += 8; }
    uint32_t v = b->bb & ((1u << n) - 1u); b->bb >>= n; b->bc -= n; return v;
}
typedef struct { uint16_t cnt[16], sym[288]; } huff_t;
static int huff_build(huff_t* h, const uint8_t* lens, int n) {
    uint16_t offs[16]; memset(h->cnt, 0, sizeof h->cnt);
    for (int i = 0; i < n; i++) if (lens[i] < 16) h->cnt[lens[i]]++;
    h->cnt[0] = 0;
    uint16_t sum = 0;
    for (int i = 1; i < 16; i++) { offs[i] = sum; sum = (uint16_t)(sum + h->cnt[i]); }
    for (int i = 0; i < n; i++) if (lens[i] > 0 && lens[i] < 16) h->sym[offs[lens[i]]++] = (uint16_t)i;
    return 1;
}
static int huff_dec(bitr_t* b, const huff_t* h) {
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len < 16; len++) {
        code |= (int)br_bits(b, 1);
        int c = h->cnt[len];
        if (code - c < first) return h->sym[idx + (code - first)];
        idx += c; first = (first + c) << 1; code <<= 1;
    }
    return -1;
}
static int inflate_raw(const uint8_t* src, size_t slen, uint8_t* dst, size_t dlen) {
    static const uint16_t lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t  lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t  dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    static const uint8_t  clord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    bitr_t br = { src, slen, 0, 0, 0 };
    size_t out = 0; int bfinal = 0;
    while (!bfinal) {
        bfinal = (int)br_bits(&br, 1);
        int btype = (int)br_bits(&br, 2);
        if (btype == 0) {
            br.bb = 0; br.bc = 0;
            if (br.pos + 4 > br.len) return 0;
            uint16_t n = rd16le(br.src + br.pos); br.pos += 4;
            if (br.pos + n > br.len || out + n > dlen) return 0;
            memcpy(dst + out, br.src + br.pos, n); br.pos += n; out += n;
        } else if (btype == 1 || btype == 2) {
            huff_t lit, dist;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i <= 143; i++) ll[i] = 8;
                for (int i = 144; i <= 255; i++) ll[i] = 9;
                for (int i = 256; i <= 279; i++) ll[i] = 7;
                for (int i = 280; i <= 287; i++) ll[i] = 8;
                for (int i = 0; i < 32; i++) dl[i] = 5;
                huff_build(&lit, ll, 288); huff_build(&dist, dl, 32);
            } else {
                int hlit = (int)br_bits(&br, 5) + 257, hdist = (int)br_bits(&br, 5) + 1, hclen = (int)br_bits(&br, 4) + 4;
                if (hlit > 286 || hdist > 30) return 0;
                uint8_t cl[19]; memset(cl, 0, sizeof cl);
                for (int i = 0; i < hclen; i++) cl[clord[i]] = (uint8_t)br_bits(&br, 3);
                huff_t ch; huff_build(&ch, cl, 19);
                uint8_t lens[320]; int tot = hlit + hdist, idx = 0;
                while (idx < tot) {
                    int s = huff_dec(&br, &ch); if (s < 0) return 0;
                    if (s < 16) lens[idx++] = (uint8_t)s;
                    else {
                        uint8_t v = (s == 16 && idx > 0) ? lens[idx - 1] : 0;
                        int rep = s == 16 ? (int)br_bits(&br, 2) + 3 : s == 17 ? (int)br_bits(&br, 3) + 3 : (int)br_bits(&br, 7) + 11;
                        while (rep-- > 0 && idx < tot) lens[idx++] = v;
                    }
                }
                huff_build(&lit, lens, hlit); huff_build(&dist, lens + hlit, hdist);
            }
            for (;;) {
                int s = huff_dec(&br, &lit);
                if (s < 0) return 0;
                if (s < 256) { if (out >= dlen) return 0; dst[out++] = (uint8_t)s; }
                else if (s == 256) break;
                else if (s <= 285) {
                    int li = s - 257;
                    size_t len = (size_t)lbase[li] + br_bits(&br, lext[li]);
                    int di = huff_dec(&br, &dist); if (di < 0 || di >= 30) return 0;
                    size_t d = (size_t)dbase[di] + br_bits(&br, dext[di]);
                    if (d == 0 || d > out || out + len > dlen) return 0;
                    for (size_t k = 0; k < len; k++) dst[out + k] = dst[out - d + k];
                    out += len;
                } else return 0;
            }
        } else return 0;
    }
    return out == dlen;
}

/* ---- WIC ---- */
static IWICImagingFactory* wic;
static int wic_init(void) {
    if (wic) return 1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&wic)) && wic;
}
static uint8_t* png_decode_dec(IWICBitmapDecoder* dec, int* w, int* h) {
    IWICBitmapFrameDecode* fr = NULL; IWICFormatConverter* cv = NULL; uint8_t* px = NULL;
    if (SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &cv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource*)fr, &GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT uw, uh; IWICBitmapSource_GetSize((IWICBitmapSource*)cv, &uw, &uh);
        px = (uint8_t*)malloc((size_t)uw * uh * 4);
        if (px && FAILED(IWICBitmapSource_CopyPixels((IWICBitmapSource*)cv, NULL, uw * 4, uw * uh * 4, px))) { free(px); px = NULL; }
        *w = (int)uw; *h = (int)uh;
    }
    if (cv) IWICFormatConverter_Release(cv);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    return px;
}
static uint8_t* png_load_mem(const uint8_t* bytes, size_t len, int* w, int* h) {
    if (!wic_init() || !bytes || !len) return NULL;
    IWICStream* st = NULL; IWICBitmapDecoder* dec = NULL; uint8_t* px = NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(wic, &st)) &&
        SUCCEEDED(IWICStream_InitializeFromMemory(st, (BYTE*)(uintptr_t)bytes, (DWORD)len)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(wic, (IStream*)st, NULL, WICDecodeMetadataCacheOnDemand, &dec))) {
        px = png_decode_dec(dec, w, h);
    }
    if (dec) IWICBitmapDecoder_Release(dec);
    if (st) IWICStream_Release(st);
    return px;
}
static uint8_t* png_load(const char* path, int* w, int* h) {
    if (!wic_init()) return NULL;
    wchar_t wp[1024];
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wp, 1024);
    if (n <= 0) MultiByteToWideChar(CP_ACP, 0, path, -1, wp, 1024);
    IWICBitmapDecoder* dec = NULL;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(wic, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))) return NULL;
    uint8_t* px = png_decode_dec(dec, w, h);
    IWICBitmapDecoder_Release(dec);
    return px;
}
int mods_save_png(const char* path, const uint8_t* rgba, int w, int h) {
    if (!wic_init()) return 0;
    wchar_t wp[1024];
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wp, 1024);
    if (n <= 0) MultiByteToWideChar(CP_ACP, 0, path, -1, wp, 1024);
    IWICStream* st = NULL; IWICBitmapEncoder* enc = NULL; IWICBitmapFrameEncode* fr = NULL; int ok = 0;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(wic, &st)) && SUCCEEDED(IWICStream_InitializeFromFilename(st, wp, GENERIC_WRITE)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatPng, NULL, &enc)) && SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream*)st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Initialize(fr, NULL))) {
        WICPixelFormatGUID f = GUID_WICPixelFormat32bppRGBA;
        IWICBitmapFrameEncode_SetSize(fr, (UINT)w, (UINT)h); IWICBitmapFrameEncode_SetPixelFormat(fr, &f);
        uint8_t* tmp = NULL; const uint8_t* src = rgba;
        if (IsEqualGUID(&f, &GUID_WICPixelFormat32bppBGRA) && (tmp = (uint8_t*)malloc((size_t)w * h * 4)) != NULL) {
            for (size_t i = 0; i < (size_t)w * h; i++) { tmp[i * 4] = rgba[i * 4 + 2]; tmp[i * 4 + 1] = rgba[i * 4 + 1]; tmp[i * 4 + 2] = rgba[i * 4]; tmp[i * 4 + 3] = rgba[i * 4 + 3]; }
            src = tmp;
        }
        if ((src == tmp || IsEqualGUID(&f, &GUID_WICPixelFormat32bppRGBA)) && SUCCEEDED(IWICBitmapFrameEncode_WritePixels(fr, (UINT)h, (UINT)w * 4, (UINT)w * h * 4, (BYTE*)src)) &&
            SUCCEEDED(IWICBitmapFrameEncode_Commit(fr)) && SUCCEEDED(IWICBitmapEncoder_Commit(enc))) ok = 1;
        free(tmp);
    }
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);
    return ok;
}

/* ---- Index des remplacements (fichiers PNG + entrées ZIP / .otr / .o2r) ---- */
typedef struct {
    int w, h, fmt, has_tlut, tlut_any;
    uint64_t hash, tlut;
    char* path;             /* chemin PNG ou chemin archive ZIP/.otr/.o2r */
    int in_zip;             /* 1 si l'image vient d'une archive */
    uint16_t zip_method;
    uint32_t zip_off, zip_csize, zip_usize;
    uint8_t* px; int pw, ph, tried;
} ModTex;
static ModTex* mt; static int mt_n, mt_cap, mods_ready, mods_on;
static const char* dump_dir; static uint64_t* dumped; static int dumped_n, dumped_cap;

static int parse_tex_name(const char* name, ModTex* out) {
    int w, h, fmt; char hs[17], t2[17]; const char* p = name;
    if (_strnicmp(p, "tex1_", 5)) return 0;
    p += 5;
    if (sscanf(p, "%dx%d", &w, &h) != 2) return 0;
    p = strchr(p, '_'); if (!p) return 0; p++;
    if (!strncmp(p, "m_", 2)) p += 2;
    if (sscanf(p, "%16[0-9a-fA-F]", hs) != 1 || strlen(hs) != 16) return 0;
    p += 16; if (*p != '_') return 0; p++;
    memset(out, 0, sizeof *out);
    out->w = w; out->h = h; out->hash = strtoull(hs, NULL, 16);
    if (*p == '$' && p[1] == '_') { out->has_tlut = 1; out->tlut_any = 1; p += 2; }
    else if (sscanf(p, "%16[0-9a-fA-F]", t2) == 1 && strlen(t2) == 16 && p[16] == '_') { out->has_tlut = 1; out->tlut = strtoull(t2, NULL, 16); p += 17; }
    if (sscanf(p, "%d", &fmt) != 1) return 0;
    { const char* q = p; while (*q >= '0' && *q <= '9') q++; if (_strnicmp(q, ".png", 4)) return 0; }
    out->fmt = fmt;
    return 1;
}

static void push_mod(const ModTex* m) {
    if (mt_n == mt_cap) { mt_cap = mt_cap ? mt_cap * 2 : 256; mt = (ModTex*)realloc(mt, (size_t)mt_cap * sizeof *mt); }
    mt[mt_n++] = *m;
}

static int ends_ci(const char* s, const char* suf) {
    size_t ls = strlen(s), lf = strlen(suf);
    return ls >= lf && _stricmp(s + ls - lf, suf) == 0;
}

static void scan_zip(const char* zpath) {
    FILE* f = pbr_fopen(zpath, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long fsz = ftell(f);
    if (fsz < 22) { fclose(f); return; }
    long tail = fsz > 65560 ? 65560 : fsz;
    uint8_t* tb = (uint8_t*)malloc((size_t)tail);
    if (!tb) { fclose(f); return; }
    fseek(f, fsz - tail, SEEK_SET);
    if ((long)fread(tb, 1, (size_t)tail, f) != tail) { free(tb); fclose(f); return; }
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--) {
        if (rd32le(tb + i) == 0x06054B50u) { eocd = i; break; }
    }
    if (eocd < 0) { free(tb); fclose(f); return; }
    uint16_t nent = rd16le(tb + eocd + 10);
    uint32_t cdir_sz = rd32le(tb + eocd + 12), cdir_off = rd32le(tb + eocd + 16);
    free(tb);
    if ((long)cdir_off + (long)cdir_sz > fsz || cdir_sz > (32u << 20)) { fclose(f); return; }
    uint8_t* cd = (uint8_t*)malloc(cdir_sz);
    if (!cd) { fclose(f); return; }
    fseek(f, (long)cdir_off, SEEK_SET);
    if (fread(cd, 1, cdir_sz, f) != cdir_sz) { free(cd); fclose(f); return; }
    size_t pos = 0; int added = 0;
    for (uint16_t i = 0; i < nent && pos + 46 <= cdir_sz; i++) {
        if (rd32le(cd + pos) != 0x02014B50u) break;
        uint16_t meth = rd16le(cd + pos + 10);
        uint32_t csz = rd32le(cd + pos + 20), usz = rd32le(cd + pos + 24);
        uint16_t nlen = rd16le(cd + pos + 28), elen = rd16le(cd + pos + 30), clen = rd16le(cd + pos + 32);
        uint32_t lhoff = rd32le(cd + pos + 42);
        if (pos + 46 + nlen + elen + clen > cdir_sz) break;
        if ((meth == 0 || meth == 8) && usz > 0 && usz < (32u << 20) && nlen < 512) {
            char ename[512]; memcpy(ename, cd + pos + 46, nlen); ename[nlen] = 0;
            const char* base = strrchr(ename, '/'); const char* bs = strrchr(ename, '\\');
            if (bs > base) base = bs;
            base = base ? base + 1 : ename;
            ModTex m;
            if (parse_tex_name(base, &m)) {
                m.path = _strdup(zpath);
                m.in_zip = 1; m.zip_method = meth; m.zip_off = lhoff; m.zip_csize = csz; m.zip_usize = usz;
                push_mod(&m); added++;
            }
        }
        pos += 46u + nlen + elen + clen;
    }
    free(cd); fclose(f);
    if (added) hle_log("[mods] archive %s : %d texture(s)\n", zpath, added);
}

static uint8_t* png_load_from_zip(const ModTex* m, int* w, int* h) {
    FILE* f = pbr_fopen(m->path, "rb");
    if (!f) return NULL;
    uint8_t lh[30];
    if (fseek(f, (long)m->zip_off, SEEK_SET) != 0 || fread(lh, 1, 30, f) != 30 || rd32le(lh) != 0x04034B50u) { fclose(f); return NULL; }
    uint16_t nlen = rd16le(lh + 26), elen = rd16le(lh + 28);
    if (fseek(f, (long)(m->zip_off + 30u + nlen + elen), SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t* cbuf = (uint8_t*)malloc(m->zip_csize);
    if (!cbuf || fread(cbuf, 1, m->zip_csize, f) != m->zip_csize) { free(cbuf); fclose(f); return NULL; }
    fclose(f);
    uint8_t* png = NULL;
    if (m->zip_method == 0) {
        png = cbuf;
    } else if (m->zip_method == 8) {
        png = (uint8_t*)malloc(m->zip_usize);
        if (!png || !inflate_raw(cbuf, m->zip_csize, png, m->zip_usize)) { free(png); free(cbuf); return NULL; }
        free(cbuf);
    } else {
        free(cbuf); return NULL;
    }
    uint8_t* px = png_load_mem(png, m->zip_usize, w, h);
    free(png);
    return px;
}

static void add_file(const char* dir, const char* name) {
    if (ends_ci(name, ".disabled")) return;
    if (ends_ci(name, ".zip") || ends_ci(name, ".otr") || ends_ci(name, ".o2r")) {
        char full[1024]; snprintf(full, sizeof full, "%s\\%s", dir, name);
        scan_zip(full);
        return;
    }
    ModTex m;
    if (!parse_tex_name(name, &m)) return;
    size_t n = strlen(dir) + strlen(name) + 2; m.path = (char*)malloc(n); snprintf(m.path, n, "%s\\%s", dir, name);
    push_mod(&m);
}

static void scan(const char* dir, int depth) {
    char pat[1024]; snprintf(pat, sizeof pat, "%s\\*", dir);
    wchar_t wpat[1024];
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pat, -1, wpat, 1024);
    if (wn <= 0) MultiByteToWideChar(CP_ACP, 0, pat, -1, wpat, 1024);
    WIN32_FIND_DATAW fd; HANDLE hf = FindFirstFileW(wpat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.') continue;
        char name[512];
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, (int)sizeof name, NULL, NULL);
        if (ends_ci(name, ".disabled")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 8) { char sub[1024]; snprintf(sub, sizeof sub, "%s\\%s", dir, name); scan(sub, depth + 1); }
        } else {
            add_file(dir, name);
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

static void mods_init(void) {
    mods_ready = 1;
    dump_dir = getenv("PBR_TEXDUMP_PNG");
    if (dump_dir) pbr_mkdir(dump_dir);
    if (getenv("PBR_NOMODS")) return;
    const char* d = getenv("PBR_MODS");
    if (d && d[0]) {
        scan(d, 0);
    } else {
        /* Scanne mods/ (archives .otr/.o2r/.zip compatibles RecompLauncher) et mods/textures/ (packs Dolphin). */
        scan("mods", 0);
    }
    mods_on = mt_n > 0;
    if (mt_n) hle_log("[mods] %d texture(s) de remplacement chargee(s)\n", mt_n);
}
int mods_active(void) { if (!mods_ready) mods_init(); return mods_on || dump_dir != NULL; }

/* Plage de palette réellement utilisée (comme Dolphin) : indices min..max lus dans la texture. */
static void pal_range(const uint8_t* src, size_t n, int fmt, int* lo, int* hi) {
    int mn = 0x7FFFFFFF, mx = 0;
    if (fmt == 8) for (size_t i = 0; i < n; i++) { int a = src[i] >> 4, b = src[i] & 15; if (a < mn) mn = a; if (b < mn) mn = b; if (a > mx) mx = a; if (b > mx) mx = b; }
    else if (fmt == 9) for (size_t i = 0; i < n; i++) { if (src[i] < mn) mn = src[i]; if (src[i] > mx) mx = src[i]; }
    else for (size_t i = 0; i + 1 < n; i += 2) { int v = ((src[i] << 8) | src[i + 1]) & 0x3FFF; if (v < mn) mn = v; if (v > mx) mx = v; }
    if (mn > mx) mn = mx = 0;
    *lo = mn; *hi = mx;
}

uint8_t* mods_texture(const uint8_t* src, size_t nbytes, int w, int h, int fmt, const uint16_t* pal, int pal_entries, const uint8_t* decoded, int* ow, int* oh) {
    if (!mods_active()) return NULL;
    uint64_t th = mods_xxh64(src, nbytes, 0), lh = 0; int isc = fmt == 8 || fmt == 9 || fmt == 10;
    if (isc && pal) {
        int lo, hi; pal_range(src, nbytes, fmt, &lo, &hi);
        if (hi >= pal_entries) hi = pal_entries - 1;
        if (lo > hi) lo = hi;
        uint8_t buf[2 * 16384]; int n = hi - lo + 1;
        for (int i = 0; i < n; i++) { buf[2 * i] = (uint8_t)(pal[lo + i] >> 8); buf[2 * i + 1] = (uint8_t)pal[lo + i]; }
        lh = mods_xxh64(buf, (size_t)n * 2, 0);
    }
    if (dump_dir && decoded) {   /* une seule image par empreinte */
        uint64_t key = th ^ (lh * 31) ^ ((uint64_t)fmt << 56) ^ ((uint64_t)w << 40) ^ ((uint64_t)h << 28);
        int seen = 0; for (int i = 0; i < dumped_n; i++) if (dumped[i] == key) { seen = 1; break; }
        if (!seen) {
            if (dumped_n == dumped_cap) { dumped_cap = dumped_cap ? dumped_cap * 2 : 1024; dumped = (uint64_t*)realloc(dumped, (size_t)dumped_cap * 8); }
            dumped[dumped_n++] = key;
            char p[1024];
            if (isc) snprintf(p, sizeof p, "%s\\tex1_%dx%d_%016llx_%016llx_%d.png", dump_dir, w, h, (unsigned long long)th, (unsigned long long)lh, fmt);
            else snprintf(p, sizeof p, "%s\\tex1_%dx%d_%016llx_%d.png", dump_dir, w, h, (unsigned long long)th, fmt);
            mods_save_png(p, decoded, w, h);
        }
    }
    if (!mods_on) return NULL;
    for (int i = 0; i < mt_n; i++) {
        ModTex* m = &mt[i];
        if (m->hash != th || m->w != w || m->h != h || m->fmt != fmt) continue;
        if (isc && m->has_tlut && !m->tlut_any && m->tlut != lh) continue;
        if (!m->tried) {
            m->tried = 1;
            m->px = m->in_zip ? png_load_from_zip(m, &m->pw, &m->ph) : png_load(m->path, &m->pw, &m->ph);
            hle_log("[mods] %s %s (%dx%d)\n", m->px ? "texture remplacee :" : "image illisible :", m->path, m->pw, m->ph);
        }
        if (!m->px) return NULL;
        *ow = m->pw; *oh = m->ph;
        uint8_t* out = (uint8_t*)malloc((size_t)m->pw * m->ph * 4);
        if (out) memcpy(out, m->px, (size_t)m->pw * m->ph * 4);
        return out;
    }
    return NULL;
}
