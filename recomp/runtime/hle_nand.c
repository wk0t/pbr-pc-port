/* HLE du NAND de la Wii sur un dossier hôte (sauvegardes). Chemins NAND absolus ("/GeniusPbr/...") -> <racine>/... */
#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define NAND_SEP '\\'
#else
#include <dirent.h>
#define NAND_SEP '/'
#endif
#include <stdio.h>
#include <string.h>
#include "hle.h"

#define NAND_OK 0
#define NAND_ACCESS (-1)
#define NAND_EXISTS (-6)
#define NAND_INVALID (-8)
#define NAND_NOEXISTS (-12)

#ifdef _WIN32
const char* g_nand_root = "build\\recomp\\nand";
#else
const char* g_nand_root = "build/recomp/nand";
#endif
static char cwd[256] = "/";
#define MAXF 64
static FILE* files[MAXF];

static int read_str(uint32_t a, char* o, size_t cap) { size_t i = 0; while (i + 1 < cap) { uint8_t ch = rd8(a + (uint32_t)i); if (!ch) break; o[i++] = (char)ch; } o[i] = 0; return (int)i; }

static void host_path(const char* guest, char* out, size_t cap) {
    char full[512];
    if (guest[0] == '/') snprintf(full, sizeof full, "%s", guest);
    else snprintf(full, sizeof full, "%s/%s", cwd, guest);
    snprintf(out, cap, "%s%s", g_nand_root, full);
    for (char* p = out; *p; p++) if (*p == '/' || *p == '\\') *p = NAND_SEP;
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == NAND_SEP) out[--n] = 0;
}

static void mkdirs(const char* path) {
    char tmp[512]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char* p = tmp + 1; *p; p++) if (*p == NAND_SEP) { *p = 0; pbr_mkdir(tmp); *p = NAND_SEP; }
    pbr_mkdir(tmp);
}

static int exists(const char* hp, int* is_dir) {
    return pbr_file_info(hp, is_dir, NULL);
}

typedef struct { uint32_t cb, block; int result; } pending_t;
static pending_t pend[128];
static void complete(void* p) {
    pending_t* q = (pending_t*)p;
    uint32_t cb = q->cb, blk = q->block; int r = q->result; q->cb = 0;
    if (cb) irq_call(cb, (uint32_t)r, blk, 0);
}
static void finish_async(uint32_t cb, uint32_t block, int result) {
    { static int n; if (n++ < 200) hle_log("[nand] async -> resultat %d (cb=%08X)\n", result, cb); }
    for (int i = 0; i < 128; i++) if (!pend[i].cb) {
        pend[i] = (pending_t){ cb, block, result };
        sched_post(host_now_us() + 200, complete, &pend[i]);
        return;
    }
    hle_log("[nand] trop d'operations asynchrones\n");
}

static int nand_create(const char* path, int dir) {
    hle_log("[nand] create%s %s\n", dir ? "dir" : "", path);
    char hp[512]; host_path(path, hp, sizeof hp);
    int d; if (exists(hp, &d)) return NAND_EXISTS;
    char parent[512]; snprintf(parent, sizeof parent, "%s", hp);
    char* s = strrchr(parent, NAND_SEP); if (s) *s = 0;
    mkdirs(parent);
    if (dir) { mkdirs(hp); return NAND_OK; }
    FILE* f = pbr_fopen(hp, "wb"); if (!f) return NAND_ACCESS;
    fclose(f); return NAND_OK;
}

static void ensure_nwc24_cfg(const char* hp) {
    extern int g_net_port;
    char parent[512]; snprintf(parent, sizeof parent, "%s", hp);
    char* s = strrchr(parent, NAND_SEP); if (s) *s = 0;
    mkdirs(parent);
    uint8_t buf[0x400]; memset(buf, 0, sizeof buf);
    uint32_t w0 = 0x57634366u, w1 = 8u;   /* "WcCf", version 8 */
    uint64_t uid = 0x0000112233445500ULL + (uint64_t)(g_net_port & 0xFFFF);
    uint32_t w2 = (uint32_t)(uid >> 32), w3 = (uint32_t)(uid & 0xFFFFFFFFu), w4 = 1u, w5 = 1u;
    uint32_t words[256]; memset(words, 0, sizeof words);
    words[0] = w0; words[1] = w1; words[2] = w2; words[3] = w3; words[4] = w4; words[5] = w5;
    uint32_t sum = 0;
    for (int i = 0; i < 255; i++) sum += words[i];
    words[255] = sum;
    for (int i = 0; i < 256; i++) {
        buf[i * 4 + 0] = (uint8_t)(words[i] >> 24);
        buf[i * 4 + 1] = (uint8_t)(words[i] >> 16);
        buf[i * 4 + 2] = (uint8_t)(words[i] >> 8);
        buf[i * 4 + 3] = (uint8_t)(words[i]);
    }
    FILE* f = pbr_fopen(hp, "wb");
    if (f) { fwrite(buf, 1, sizeof buf, f); fclose(f); hle_log("[nand] nwc24msg.cfg local genere (%s)\n", hp); }
}

static int nand_open(const char* path, uint32_t info, uint32_t mode) {
    extern int netemu_on(void);
    hle_log("[nand] open %s mode=%u\n", path, mode);
    char hp[512]; host_path(path, hp, sizeof hp);
    int d = 0;
    if ((!exists(hp, &d) || d) && netemu_on() && (!strcmp(path, "/shared2/wc24/nwc24msg.cfg") || !strcmp(path, "/shared2/wc24/nwc24msg.cbk"))) {
        ensure_nwc24_cfg(hp);
    }
    if (!exists(hp, &d) || d) return NAND_NOEXISTS;
    FILE* f = pbr_fopen(hp, (mode & 2) ? "r+b" : "rb");
    if (!f) return NAND_ACCESS;
    for (int i = 1; i < MAXF; i++) if (!files[i]) {
        files[i] = f;
        memset(PPC_MEM(info), 0, 0x8C);
        wr32(info + 0, (uint32_t)i); wr32(info + 4, (uint32_t)i); wr8(info + 0x88, (uint8_t)mode);
        return NAND_OK;
    }
    fclose(f); return NAND_ACCESS;
}
static FILE* fh(uint32_t info) { uint32_t i = rd32(info); return i > 0 && i < MAXF ? files[i] : NULL; }
static int nand_close(uint32_t info) {
    uint32_t i = rd32(info);
    if (i > 0 && i < MAXF && files[i]) { fclose(files[i]); files[i] = NULL; }
    return NAND_OK;
}
static int nand_read(uint32_t info, uint32_t buf, uint32_t len) {
    FILE* f = fh(info); if (!f) return NAND_ACCESS;
    fseek(f, 0, SEEK_CUR);   /* le C exige un positionnement entre une écriture et une lecture sur un flux « r+ » */
    return (int)fread(PPC_MEM(buf), 1, len, f);
}
static int nand_write(uint32_t info, uint32_t buf, uint32_t len) {
    FILE* f = fh(info); if (!f) return NAND_ACCESS;
    fseek(f, 0, SEEK_CUR);   /* idem : lecture -> écriture */
    int n = (int)fwrite(PPC_MEM(buf), 1, len, f); fflush(f); return n;
}
static int nand_seek(uint32_t info, int32_t off, uint32_t whence) {
    FILE* f = fh(info); if (!f) return NAND_ACCESS;
    if (fseek(f, off, whence == 1 ? SEEK_CUR : whence == 2 ? SEEK_END : SEEK_SET)) return NAND_INVALID;
    return (int)ftell(f);
}
static int nand_readdir(const char* path, uint32_t names, uint32_t count_ptr) {
    hle_log("[nand] readdir %s\n", path);
    char hp[512]; host_path(path, hp, sizeof hp);
    int d = 0; if (!exists(hp, &d) || !d) return NAND_NOEXISTS;
    uint32_t max = names ? rd32(count_ptr) : 0xFFFFFFFFu, n = 0;
#ifdef _WIN32
    char pat[520];
    snprintf(pat, sizeof pat, "%s\\*", hp);
    wchar_t wpat[520];
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pat, -1, wpat, 520);
    if (wn <= 0) wn = MultiByteToWideChar(CP_ACP, 0, pat, -1, wpat, 520);
    WIN32_FIND_DATAW fd; HANDLE h = wn > 0 ? FindFirstFileW(wpat, &fd) : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char fn[260];
            WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, fn, sizeof fn, NULL, NULL);
            if (!strcmp(fn, ".") || !strcmp(fn, "..")) continue;
            if (names && n < max) {
                size_t fl = strlen(fn);
                memset(PPC_MEM(names + n * 13), 0, 13);
                memcpy(PPC_MEM(names + n * 13), fn, fl > 12 ? 12 : fl);
            }
            n++;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
#else
    DIR* dir = opendir(hp);
    if (dir) {
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL) {
            if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
            if (names && n < max) { memset(PPC_MEM(names + n * 13), 0, 13); size_t l = strlen(ent->d_name); memcpy(PPC_MEM(names + n * 13), ent->d_name, l > 12 ? 12 : l); }
            n++;
        }
        closedir(dir);
    }
#endif
    if (names && n > max) n = max;
    wr32(count_ptr, n);
    return NAND_OK;
}

#define STR(n, a) char n[300]; read_str((a), n, sizeof n)

/* nandIsInitialized() teste que la variable d'état de la bibliothèque (r13-0x50F8) vaut 2 : le vrai NANDInit la positionne. */
HLE(NANDInit) { wr32(0x806452C0u - 0x50F8u, 2); RET(NAND_OK); }
/* NANDCheckAsync(fsBlock, inode, u32* answer, cb, block) : 0 = assez de place. */
HLE(NANDCheckAsync) { if (ARG(2)) wr32(ARG(2), 0); finish_async(ARG(3), ARG(4), NAND_OK); RET(NAND_OK); }
HLE(NANDGetCurrentDir) { char* s = cwd; uint32_t o = ARG(0); for (size_t i = 0; i <= strlen(s); i++) wr8(o + (uint32_t)i, (uint8_t)s[i]); RET(NAND_OK); }
HLE(NANDGetHomeDir) { const char* s = "/title/00010000/52504250/data"; uint32_t o = ARG(0); for (size_t i = 0; i <= strlen(s); i++) wr8(o + (uint32_t)i, (uint8_t)s[i]); RET(NAND_OK); }
HLE(NANDChangeDirAsync) { STR(p, ARG(0)); snprintf(cwd, sizeof cwd, "%s", p); finish_async(ARG(1), ARG(2), NAND_OK); RET(NAND_OK); }
HLE(NANDCreate) { STR(p, ARG(0)); RET(nand_create(p, 0)); }
HLE(NANDPrivateCreate) { STR(p, ARG(0)); RET(nand_create(p, 0)); }
HLE(NANDCreateAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_create(p, 0)); RET(NAND_OK); }
HLE(NANDPrivateCreateAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_create(p, 0)); RET(NAND_OK); }
HLE(NANDCreateDirAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_create(p, 1)); RET(NAND_OK); }
HLE(NANDPrivateCreateDirAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_create(p, 1)); RET(NAND_OK); }
HLE(NANDDelete) { STR(p, ARG(0)); char hp[512]; host_path(p, hp, sizeof hp); int d; if (!exists(hp, &d)) { RET(NAND_NOEXISTS); return; } if (d) pbr_remove_dir(hp); else pbr_remove_file(hp); RET(NAND_OK); }
HLE(NANDPrivateDeleteAsync) { STR(p, ARG(0)); char hp[512]; host_path(p, hp, sizeof hp); int d; int r = NAND_NOEXISTS; if (exists(hp, &d)) { if (d) pbr_remove_dir(hp); else pbr_remove_file(hp); r = NAND_OK; } finish_async(ARG(1), ARG(2), r); RET(NAND_OK); }
HLE(NANDOpen) { STR(p, ARG(0)); RET(nand_open(p, ARG(1), ARG(2))); }
HLE(NANDPrivateOpen) { STR(p, ARG(0)); RET(nand_open(p, ARG(1), ARG(2))); }
HLE(NANDOpenAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_open(p, ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDPrivateOpenAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_open(p, ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDSafeOpenAsync) { STR(p, ARG(0)); finish_async(ARG(5), ARG(6), nand_open(p, ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDClose) { RET(nand_close(ARG(0))); }
HLE(NANDCloseAsync) { int r = nand_close(ARG(0)); finish_async(ARG(1), ARG(2), r); RET(NAND_OK); }
HLE(NANDSafeCloseAsync) { int r = nand_close(ARG(0)); finish_async(ARG(1), ARG(2), r); RET(NAND_OK); }
HLE(NANDRead) { RET(nand_read(ARG(0), ARG(1), ARG(2))); }
HLE(NANDReadAsync) { finish_async(ARG(3), ARG(4), nand_read(ARG(0), ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDWrite) { RET(nand_write(ARG(0), ARG(1), ARG(2))); }
HLE(NANDWriteAsync) { finish_async(ARG(3), ARG(4), nand_write(ARG(0), ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDSeek) { RET(nand_seek(ARG(0), (int32_t)ARG(1), ARG(2))); }
HLE(NANDSeekAsync) { finish_async(ARG(3), ARG(4), nand_seek(ARG(0), (int32_t)ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDReadDirAsync) { STR(p, ARG(0)); finish_async(ARG(3), ARG(4), nand_readdir(p, ARG(1), ARG(2))); RET(NAND_OK); }
HLE(NANDGetLength) {
    FILE* f = fh(ARG(0)); if (!f) { RET(NAND_ACCESS); return; }
    long cur = ftell(f); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, cur, SEEK_SET);
    wr32(ARG(1), (uint32_t)n); RET(NAND_OK);
}
HLE(NANDGetStatus) { STR(p, ARG(0)); char hp[512]; host_path(p, hp, sizeof hp); if (!exists(hp, NULL)) { RET(NAND_NOEXISTS); return; } memset(PPC_MEM(ARG(1)), 0, 12); wr8(ARG(1) + 11, 0x3F); RET(NAND_OK); }
HLE(NANDPrivateGetStatusAsync) { STR(p, ARG(0)); char hp[512]; host_path(p, hp, sizeof hp); int r = NAND_NOEXISTS; if (exists(hp, NULL)) { memset(PPC_MEM(ARG(1)), 0, 12); wr8(ARG(1) + 11, 0x3F); r = NAND_OK; } finish_async(ARG(2), ARG(3), r); RET(NAND_OK); }
HLE(NANDPrivateGetTypeAsync) { STR(p, ARG(0)); char hp[512]; host_path(p, hp, sizeof hp); int d = 0; int r = NAND_NOEXISTS; if (exists(hp, &d)) { wr32(ARG(1), d ? 2 : 1); r = NAND_OK; } finish_async(ARG(2), ARG(3), r); RET(NAND_OK); }
HLE(NANDSetUserData) { wr32(ARG(0), ARG(1)); }
HLE(NANDGetUserData) { RET(rd32(ARG(0))); }
HLE(NANDInitBanner) { RET(NAND_OK); }
