/* Mods : remplacement de textures par des images fournies par le joueur, au format de nommage des packs de textures de Dolphin
 * (tex1_<L>x<H>[_m]_<empreinte>[_<empreinte palette>|_$]_<format>.png), pour que les packs HD existants fonctionnent tels quels.
 * Dossier : mods/textures/ (sous-dossiers compris) à la racine du projet, ou PBR_MODS=dossier ; PBR_NOMODS=1 désactive.
 * Vidage pour créer un pack : PBR_TEXDUMP_PNG=dossier (une image PNG par texture distincte, nommée comme ci-dessus).
 * Le projet ne fournit aucune texture : seul le chargeur est distribué. Décodage et encodage PNG par WIC (Windows), sans bibliothèque tierce. */
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mods.h"

void hle_log(const char* fmt, ...);

/* ---- XXH64 (algorithme public de Yann Collet, réécrit ici) ---- */
static const uint64_t P1 = 11400714785074694791ULL, P2 = 14029467366897019727ULL, P3 = 1609587929392839161ULL, P4 = 9650029242287828579ULL, P5 = 2870177450012600261ULL;
static uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static uint64_t rd64le(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd32le(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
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

/* ---- WIC ---- */
static IWICImagingFactory* wic;
static int wic_init(void) {
    if (wic) return 1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&wic)) && wic;
}
static uint8_t* png_load(const char* path, int* w, int* h) {
    if (!wic_init()) return NULL;
    wchar_t wp[MAX_PATH * 2]; MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, MAX_PATH * 2);
    IWICBitmapDecoder* dec = NULL; IWICBitmapFrameDecode* fr = NULL; IWICFormatConverter* cv = NULL; uint8_t* px = NULL;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(wic, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))) return NULL;
    if (SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &cv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource*)fr, &GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT uw, uh; IWICBitmapSource_GetSize((IWICBitmapSource*)cv, &uw, &uh);
        px = (uint8_t*)malloc((size_t)uw * uh * 4);
        if (px && FAILED(IWICBitmapSource_CopyPixels((IWICBitmapSource*)cv, NULL, uw * 4, uw * uh * 4, px))) { free(px); px = NULL; }
        *w = (int)uw; *h = (int)uh;
    }
    if (cv) IWICFormatConverter_Release(cv);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    IWICBitmapDecoder_Release(dec);
    return px;
}
static int png_save(const char* path, const uint8_t* rgba, int w, int h) {
    if (!wic_init()) return 0;
    wchar_t wp[MAX_PATH * 2]; MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, MAX_PATH * 2);
    IWICStream* st = NULL; IWICBitmapEncoder* enc = NULL; IWICBitmapFrameEncode* fr = NULL; int ok = 0;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(wic, &st)) && SUCCEEDED(IWICStream_InitializeFromFilename(st, wp, GENERIC_WRITE)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatPng, NULL, &enc)) && SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream*)st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Initialize(fr, NULL))) {
        WICPixelFormatGUID f = GUID_WICPixelFormat32bppRGBA;
        IWICBitmapFrameEncode_SetSize(fr, (UINT)w, (UINT)h); IWICBitmapFrameEncode_SetPixelFormat(fr, &f);
        /* l'encodeur PNG peut imposer BGRA : conversion de l'ordre des canaux */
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

/* ---- Index des remplacements ---- */
typedef struct { int w, h, fmt, has_tlut, tlut_any; uint64_t hash, tlut; char* path; uint8_t* px; int pw, ph, tried; } ModTex;
static ModTex* mt; static int mt_n, mt_cap, mods_ready, mods_on;
static const char* dump_dir; static uint64_t* dumped; static int dumped_n, dumped_cap;

static void add_file(const char* dir, const char* name) {
    int w, h, fmt; char hs[17], t2[17]; const char* p = name;
    if (_strnicmp(p, "tex1_", 5)) return;
    p += 5;
    if (sscanf(p, "%dx%d", &w, &h) != 2) return;
    p = strchr(p, '_'); if (!p) return; p++;
    if (!strncmp(p, "m_", 2)) p += 2;   /* indicateur de mipmaps : ignoré pour la recherche */
    if (sscanf(p, "%16[0-9a-fA-F]", hs) != 1 || strlen(hs) != 16) return;
    p += 16; if (*p != '_') return; p++;
    ModTex m; memset(&m, 0, sizeof m); m.w = w; m.h = h; m.hash = strtoull(hs, NULL, 16);
    if (*p == '$' && p[1] == '_') { m.has_tlut = 1; m.tlut_any = 1; p += 2; }
    else if (sscanf(p, "%16[0-9a-fA-F]", t2) == 1 && strlen(t2) == 16 && p[16] == '_') { m.has_tlut = 1; m.tlut = strtoull(t2, NULL, 16); p += 17; }
    if (sscanf(p, "%d", &fmt) != 1) return;
    { const char* q = p; while (*q >= '0' && *q <= '9') q++; if (_strnicmp(q, ".png", 4)) return; }   /* niveaux de mipmap « _mipN » : non pris en charge (mipmaps générés) */
    m.fmt = fmt;
    size_t n = strlen(dir) + strlen(name) + 2; m.path = (char*)malloc(n); snprintf(m.path, n, "%s\\%s", dir, name);
    if (mt_n == mt_cap) { mt_cap = mt_cap ? mt_cap * 2 : 256; mt = (ModTex*)realloc(mt, (size_t)mt_cap * sizeof *mt); }
    mt[mt_n++] = m;
}
static void scan(const char* dir, int depth) {
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd; HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.') continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 8) { char sub[MAX_PATH]; snprintf(sub, sizeof sub, "%s\\%s", dir, fd.cFileName); scan(sub, depth + 1); } }
        else add_file(dir, fd.cFileName);
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
}
static void mods_init(void) {
    mods_ready = 1;
    dump_dir = getenv("PBR_TEXDUMP_PNG");
    if (dump_dir) CreateDirectoryA(dump_dir, NULL);
    if (getenv("PBR_NOMODS")) return;
    const char* d = getenv("PBR_MODS"); if (!d) d = "mods\\textures";
    scan(d, 0);
    mods_on = mt_n > 0;
    if (mt_n) hle_log("[mods] %d texture(s) de remplacement dans %s\n", mt_n, d);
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
            char p[MAX_PATH];
            if (isc) snprintf(p, sizeof p, "%s\\tex1_%dx%d_%016llx_%016llx_%d.png", dump_dir, w, h, (unsigned long long)th, (unsigned long long)lh, fmt);
            else snprintf(p, sizeof p, "%s\\tex1_%dx%d_%016llx_%d.png", dump_dir, w, h, (unsigned long long)th, fmt);
            png_save(p, decoded, w, h);
        }
    }
    if (!mods_on) return NULL;
    for (int i = 0; i < mt_n; i++) {
        ModTex* m = &mt[i];
        if (m->hash != th || m->w != w || m->h != h || m->fmt != fmt) continue;
        if (isc && m->has_tlut && !m->tlut_any && m->tlut != lh) continue;
        if (!m->tried) {
            m->tried = 1; m->px = png_load(m->path, &m->pw, &m->ph);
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
