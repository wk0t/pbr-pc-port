/* HLE des entrées : clavier -> Wiimote (WPAD/KPAD, format « core »). */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "gx.h"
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

/* Manette XInput (facultative) : croix, A/B/X/Y, Start/Back/Guide ; le stick droit déplace le pointeur. */
#include <windows.h>
typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad gp; } XState;
static DWORD (WINAPI* p_xinput_get)(DWORD, XState*);
static int xinput_tried;
static int pad_ok[4]; static DWORD pad_next[4];   /* manettes absentes : sondées au plus une fois par seconde (XInputGetState est lent sans manette) */
static int gamepad_state(int idx, XPad* out) {
    if (idx < 0 || idx > 3) return 0;
    {   /* PBR_FAKEPADS=n : n manettes neutres simulees (essais des canaux 1 a 3 sans materiel) */
        static int fake = -1; if (fake < 0) { const char* e = getenv("PBR_FAKEPADS"); fake = e ? atoi(e) : 0; }
        if (idx < fake) { memset(out, 0, sizeof *out); return 1; }
    }
    if (!xinput_tried) {
        xinput_tried = 1;
        HMODULE m = LoadLibraryA("xinput1_4.dll"); if (!m) m = LoadLibraryA("xinput9_1_0.dll");
        if (m) p_xinput_get = (DWORD (WINAPI*)(DWORD, XState*))GetProcAddress(m, "XInputGetState");
    }
    XState st;
    if (!p_xinput_get) return 0;
    DWORD now = GetTickCount();
    if (!pad_ok[idx] && (int)(now - pad_next[idx]) < 0) return 0;
    if (p_xinput_get((DWORD)idx, &st) != 0) { pad_ok[idx] = 0; pad_next[idx] = now + 1000; return 0; }
    pad_ok[idx] = 1; *out = st.gp; return 1;
}
extern uint8_t platform_latch[8];   /* clics brefs mémorisés jusqu'à la prochaine lecture (index 1 = gauche, 2 = droit, 4 = milieu) */
static int gp_pointer_on[4]; static float gp_px[4], gp_py[4];   /* pointeur virtuel (stick) par manette */

static uint32_t pad_buttons(const XPad* g) {
    uint32_t m = 0;
    if (g->buttons & 0x1000) m |= B_A;       /* A */
    if (g->buttons & 0x2000) m |= B_B;       /* B */
    if (g->buttons & 0x4000) m |= B_ONE;     /* X */
    if (g->buttons & 0x8000) m |= B_TWO;     /* Y */
    if (g->buttons & 0x0001) m |= B_UP;
    if (g->buttons & 0x0002) m |= B_DOWN;
    if (g->buttons & 0x0004) m |= B_LEFT;
    if (g->buttons & 0x0008) m |= B_RIGHT;
    if (g->buttons & 0x0010) m |= B_PLUS;    /* Start */
    if (g->buttons & 0x0020) m |= B_MINUS;   /* Back */
    if (g->buttons & 0x0400) m |= B_HOME;    /* Guide */
    if (g->rt > 100) m |= B_A;               /* gâchette droite = A, gauche = B */
    if (g->lt > 100) m |= B_B;
    return m;
}

/* Canal 0 : clavier + souris + manette 1 ; canaux 1 à 3 : manettes 2 à 4 (XInput). */
static uint32_t current_buttons(int chan) {
    uint32_t m = 0;
    if (chan > 0) { XPad g; return gamepad_state(chan, &g) ? pad_buttons(&g) : 0; }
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
    { XPad g; if (gamepad_state(0, &g)) m |= pad_buttons(&g); }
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

/* Boutons XInput bruts de la manette 1 (menu en jeu) ; 0 si absente. */
int input_pad0_raw(unsigned short* buttons) { XPad g; if (!gamepad_state(0, &g)) return 0; *buttons = g.buttons; return 1; }

static void wf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); wr32(a, u); }

/* int KPADRead(s32 chan, KPADStatus* buf, u32 count) : renvoie le nombre d'échantillons écrits. Canal 0 : clavier, souris et manette 1 ;
 * canaux 1 à 3 : manettes XInput 2 à 4 (stick droit = pointeur). */
static int dpd_on[4];   /* DPD (pointeur IR) activé par le jeu, par canal */
int g_input_blocked;   /* menu en jeu ouvert : le jeu ne reçoit aucune entrée du clavier/de la souris */
HLE(KPADRead) {
    uint32_t chan = ARG(0), buf = ARG(1);
    static uint32_t prev[4];
    if (chan > 3 || !buf) { RET(0); return; }
    { static uint8_t seen[4]; if (!seen[chan]) { seen[chan] = 1; hle_log("[input] premiere lecture KPAD du canal %u%s\n", chan, chan ? "" : " (clavier, souris, manette 1)"); } }
    XPad pad0; int have_pad = gamepad_state((int)chan, &pad0);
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
                float sx = pad0.rx / 32768.0f, sy = -pad0.ry / 32768.0f;
                if (sx > -0.2f && sx < 0.2f) sx = 0; if (sy > -0.2f && sy < 0.2f) sy = 0;
                if (sx != 0 || sy != 0) {
                    if (!gp_pointer_on[chan]) { gp_pointer_on[chan] = 1; if (on) { gp_px[chan] = px; gp_py[chan] = py; } }
                    gp_px[chan] += sx * 0.03f; gp_py[chan] += sy * 0.03f;
                    if (gp_px[chan] < -1) gp_px[chan] = -1; if (gp_px[chan] > 1) gp_px[chan] = 1; if (gp_py[chan] < -1) gp_py[chan] = -1; if (gp_py[chan] > 1) gp_py[chan] = 1;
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
    XPad g;
    if (chan == 0 || (chan < 4 && gamepad_state((int)chan, &g))) { if (type) wr32(type, 0); RET(0); }
    else { if (type) wr32(type, 255); RET((uint32_t)-1); }
}
