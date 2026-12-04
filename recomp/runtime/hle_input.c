/* HLE des entrées : clavier -> Wiimote (WPAD/KPAD, format « core »). */
#define _CRT_SECURE_NO_WARNINGS
#define INITGUID   /* avant tout include : définit les GUID (IID_IDirectInput8, c_dfDIJoystick) dans cette unité, sans dxguid.lib */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "gx.h"
#include "menu.h"
#include <math.h>

enum { B_LEFT = 0x0001, B_RIGHT = 0x0002, B_DOWN = 0x0004, B_UP = 0x0008, B_PLUS = 0x0010, B_TWO = 0x0100, B_ONE = 0x0200,
       B_B = 0x0400, B_A = 0x0800, B_MINUS = 0x1000, B_HOME = 0x8000 };

/* Script de test : "lectures:BOUTON:durée,..." (une lecture KPAD = une image du jeu). */
typedef struct { int start, len; uint32_t mask; } scripted;
static scripted script[512];
static int script_n;
static int reads;
int input_reads(void) { return reads; }
typedef struct { int start; float x, y; } waypoint;
static waypoint path_wp[32]; static int path_n;
/* --path "lectures:x:y,..." : trajectoire du pointeur pour les essais scriptés */
void input_set_path(const char* spec) {
    char buf[1024]; strncpy(buf, spec, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (char* tok = strtok(buf, ","); tok && path_n < 32; tok = strtok(NULL, ",")) {
        int st; float x, y;
        if (sscanf(tok, "%d:%f:%f", &st, &x, &y) == 3) { path_wp[path_n].start = st; path_wp[path_n].x = x; path_wp[path_n].y = y; path_n++; }
    }
}
float fixed_px = 0.2f, fixed_py = 0.1f;   /* --pointer x y (coordonnées KPAD) pour les essais scriptés */
int input_reads(void);
int diff_at;   /* --diff N : compare les fonctions appelées sans/avec appui dans [N,N+60) et [N+60,N+120) */

uint32_t button_by_name(const char* s) {
    static const struct { const char* n; uint32_t m; } t[] = { { "A", B_A }, { "B", B_B }, { "UP", B_UP }, { "DOWN", B_DOWN }, { "LEFT", B_LEFT }, { "RIGHT", B_RIGHT },
        { "PLUS", B_PLUS }, { "MINUS", B_MINUS }, { "ONE", B_ONE }, { "TWO", B_TWO }, { "HOME", B_HOME } };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcmp(s, t[i].n)) return t[i].m;
    return 0;
}

void input_set_script(const char* spec) {
    char buf[16384]; strncpy(buf, spec, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (char* tok = strtok(buf, ","); tok && script_n < 512; tok = strtok(NULL, ",")) {
        int st, len; char name[16];
        if (sscanf(tok, "%d:%15[A-Z]:%d", &st, name, &len) == 3) { script[script_n].start = st; script[script_n].len = len; script[script_n].mask = button_by_name(name); script_n++; }
    }
}


/* --auto fichier : scénario réactif. Chaque segment attend qu'une chaîne de texte (ASCII, codée en UTF-16 big-endian comme les messages du jeu) apparaisse
 * dans la mémoire du jeu, puis joue des actions datées relativement à ce moment. Les scénarios restent ainsi valables quand le rythme du jeu change.
 *   WAIT texte      (début d'un segment ; texte vide = pas de condition)
 *   IMG fichier.bmp [tol]  (condition supplémentaire : l'écran ressemble à cette capture ; vignette 32x24, écart moyen de luminance < tol, 10 par défaut)
 *   MIN n           (attendre au moins n lectures avant de tester le texte)      TMO n  (continuer de toute façon après n lectures)
 *   CLICK n [h]     (pendant l'attente : appui A de h lectures (8 par défaut) toutes les n lectures)
 *   WPTR x y        (pendant l'attente : pointeur fixe)      OSC x y   (pendant l'attente : le pointeur alterne entre WPTR et (x,y) toutes les 50 lectures)
 *   +dt PTR x y     (pointeur en repère KPAD)       +dt A|B|UP|... n   (bouton maintenu n lectures)
 * Le journal indique le déclenchement de chaque segment ([auto]). */
typedef struct { int dt, kind, len; uint32_t mask; float x, y; } autoact;
typedef struct { char text[96]; char img[200]; int imgtol; uint8_t ref[768]; int hasref, widetried, wideref; int min, tmo, na, end, click, hold, osc; float wx, wy, ox, oy; autoact act[64]; } autoseg;
static autoseg aseg[512]; static int aseg_n, aseg_cur, aseg_started, aseg_start, aseg_since;
int gp_screen_sig(uint8_t* sig);
/* Charge une capture BMP (32 bits, de bas en haut, comme écrite par --shot) et en calcule la vignette 32x24. */
static void load_ref_bmp(autoseg* s) {
    FILE* f = fopen(s->img, "rb"); if (!f) { hle_log("[auto] image de reference introuvable : %s\n", s->img); return; }
    uint8_t hd[54]; if (fread(hd, 1, 54, f) != 54) { fclose(f); return; }
    int w, h; memcpy(&w, hd + 18, 4); memcpy(&h, hd + 22, 4); if (h < 0) h = -h;
    uint8_t* px = (uint8_t*)malloc((size_t)w * h * 4);
    if (px && fread(px, 1, (size_t)w * h * 4, f) == (size_t)w * h * 4) {
        for (int cy = 0; cy < 24; cy++) for (int cx = 0; cx < 32; cx++) {
            unsigned long long sum = 0; int n = 0;
            int y0 = cy * h / 24, y1 = (cy + 1) * h / 24, x0 = cx * w / 32, x1 = (cx + 1) * w / 32;
            for (int y = y0; y < y1; y += 2) for (int x = x0; x < x1; x += 2) {
                const uint8_t* q = px + ((size_t)(h - 1 - y) * w + x) * 4;   /* BMP de bas en haut : ligne 0 = bas */
                sum += (unsigned)q[0] + q[1] + q[2]; n++;
            }
            s->ref[cy * 32 + cx] = (uint8_t)(n ? sum / (3ull * (unsigned)n) : 0);
        }
        s->hasref = 1;
    }
    free(px); fclose(f);
}
static int screen_matches(const autoseg* s) {
    uint8_t cur[768];
    extern int g_widescreen;
    if (g_widescreen && !s->widetried) {   /* 16:9 : référence dédiée refs/wide/<nom> si elle existe (le jeu redispose son interface en écran large) */
        autoseg* m = (autoseg*)s; m->widetried = 1;
        if (strstr(m->img, "/wide/")) m->wideref = m->hasref;   /* le scénario désigne déjà une référence 16:9 */
        else {
        char keep[200]; memcpy(keep, m->img, sizeof keep);
        const char* sl = strrchr(keep, '/'); const char* bs = strrchr(keep, 92); if (bs > sl) sl = bs;   /* 92 : barre oblique inverse */
        if (sl) { snprintf(m->img, sizeof m->img, "%.*s/wide/%s", (int)(sl - keep), keep, sl + 1);
                  FILE* t = fopen(m->img, "rb"); if (t) { fclose(t); load_ref_bmp(m); m->wideref = 1; } }
        memcpy(m->img, keep, sizeof keep);
        }
    }
    if (!s->hasref || !gp_screen_sig(cur)) return 0;
    if (g_widescreen && !s->wideref) {   /* sans référence dédiée : l'interface 4:3 occupe x = 0,1..0,9 (colonnes 3,2 à 28,8) */
        unsigned long long d = 0; int n = 0;
        for (int cy = 0; cy < 24; cy++) for (int cx = 4; cx < 28; cx++) { int rc = (int)((cx + 0.5f - 3.2f) * 32.0f / 25.6f); if (rc > 31) rc = 31; d += (unsigned)abs((int)cur[cy * 32 + cx] - (int)s->ref[cy * 32 + rc]); n++; }
        return (int)(d / (unsigned)n) < s->imgtol;
    }
    unsigned long long d = 0; for (int i = 0; i < 768; i++) d += (unsigned)abs((int)cur[i] - (int)s->ref[i]);
    return (int)(d / 768) < s->imgtol;
}
static float auto_x, auto_y; static uint32_t auto_mask;
void input_set_auto(const char* file) {
    FILE* f = fopen(file, "r"); if (!f) { hle_log("[auto] fichier introuvable : %s\n", file); return; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line); while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char* l = line; while (*l == ' ' || *l == '\t') l++;
        if (!*l || *l == '#') continue;
        if (!strncmp(l, "WAIT", 4)) {
            if (aseg_n >= 512) break;
            autoseg* s = &aseg[aseg_n++]; memset(s, 0, sizeof *s); s->tmo = 4000;
            char* t = l + 4; while (*t == ' ') t++; strncpy(s->text, t, sizeof s->text - 1);
        } else if (aseg_n) {
            autoseg* s = &aseg[aseg_n - 1];
            if (!strncmp(l, "MIN ", 4)) s->min = atoi(l + 4);
            else if (!strncmp(l, "TMO ", 4)) s->tmo = atoi(l + 4);
            else if (!strncmp(l, "IMG ", 4)) { s->imgtol = 10; char* sp = strchr(l + 4, ' '); if (sp) { *sp = 0; s->imgtol = atoi(sp + 1); } strncpy(s->img, l + 4, sizeof s->img - 1); load_ref_bmp(s); }
            else if (!strncmp(l, "CLICK ", 6)) { s->hold = 8; sscanf(l + 6, "%d %d", &s->click, &s->hold); }
            else if (!strncmp(l, "WPTR ", 5)) sscanf(l + 5, "%f %f", &s->wx, &s->wy);
            else if (!strncmp(l, "OSC ", 4)) { s->osc = 1; sscanf(l + 4, "%f %f", &s->ox, &s->oy); }
            else if (*l == '+' && s->na < 64) {
                int dt = 0; char name[16] = ""; float x = 0, y = 0; int len = 0;
                autoact* a = &s->act[s->na];
                if (sscanf(l, "+%d PTR %f %f", &dt, &x, &y) == 3) { a->dt = dt; a->kind = 1; a->x = x; a->y = y; s->na++; if (dt > s->end) s->end = dt; }
                else if (sscanf(l, "+%d %15s %d", &dt, name, &len) == 3 && button_by_name(name)) { a->dt = dt; a->kind = 0; a->len = len; a->mask = button_by_name(name); s->na++; if (dt + len > s->end) s->end = dt + len; }
            }
        }
    }
    fclose(f);
    hle_log("[auto] %d segments charges depuis %s\n", aseg_n, file);
}
static int find_text_guest(const char* ascii) {
    size_t n = strlen(ascii); if (!n || n > 90) return 1;
    uint8_t pat[200]; for (size_t i = 0; i < n; i++) { pat[2 * i] = 0; pat[2 * i + 1] = (uint8_t)ascii[i]; }
    static const struct { uint32_t base, size; } reg[2] = { { 0x80000000u, 0x1800000u }, { 0x90000000u, 0x4000000u } };
    for (int r = 0; r < 2; r++) {
        const uint8_t* b = PPC_MEM(reg[r].base); const uint8_t* e = b + reg[r].size - 2 * n; const uint8_t* p = b + 1;
        while (p < e && (p = (const uint8_t*)memchr(p, pat[1], (size_t)(e - p))) != NULL) {
            if (p[-1] == 0 && !memcmp(p - 1, pat, 2 * n)) return 1;
            p++;
        }
    }
    return 0;
}
static void auto_update(void) {
    auto_mask = 0;
    while (aseg_cur < aseg_n) {
        autoseg* s = &aseg[aseg_cur];
        if (!aseg_started) {
            int waited = reads - aseg_since, ok = 0;
            if (waited >= s->tmo) ok = 1;
            else if (waited >= s->min && (waited - s->min) % 10 == 0 && (!s->text[0] || find_text_guest(s->text)) && (!s->img[0] || screen_matches(s))) ok = 1;
            if (!ok) {   /* attente : clics et mouvements automatiques */
                if (s->click > 0 && (waited % s->click) < s->hold) auto_mask |= B_A;
                if (s->wx != 0 || s->wy != 0) { auto_x = s->wx; auto_y = s->wy; if (s->osc && ((waited / 50) & 1)) { auto_x = s->ox; auto_y = s->oy; } }
                return;
            }
            aseg_started = 1; aseg_start = reads;
            hle_log("[auto] segment %d/%d declenche a la lecture %d (attente %d) : \"%s\"\n", aseg_cur + 1, aseg_n, reads, waited, s->text);
        }
        int el = reads - aseg_start;
        if (el > s->end) { aseg_cur++; aseg_started = 0; aseg_since = reads; continue; }
        for (int i = 0; i < s->na; i++) {
            autoact* a = &s->act[i];
            if (a->kind == 1 && el >= a->dt) { auto_x = a->x; auto_y = a->y; }
            else if (a->kind == 0 && el >= a->dt && el < a->dt + a->len) auto_mask |= a->mask;
        }
        return;
    }
}

int input_reads_count(void) { return reads; }

/* === Manettes : Windows (XInput + DirectInput + pbr-padmap.cfg) ; Linux/macOS/Android (SDL2 GameController + tactile) === */
#include "pal.h"
#ifdef _WIN32
#include <windows.h>
#include <sys/stat.h>
#include <dinput.h>

typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad gp; } XState;
typedef struct { WORD left, right; } XVib;
static DWORD (WINAPI* p_xinput_get)(DWORD, XState*);
static DWORD (WINAPI* p_xinput_set)(DWORD, XVib*);
static int xinput_tried;

typedef struct {
    int present, is_di;
    XPad x;
    IDirectInputDevice8* dev;
    DIJOYSTATE di;
    char name[80];
} Pad;
static Pad pads[4];
static IDirectInput8* g_di;
static int di_tried;
static DWORD pad_absent_retry[4];

enum { MA, MB, M1, M2, MPLUS, MMINUS, MUP, MDOWN, MLEFT, MRIGHT, MHOME, MCOUNT };
static const char* ACT_NAMES[MCOUNT] = { "A", "B", "ONE", "TWO", "PLUS", "MINUS", "UP", "DOWN", "LEFT", "RIGHT", "HOME" };
static const uint32_t ACT_BIT[MCOUNT] = { B_A, B_B, B_ONE, B_TWO, B_PLUS, B_MINUS, B_UP, B_DOWN, B_LEFT, B_RIGHT, B_HOME };
#define MAXSRC 6
static char map_src[4][MCOUNT][MAXSRC][16];
static int map_n[4][MCOUNT];
static int map_file[4][MCOUNT];         /* l'action vient du fichier (remplace le defaut) */
static int map_loaded;
static DWORD map_mtime_check; static long map_mtime;

/* Sources par defaut : XInput standard (A=btn12+rt, B=btn13+lt, X=btn14, Y=btn15, Start=btn4, Back=btn5, Guide=btn10)
 * ou manette DirectInput generique (PS/Switch Pro/USB : Croix/B=btn1, Rond/A=btn2, Carre=btn0, Triangle=btn3, Start=btn9, Select=btn8, Home=btn12). */
static void map_defaults(int is_di, int act, char out[][16], int* n) {
    *n = 0;
    if (is_di) {
        switch (act) {
        case MA: strcpy(out[(*n)++], "btn1"); strcpy(out[(*n)++], "btn2"); break;
        case MB: strcpy(out[(*n)++], "btn0"); strcpy(out[(*n)++], "btn3"); break;
        case M1: strcpy(out[(*n)++], "btn4"); break;
        case M2: strcpy(out[(*n)++], "btn5"); break;
        case MPLUS: strcpy(out[(*n)++], "btn9"); break;
        case MMINUS: strcpy(out[(*n)++], "btn8"); break;
        case MUP: strcpy(out[(*n)++], "pov0"); strcpy(out[(*n)++], "axis1-"); break;
        case MDOWN: strcpy(out[(*n)++], "pov4"); strcpy(out[(*n)++], "axis1+"); break;
        case MLEFT: strcpy(out[(*n)++], "pov6"); strcpy(out[(*n)++], "axis0-"); break;
        case MRIGHT: strcpy(out[(*n)++], "pov2"); strcpy(out[(*n)++], "axis0+"); break;
        case MHOME: strcpy(out[(*n)++], "btn12"); break;
        }
        return;
    }
    switch (act) {
    case MA: strcpy(out[(*n)++], "btn12"); strcpy(out[(*n)++], "rt"); break;
    case MB: strcpy(out[(*n)++], "btn13"); strcpy(out[(*n)++], "lt"); break;
    case M1: strcpy(out[(*n)++], "btn14"); break;
    case M2: strcpy(out[(*n)++], "btn15"); break;
    case MPLUS: strcpy(out[(*n)++], "btn4"); break;
    case MMINUS: strcpy(out[(*n)++], "btn5"); break;
    case MUP: strcpy(out[(*n)++], "pov0"); strcpy(out[(*n)++], "axis1+"); break;
    case MDOWN: strcpy(out[(*n)++], "pov4"); strcpy(out[(*n)++], "axis1-"); break;
    case MLEFT: strcpy(out[(*n)++], "pov6"); strcpy(out[(*n)++], "axis0-"); break;
    case MRIGHT: strcpy(out[(*n)++], "pov2"); strcpy(out[(*n)++], "axis0+"); break;
    case MHOME: strcpy(out[(*n)++], "btn10"); break;
    }
}

static const char* padmap_path(void) {
    static const char* p;
    static int init;
    if (!init) { init = 1; p = getenv("PBR_PADMAP"); if (!p || !*p) p = "pbr-padmap.cfg"; }
    return p;
}

static void map_add_tok(int pad, int act, const char* tok, size_t len) {
    while (len && (*tok == ' ' || *tok == '\t')) { tok++; len--; }
    while (len && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
    if (!len || len >= 16) return;
    char tmp[16]; memcpy(tmp, tok, len); tmp[len] = 0;
    if (!strcmp(tmp, "none")) { map_file[pad][act] = 1; map_n[pad][act] = 0; return; }
    if (!map_file[pad][act]) map_n[pad][act] = 0;
    map_file[pad][act] = 1;
    if (map_n[pad][act] < MAXSRC) { strcpy(map_src[pad][act][map_n[pad][act]], tmp); map_n[pad][act]++; }
}

/* Découpe une liste de sources : virgule « , » (nouveau format) ou « + » (ancien format, sans couper axis0+..axis5+). */
static void map_parse_val(int pad, int act, const char* val) {
    if (!*val || !strcmp(val, "none")) { map_file[pad][act] = 1; map_n[pad][act] = 0; return; }
    const char* s = val;
    while (*s) {
        while (*s == ' ' || *s == '\t' || *s == ',') s++;
        if (!*s) break;
        const char* p = s;
        if (!strncmp(p, "axis", 4) && p[4] >= '0' && p[4] <= '5' && (p[5] == '+' || p[5] == '-')) {
            p += 6;
        } else {
            while (*p && *p != ',' && *p != '+' && *p != ' ' && *p != '\t') p++;
        }
        if (p > s) map_add_tok(pad, act, s, (size_t)(p - s));
        s = p;
        if (*s == ',' || *s == '+') s++;
    }
}

static void map_load(void) {
    map_loaded = 1;
    memset(map_n, 0, sizeof map_n); memset(map_file, 0, sizeof map_file);
    const char* path = padmap_path();
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char* h = strchr(line, '#'); if (h) *h = 0;
        char* eq = strchr(line, '='); if (!eq) continue;
        *eq = 0; char* key = line; while (*key == ' ' || *key == '\t') key++;
        { size_t kn = strlen(key); while (kn && (key[kn-1] == ' ' || key[kn-1] == '\t')) key[--kn] = 0; }
        char* val = eq + 1; while (*val == ' ' || *val == '\t') val++;
        size_t n = strlen(val); while (n && (val[n-1] == '\n' || val[n-1] == '\r' || val[n-1] == ' ' || val[n-1] == '\t')) val[--n] = 0;
        char* dot = strchr(key, '.'); if (!dot) continue; *dot = 0;
        if (strncmp(key, "pad", 3)) continue;
        int pad = atoi(key + 3); if (pad < 0 || pad > 3) continue;
        int act = -1; for (int i = 0; i < MCOUNT; i++) if (!strcmp(dot + 1, ACT_NAMES[i])) { act = i; break; }
        if (act < 0) continue;
        map_parse_val(pad, act, val);
    }
    fclose(f);
    hle_log("[pad] mapping charge depuis %s\n", path);
}

static void map_maybe_reload(void) {
    DWORD now = GetTickCount();
    if (map_loaded && (DWORD)(now - map_mtime_check) < 1000u) return;
    map_mtime_check = now;
    const char* path = padmap_path();
    struct _stat st;
    long mt = (_stat(path, &st) == 0) ? (long)st.st_mtime : -1;
    if (!map_loaded || mt != map_mtime) { map_mtime = mt; map_load(); }
}

/* Evalue une source sur l'etat courant de la manette. */
static int src_active(const Pad* p, const char* s) {
    if (!p->present || !s || !*s) return 0;
    if (!strncmp(s, "btn", 3)) {
        int n = atoi(s + 3); if (n < 0) return 0;
        if (p->is_di) return n < 32 && (p->di.rgbButtons[n] & 0x80) != 0;
        return n < 16 && ((p->x.buttons >> n) & 1);
    }
    if (!strncmp(s, "pov", 3)) {
        int n = atoi(s + 3); if (n < 0 || n > 7) return 0;
        if (p->is_di) { DWORD v = p->di.rgdwPOV[0]; if (v == 0xFFFFFFFFul || (v & 0xFFFFu) == 0xFFFFu) return 0; return (int)(((v + 2250u) / 4500u) % 8u) == n; }
        static const WORD combos[8] = { 0x1, 0x9, 0x8, 0xA, 0x2, 0x6, 0x4, 0x5 };  /* N NE E SE S SW W NW */
        return (p->x.buttons & 0xF) == combos[n];
    }
    if (!strncmp(s, "axis", 4) && strlen(s) == 6 && (s[5] == '+' || s[5] == '-')) {
        int k = s[4] - '0'; if (k < 0 || k > 5) return 0;
        int v;
        if (p->is_di) { const LONG* ax = &p->di.lX; v = (int)ax[k]; return s[5] == '+' ? v > 16000 : v < -16000; }
        switch (k) {
        case 0: v = p->x.lx; break; case 1: v = p->x.ly; break;
        case 2: v = p->x.lt * 257; break; case 3: v = p->x.rx; break;
        case 4: v = p->x.ry; break; default: v = p->x.rt * 257; break;
        }
        return s[5] == '+' ? v > 16000 : v < -16000;
    }
    if (!strcmp(s, "lt")) return p->is_di ? p->di.lZ > 16000 : p->x.lt > 100;
    if (!strcmp(s, "rt")) return p->is_di ? p->di.lRz > 16000 : p->x.rt > 100;
    return 0;
}

/* Boutons Wii d'une manette, selon le mapping (fichier pbr-padmap.cfg ou defauts). */
static uint32_t pad_buttons(int idx, const Pad* p) {
    if (!p->present || idx < 0 || idx > 3) return 0;
    map_maybe_reload();
    uint32_t m = 0;
    for (int a = 0; a < MCOUNT; a++) {
        int active = 0;
        if (map_file[idx][a]) {
            for (int i = 0; i < map_n[idx][a] && !active; i++) active = src_active(p, map_src[idx][a][i]);
        } else {
            char def[MAXSRC][16]; int dn = 0; map_defaults(p->is_di, a, def, &dn);
            for (int i = 0; i < dn && !active; i++) active = src_active(p, def[i]);
        }
        if (active) m |= ACT_BIT[a];
    }
    return m;
}

/* Détecte si un périphérique DirectInput est aussi une manette XInput (VID/PID avec « IG_ » dans le nom RawInput)
 * pour éviter qu'une même manette Xbox soit comptée deux fois (XInput + DirectInput). */
static int di_is_xinput(const GUID* prod) {
    UINT n = 0;
    if (GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) != 0 || !n) return 0;
    RAWINPUTDEVICELIST* list = (RAWINPUTDEVICELIST*)malloc(n * sizeof(RAWINPUTDEVICELIST));
    if (!list) return 0;
    int found = 0;
    if (GetRawInputDeviceList(list, &n, sizeof(RAWINPUTDEVICELIST)) != (UINT)-1) {
        for (UINT i = 0; i < n && !found; i++) {
            if (list[i].dwType != RIM_TYPEHID) continue;
            RID_DEVICE_INFO info; info.cbSize = sizeof info; UINT isz = sizeof info;
            if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICEINFO, &info, &isz) == (UINT)-1) continue;
            DWORD vidpid = MAKELONG((WORD)info.hid.dwVendorId, (WORD)info.hid.dwProductId);
            if (vidpid != prod->Data1) continue;
            char name[260]; UINT nsz = sizeof name;
            if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, name, &nsz) != (UINT)-1 && strstr(name, "IG_"))
                found = 1;
        }
    }
    free(list);
    return found;
}

/* Plage symétrique -32768..+32767 sur tous les axes DirectInput (sinon Windows les laisse en 0..65535 : repos = +32767). */
static BOOL CALLBACK di_axis_range_cb(const DIDEVICEOBJECTINSTANCEA* obj, void* ref) {
    IDirectInputDevice8* dev = (IDirectInputDevice8*)ref;
    DIPROPRANGE r;
    r.diph.dwSize = sizeof r; r.diph.dwHeaderSize = sizeof r.diph;
    r.diph.dwHow = DIPH_BYID; r.diph.dwObj = obj->dwType;
    r.lMin = -32768; r.lMax = 32767;
    IDirectInputDevice8_SetProperty(dev, DIPROP_RANGE, &r.diph);
    return DIENUM_CONTINUE;
}

/* Callback d'enumeration DirectInput : remplit une liste statique de peripheriques non-XInput. */
static IDirectInputDevice8* di_devs[4]; static char di_names[4][80]; static int di_n;
static BOOL CALLBACK di_enum_cb(const DIDEVICEINSTANCEA* di, void* ref) {
    (void)ref;
    if (di_n >= 4) return DIENUM_STOP;
    if (di_is_xinput(&di->guidProduct)) return DIENUM_CONTINUE;
    IDirectInputDevice8* dev = NULL;
    if (IDirectInput8_CreateDevice(g_di, &di->guidInstance, &dev, NULL) != DI_OK || !dev) return DIENUM_CONTINUE;
    IDirectInputDevice8_SetDataFormat(dev, &c_dfDIJoystick);
    IDirectInputDevice8_SetCooperativeLevel(dev, NULL, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    IDirectInputDevice8_EnumObjects(dev, di_axis_range_cb, dev, DIDFT_AXIS);
    IDirectInputDevice8_Acquire(dev);
    di_devs[di_n] = dev;
    strncpy(di_names[di_n], di->tszProductName, sizeof di_names[di_n] - 1); di_names[di_n][sizeof di_names[di_n] - 1] = 0;
    di_n++;
    hle_log("[pad] DirectInput : %s\n", di_names[di_n - 1]);
    return DIENUM_CONTINUE;
}

static int di_get(int di_idx, IDirectInputDevice8** dev, DIJOYSTATE* st, char* name, int namesz) {
    if (di_idx < 0 || di_idx >= di_n) return 0;
    IDirectInputDevice8* d = di_devs[di_idx];
    HRESULT hr = IDirectInputDevice8_Poll(d);
    if (hr == DIERR_NOTACQUIRED || hr == DIERR_INPUTLOST) IDirectInputDevice8_Acquire(d);
    hr = IDirectInputDevice8_GetDeviceState(d, sizeof(DIJOYSTATE), st);
    if (hr == DIERR_NOTACQUIRED || hr == DIERR_INPUTLOST) {
        IDirectInputDevice8_Acquire(d);
        hr = IDirectInputDevice8_GetDeviceState(d, sizeof(DIJOYSTATE), st);
    }
    if (hr != DI_OK) return 0;
    *dev = d;
    strncpy(name, di_names[di_idx], namesz - 1); name[namesz - 1] = 0;
    return 1;
}

static void di_init(void) {
    if (di_tried) return;
    di_tried = 1;
    HMODULE m = LoadLibraryA("dinput8.dll");
    if (!m) return;
    HRESULT (WINAPI* dic)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN) =
        (HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN))(void*)GetProcAddress(m, "DirectInput8Create");
    if (!dic) return;
    if (dic(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8, (void**)&g_di, NULL) != DI_OK || !g_di) return;
    IDirectInput8_EnumDevices(g_di, DI8DEVCLASS_GAMECTRL, di_enum_cb, NULL, DIEDFL_ATTACHEDONLY);
}

/* Sonde la manette idx (0..3) : XInput d'abord, puis périphériques DirectInput sur les canaux libres. */
static int gamepad_state(int idx, Pad* out) {
    if (idx < 0 || idx > 3) return 0;
    {   /* PBR_FAKEPADS=n : n manettes neutres simulees (essais des canaux 1 a 3 sans materiel) */
        static int fake = -1; if (fake < 0) { const char* e = getenv("PBR_FAKEPADS"); fake = e ? atoi(e) : 0; }
        if (idx < fake) {
            memset(out, 0, sizeof *out); out->present = 1;
            {   /* PBR_FAKEPADMASK=0x.... : boutons XInput simules sur les manettes fake (essais du mapping) */
                static int fm = -1; if (fm < 0) { const char* e = getenv("PBR_FAKEPADMASK"); fm = e ? (int)strtoul(e, NULL, 0) : 0; }
                out->x.buttons = (WORD)fm;
            }
            return 1;
        }
    }
    if (!xinput_tried) {
        xinput_tried = 1;
        HMODULE m = LoadLibraryA("xinput1_4.dll"); if (!m) m = LoadLibraryA("xinput9_1_0.dll");
        if (m) {
            p_xinput_get = (DWORD (WINAPI*)(DWORD, XState*))(void*)GetProcAddress(m, "XInputGetState");
            p_xinput_set = (DWORD (WINAPI*)(DWORD, XVib*))(void*)GetProcAddress(m, "XInputSetState");
        }
    }
    DWORD now = GetTickCount();
    if (pads[idx].present || (DWORD)(now - pad_absent_retry[idx]) > 900u) {
        pad_absent_retry[idx] = now;
        if (p_xinput_get) {
            XState st;
            if (p_xinput_get((DWORD)idx, &st) == 0) {
                pads[idx].present = 1; pads[idx].is_di = 0; pads[idx].x = st.gp;
                if (!pads[idx].name[0]) snprintf(pads[idx].name, sizeof pads[idx].name, "XInput #%d", idx + 1);
                *out = pads[idx]; return 1;
            }
        }
        di_init();
        /* Compte combien de canaux antérieurs sont pris par XInput pour associer les périphériques DI aux canaux restants. */
        int di_slot = 0;
        for (int j = 0; j < idx; j++) if (!(pads[j].present && !pads[j].is_di)) di_slot++;
        IDirectInputDevice8* dev; DIJOYSTATE st; char nm[80];
        if (di_get(di_slot, &dev, &st, nm, sizeof nm)) {
            pads[idx].present = 1; pads[idx].is_di = 1; pads[idx].dev = dev; pads[idx].di = st;
            strncpy(pads[idx].name, nm, sizeof pads[idx].name - 1); pads[idx].name[sizeof pads[idx].name - 1] = 0;
            *out = pads[idx]; return 1;
        }
        pads[idx].present = 0; pads[idx].name[0] = 0;
    }
    return 0;
}

/* Liste les manettes vues (--padlist) : XInput puis DirectInput. */
void input_padlist(void) {
    if (!xinput_tried) {
        xinput_tried = 1;
        HMODULE m = LoadLibraryA("xinput1_4.dll"); if (!m) m = LoadLibraryA("xinput9_1_0.dll");
        if (m) {
            p_xinput_get = (DWORD (WINAPI*)(DWORD, XState*))(void*)GetProcAddress(m, "XInputGetState");
            p_xinput_set = (DWORD (WINAPI*)(DWORD, XVib*))(void*)GetProcAddress(m, "XInputSetState");
        }
    }
    printf("Manettes detectees :\n");
    int any = 0, used[4] = {0};
    for (int i = 0; i < 4; i++) {
        if (p_xinput_get) {
            XState st;
            if (p_xinput_get((DWORD)i, &st) == 0) { printf("  pad%d : XInput #%d (boutons %04X)\n", i, i + 1, st.gp.buttons); used[i] = 1; any = 1; }
        }
    }
    di_init();
    int d = 0;
    for (int i = 0; i < 4 && d < di_n; i++) {
        if (used[i]) continue;
        DIDEVCAPS caps; caps.dwSize = sizeof caps;
        IDirectInputDevice8_GetCapabilities(di_devs[d], &caps);
        printf("  pad%d : DirectInput \"%s\" (%lu boutons, %lu axes, %lu POV)\n", i, di_names[d],
               (unsigned long)caps.dwButtons, (unsigned long)caps.dwAxes, (unsigned long)caps.dwPOVs);
        d++; any = 1;
    }
    if (!any) printf("  aucune manette branchee (clavier + souris restent utilisables : canal 0)\n");
    printf("Mapping : pbr-padmap.cfg (actions A B ONE TWO PLUS MINUS HOME UP DOWN LEFT RIGHT <- btnN, povN, axisN+/-, lt, rt)\n");
    fflush(stdout);
}

extern uint8_t platform_latch[8];   /* clics brefs mémorisés jusqu'à la prochaine lecture (index 1 = gauche, 2 = droit, 4 = milieu) */
static int gp_pointer_on[4]; static float gp_px[4], gp_py[4];   /* pointeur virtuel (stick) par manette */
static void pad_stick_r(const Pad* p, float* sx, float* sy) {
    if (p->is_di) { *sx = p->di.lRx / 32768.0f; *sy = -p->di.lRy / 32768.0f; }
    else { *sx = p->x.rx / 32768.0f; *sy = -p->x.ry / 32768.0f; }
}
#else /* POSIX / SDL2 / Android */
typedef struct {
    int present;
    uint32_t buttons;
    float lx, ly, rx, ry;
} Pad;
static int gamepad_state(int idx, Pad* out) {
    memset(out, 0, sizeof *out);
    if (!platform_sdl_get_pad(idx, &out->buttons, &out->lx, &out->ly, &out->rx, &out->ry)) return 0;
    out->present = 1;
    return 1;
}
static uint32_t pad_buttons(int idx, const Pad* p) {
    (void)idx;
    if (!p->present) return 0;
    uint32_t m = p->buttons;
    if (p->lx < -0.45f) m |= B_LEFT;
    if (p->lx >  0.45f) m |= B_RIGHT;
    if (p->ly < -0.45f) m |= B_UP;
    if (p->ly >  0.45f) m |= B_DOWN;
    return m;
}
static void pad_stick_r(const Pad* p, float* sx, float* sy) { *sx = p->rx; *sy = p->ry; }
void input_padlist(void) {
    printf("Manettes : gestion native SDL2 GameController (jusqu'a 4 manettes).\n");
    fflush(stdout);
}
extern uint8_t platform_latch[8];
static int gp_pointer_on[4]; static float gp_px[4], gp_py[4];
#endif

/* Canal 0 : clavier + souris + manette 1 ; canaux 1 à 3 : manettes 2 à 4 (XInput). */
static uint32_t current_buttons(int chan) {
    uint32_t m = 0;
    if (chan > 0) { Pad g; return gamepad_state(chan, &g) ? pad_buttons(chan, &g) : 0; }
    const uint8_t* k = platform_keys;
    /* A : Entrée, Espace, clic gauche. B : Retour arrière, X, C, clic droit ou molette cliquée. Croix : flèches, ZQSD (AZERTY) ou WASD
     * (QWERTY) ; molette = haut/bas. 1 / 2 : touches 1 et 2. + / - : touches + et - (ou P / M). HOME : Échap ou Tab. */
    if (k[0x0D] || k[0x20]) m |= B_A;
    if (k[0x08] || k['X'] || k['C']) m |= B_B;
    if (k[0x25] || k['Q'] || k['A']) m |= B_LEFT;
    if (k[0x27] || k['D']) m |= B_RIGHT;
    if (k[0x28] || k['S']) m |= B_DOWN;
    if (k[0x26] || k['Z'] || k['W']) m |= B_UP;
    if (k['1'] || k[0x61]) m |= B_ONE;
    if (k['2'] || k[0x62]) m |= B_TWO;
    if (k[0xBB] || k[0x6B] || k['P']) m |= B_PLUS;
    if (k[0xBD] || k[0x6D] || k['M']) m |= B_MINUS;
    if (k[0x1B] || k[0x09]) m |= B_HOME;
    if (k[1] || platform_latch[1]) m |= B_A;       /* clic gauche = A (même un clic plus court qu'une image) */
    if (k[2] || k[4] || platform_latch[2] || platform_latch[4]) m |= B_B;       /* clic droit / molette cliquée = B */
    platform_latch[1] = platform_latch[2] = platform_latch[4] = 0;
    { Pad g; if (gamepad_state(0, &g)) m |= pad_buttons(0, &g); }
    {   /* molette : un cran = appui bref sur haut ou bas (défilement des listes) */
        static int wheel_frames, wheel_dir; extern int platform_wheel_take(void);
        int t = platform_wheel_take();
        if (t) { wheel_dir = t > 0 ? B_UP : B_DOWN; wheel_frames = 4; }
        if (wheel_frames > 0) { m |= (uint32_t)wheel_dir; wheel_frames--; }
    }
    for (int i = 0; i < script_n; i++) if (reads >= script[i].start && reads < script[i].start + script[i].len) m |= script[i].mask;
    m |= auto_mask;
    return m;
}

/* Boutons de la manette 1 (menu en jeu), au format XInput (0x1..0x8 croix, 0x10 Start, 0x20 Back, 0x400 Guide,
 * 0x1000 A, 0x2000 B, 0x4000 X, 0x8000 Y), reconstruits depuis le mapping : 0 si absente. */
int input_pad0_raw(unsigned short* buttons) {
    Pad g; if (!gamepad_state(0, &g)) return 0;
    uint32_t m = pad_buttons(0, &g);
    unsigned short pb = 0;
    if (m & B_UP) pb |= 0x1;
    if (m & B_DOWN) pb |= 0x2;
    if (m & B_LEFT) pb |= 0x4;
    if (m & B_RIGHT) pb |= 0x8;
    if (m & B_PLUS) pb |= 0x10;
    if (m & B_MINUS) pb |= 0x20;
    if (m & B_HOME) pb |= 0x400;
    if (m & B_A) pb |= 0x1000;
    if (m & B_B) pb |= 0x2000;
    if (m & B_ONE) pb |= 0x4000;
    if (m & B_TWO) pb |= 0x8000;
    *buttons = pb; return 1;
}

static void wf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); wr32(a, u); }

/* int KPADRead(s32 chan, KPADStatus* buf, u32 count) : renvoie le nombre d'échantillons écrits. Canal 0 : clavier, souris et manette 1 ;
 * canaux 1 à 3 : manettes XInput 2 à 4 (stick droit = pointeur). */
static int dpd_on[4];   /* DPD (pointeur IR) activé par le jeu, par canal */
volatile int g_input_blocked;   /* menu en jeu ouvert : le jeu ne reçoit aucune entrée du clavier/de la souris */
HLE(KPADRead) {
    uint32_t chan = ARG(0), buf = ARG(1);
    static uint32_t prev[4];
    if (chan > 3 || !buf) { RET(0); return; }
    { static uint8_t seen[4]; if (!seen[chan]) { seen[chan] = 1; hle_log("[input] premiere lecture KPAD du canal %u%s\n", chan, chan ? "" : " (clavier, souris, manette 1)"); } }
    Pad pad0; int have_pad = gamepad_state((int)chan, &pad0);
    if (chan > 0 && !have_pad) { RET(0); return; }
    if (chan == 0) {
        reads++;
        if (aseg_n) auto_update();
#ifdef PPC_TRACE
        { extern void ppc_snap(int); extern void ppc_snap_report(void);
          if (diff_at && reads == diff_at) ppc_snap(0);
          if (diff_at && reads == diff_at + 60) ppc_snap(1);
          if (diff_at && reads == diff_at + 120) ppc_snap_report(); }
#endif
    }
    uint32_t hold = (chan == 0 && g_input_blocked) ? 0 : current_buttons((int)chan);
    memset(PPC_MEM(buf), 0, 0xF0);
    wr32(buf + 0x00, hold);
    wr32(buf + 0x04, hold & ~prev[chan]);
    wr32(buf + 0x08, prev[chan] & ~hold);
    wf(buf + 0x14, 1.0f);          /* accélération Z : 1 g (manette posée à plat) */
    wr8(buf + 0x5C, 0);            /* dev_type : Wiimote seule */
    wr8(buf + 0x5D, 0);            /* wpad_err : aucune */
    {
        float px = 0, py = 0;
        int on = chan == 0 && !g_input_blocked ? platform_pointer(&px, &py) : 0;
        {   /* stick droit : pointeur virtuel, prioritaire tant que la souris ne bouge pas */
            static float last_mx = 9.0f, last_my = 9.0f;
            if (chan == 0 && on && (px != last_mx || py != last_my)) { gp_pointer_on[0] = 0; last_mx = px; last_my = py; }
            if (have_pad) {
                float sx, sy; pad_stick_r(&pad0, &sx, &sy);
                float dz = (float)(g_set.deadzone >= 5 && g_set.deadzone <= 40 ? g_set.deadzone : 20) * 0.01f;
                float spd = 0.03f * (float)(g_set.ptrsens >= 50 && g_set.ptrsens <= 200 ? g_set.ptrsens : 100) * 0.01f;
                if (g_set.invy) sy = -sy;
                if (sx > -dz && sx < dz) sx = 0;
                if (sy > -dz && sy < dz) sy = 0;
                if (sx != 0 || sy != 0) {
                    if (!gp_pointer_on[chan]) { gp_pointer_on[chan] = 1; if (on) { gp_px[chan] = px; gp_py[chan] = py; } }
                    gp_px[chan] += sx * spd; gp_py[chan] += sy * spd;
                    if (gp_px[chan] < -1) gp_px[chan] = -1;
                    if (gp_px[chan] > 1) gp_px[chan] = 1;
                    if (gp_py[chan] < -1) gp_py[chan] = -1;
                    if (gp_py[chan] > 1) gp_py[chan] = 1;
                }
            }
            if (gp_pointer_on[chan]) { px = gp_px[chan]; py = gp_py[chan]; on = 1; }
        }
        if (chan == 0 && script_n && reads > 100) {   /* essais scriptés */
            float bx = fixed_px, by = fixed_py;
            for (int i = 0; i < path_n; i++) if (reads >= path_wp[i].start) { bx = path_wp[i].x; by = path_wp[i].y; }
            px = bx + 0.01f * (float)((reads / 4) % 3); py = by + 0.01f * (float)((reads / 3) % 3); on = 1;
        }
        if (chan == 0 && aseg_n) {
            px = auto_x + 0.01f * (float)((reads / 4) % 3); py = auto_y + 0.01f * (float)((reads / 3) % 3); on = 1;
            /* Les scénarios --auto sont écrits pour le 4:3. En 16:9 le jeu redispose son interface sur x = 0,1..0,9 de la largeur à hauteur égale
             * (mesuré sur captures) et réduit sa zone de pointage (407,3 px/unité en x, 305,1 en y, mesures du 23 novembre) :
             * même élément visé = x' = (512 + 409,6 x - 519,4) / 407,3, y' = 288 y / 305,1. */
            extern int g_widescreen;
            if (g_widescreen) { px = (512.0f + 409.6f * px - 519.4f) / 407.3f; py = 288.0f * py / 305.1f; }
        }
        if (on) { wf(buf + 0x20, px); wf(buf + 0x24, py); wf(buf + 0x48, 1.0f); }
        wr8(buf + 0x5E, on ? 1 : 0); /* pointeur IR valide si la souris est sur l'image */
        { static int lg = -1; if (lg < 0) lg = getenv("PBR_PTRLOG") != NULL;   /* PBR_PTRLOG=1 : état du pointeur toutes les 30 lectures (diagnostic) */
          if (lg && chan == 0 && (reads % 30) == 0) { extern int platform_mouse(int*, int*); int mx = -1, my = -1, ms = platform_mouse(&mx, &my);
            hle_log("[ptr] lecture %d souris %d (%d,%d) bloque %d valide %d pos %.3f %.3f dpd %d manette %d\n", reads, ms, mx, my, g_input_blocked, on, px, py, dpd_on[0], gp_pointer_on[0]); } }
    }
    wr8(buf + 0x5F, 0);            /* format : boutons */
    { static int logged; if ((hold & ~prev[chan]) && logged++ < 20) hle_log("[input] canal %u declenchement %04X a la lecture %d (count=%u)\n", chan, hold & ~prev[chan], reads, ARG(2)); }
    prev[chan] = hold;
    RET(1);
}

/* Pointeur IR : le jeu active/désactive le DPD et relit l'état avec WPADIsDpdEnabled. */

HLE(KPADEnableDPD) { if (ARG(0) < 4) dpd_on[ARG(0)] = 1; RET(0); }
HLE(KPADDisableDPD) { if (ARG(0) < 4) dpd_on[ARG(0)] = 0; RET(0); }
HLE(WPADIsDpdEnabled) { RET(ARG(0) < 4 ? dpd_on[ARG(0)] : 0); }

/* s32 WPADProbe(s32 chan, u32* type) : canal 0 toujours présent (clavier/souris) ; canaux 1 à 3 = manettes XInput branchées */
HLE(WPADProbe) {
    uint32_t chan = ARG(0), type = ARG(1);
    Pad g;
    if (chan == 0 || (chan < 4 && gamepad_state((int)chan, &g))) { if (type) wr32(type, 0); RET(0); }
    else { if (type) wr32(type, 255); RET((uint32_t)-1); }
}

/* void WPADControlMotor(s32 chan, u32 command) : pilote la vibration si activée dans les réglages. */
HLE(WPADControlMotor) {
    extern Settings g_set;
    extern volatile int g_paused;
    extern volatile int g_bg_paused;
    uint32_t chan = ARG(0), cmd = ARG(1);
    if (chan >= 4) return;
    int on = (cmd != 0) && g_set.rumble && !g_paused && !g_bg_paused;
    int rstr = (g_set.rumble_str >= 25 && g_set.rumble_str <= 100) ? g_set.rumble_str : 100;
#ifdef _WIN32
    if (!p_xinput_set) return;
    XVib v = { (WORD)(on ? (28000 * rstr / 100) : 0), (WORD)(on ? (42000 * rstr / 100) : 0) };
    p_xinput_set(chan, &v);
#else
    platform_sdl_rumble((int)chan, on, rstr);
#endif
}

/* Rappels asynchrones WPAD (utilisés par le menu HOME et ses Paramètres) : exécutés par le planificateur. */
typedef struct { uint32_t cb, a0, a1; } wpad_cb_t;
static void wpad_fire_cb(void* p) {
    wpad_cb_t* q = (wpad_cb_t*)p;
    if (q->cb >= 0x80000000u && q->cb < 0x94000000u) irq_call(q->cb, q->a0, q->a1, 0);
    free(q);
}
static void wpad_post_cb(uint32_t cb, uint32_t a0, uint32_t a1, uint64_t delay_us) {
    if (cb < 0x80000000u || cb >= 0x94000000u) return;
    wpad_cb_t* q = (wpad_cb_t*)malloc(sizeof *q);
    if (!q) return;
    q->cb = cb; q->a0 = a0; q->a1 = a1;
    sched_post(host_now_us() + delay_us, wpad_fire_cb, q);
}

static uint8_t wpad_spk_vol = 89;
static uint32_t wpad_sync_cb;

HLE(WPADGetStatus) { RET(3); /* WPAD_STATE_SETUP */ }

/* s32 WPADGetInfoAsync(s32 chan, WPADInfo* info, WPADCallback cb) : batterie pleine et DPD actif dans le menu HOME. */
HLE(WPADGetInfoAsync) {
    uint32_t chan = ARG(0), info = ARG(1), cb = ARG(2);
    Pad g;
    if (chan != 0 && (chan >= 4 || !gamepad_state((int)chan, &g))) { RET((uint32_t)-1); return; }
    if (info >= 0x80000000u && info + 0x18u <= 0x94000000u) {
        memset(PPC_MEM(info), 0, 0x18);
        wr32(info + 0x00, 1u);                /* dpd */
        wr8(info + 0x14, 4u);                 /* battery (0..4, 4 = pleine) */
        wr8(info + 0x15, (uint8_t)(1u << chan)); /* led */
    }
    wpad_post_cb(cb, chan, 0, 1000);
    RET(0);
}

HLE(WPADControlSpeaker) { wpad_post_cb(ARG(2), ARG(0), 0, 1000); RET(0); }
HLE(WPADGetSpeakerVolume) { RET(wpad_spk_vol); }
HLE(WPADSetSpeakerVolume) { wpad_spk_vol = (uint8_t)(ARG(0) & 0x7Fu); }
HLE(WPADEnableMotor) { g_set.rumble = ARG(0) ? 1 : 0; }
HLE(WPADIsMotorEnabled) { RET(g_set.rumble ? 1u : 0u); }
HLE(WPADSaveConfig) { settings_save(); wpad_post_cb(ARG(0), 0, 0, 1000); }
HLE(WPADDisconnect) { (void)c; }

/* Synchronisation simple (menu HOME -> Paramètres -> Changer l'ordre) : sans TRUE ni rappel, l'écran « 1 et 2 » soft-locke définitivement. */
HLE(WPADSetSimpleSyncCallback) { uint32_t prev = wpad_sync_cb; wpad_sync_cb = ARG(0); RET(prev); }
HLE(WPADStartSimpleSync) { wpad_post_cb(wpad_sync_cb, 1, 0, 50000); RET(1); }
HLE(WPADStartFastSimpleSync) { wpad_post_cb(wpad_sync_cb, 1, 0, 50000); RET(1); }
HLE(WPADStopSimpleSync) { RET(1); }
