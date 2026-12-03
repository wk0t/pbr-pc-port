/* Menu en jeu (F1, ou Retour + Démarrer sur une manette) : réglages modifiables en direct et enregistrés dans pbr-settings.cfg
 * (le lanceur lit et écrit le même fichier). Dessiné par-dessus l'image du jeu, sur le fil qui présente (fil GP en général).
 * La police provient de Windows (GDI) : l'interface du menu est un outil, pas un contenu du jeu ; aucun asset du jeu n'est remplacé. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glf.h"
#include "hle.h"
#include "gx.h"
#include "menu.h"

#define GL_R8 0x8229
#define GL_RED 0x1903

Settings g_set = {
    1, 0, 0, 1, 100, 0, 0, 1, 0, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 100, 100, 100, 100, 0, 0,
    0, 60, 0, 0, 0, 100, 0, 1
};
volatile int g_paused;
volatile int g_bg_paused;
volatile int g_menu_open;
extern volatile int g_input_blocked;
extern int g_uncapped, g_audio_volume, g_audio_silent, g_reverb;
extern uint8_t platform_keys[256], platform_latch[8];
int platform_wheel_take(void);
int platform_mouse(int* x, int* y);
void platform_request_fullscreen(int want);
void platform_request_screenshot(void);
void platform_window_size(int* w, int* h);
int input_pad0_raw(unsigned short* buttons);
void gxr_request_quality(int scale, int aniso);
void gxr_request_msaa(int samples);
void gxr_force_redraw(void);
void gxr_invalidate_state(void);
void sched_quit(void);

#define SETTINGS_FILE "pbr-settings.cfg"

void settings_load(void) {
    FILE* f = pbr_fopen(SETTINGS_FILE, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        int v = atoi(eq + 1);
        if (!strcmp(line, "scale")) g_set.scale = v < 1 ? 1 : v > 8 ? 8 : v;
        else if (!strcmp(line, "aniso")) g_set.aniso = (v == 2 || v == 4 || v == 8 || v == 16) ? v : 0;
        else if (!strcmp(line, "fullscreen")) g_set.fullscreen = v != 0;
        else if (!strcmp(line, "limit60")) g_set.limit60 = v != 0;
        else if (!strcmp(line, "volume")) g_set.volume = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "mute")) g_set.mute = v != 0;
        else if (!strcmp(line, "fps")) g_set.show_fps = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "reverb")) g_set.reverb = v != 0;
        else if (!strcmp(line, "widescreen")) g_set.widescreen = v != 0;
        else if (!strcmp(line, "upscale")) g_set.upscale = v < 0 ? 0 : v > 5 ? 5 : v;
        else if (!strcmp(line, "sharp")) g_set.sharp = v < 0 ? 0 : v > 4 ? 4 : v;
        else if (!strcmp(line, "language")) g_set.language = v < 1 ? 1 : v > 6 ? 6 : v;
        else if (!strcmp(line, "soundmode")) g_set.soundmode = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "vsync")) g_set.vsync = v != 0;
        else if (!strcmp(line, "aspect")) g_set.aspect = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "oscursor")) g_set.oscursor = v != 0;
        else if (!strcmp(line, "priority")) g_set.priority = v != 0;
        else if (!strcmp(line, "bgpause")) g_set.bgpause = v != 0;
        else if (!strcmp(line, "bright")) g_set.bright = v < 50 ? 50 : v > 150 ? 150 : v;
        else if (!strcmp(line, "contrast")) g_set.contrast = v < 50 ? 50 : v > 150 ? 150 : v;
        else if (!strcmp(line, "satur")) g_set.satur = v < 0 ? 0 : v > 200 ? 200 : v;
        else if (!strcmp(line, "gamma")) g_set.gamma = v < 50 ? 50 : v > 200 ? 200 : v;
        else if (!strcmp(line, "pixfilter")) g_set.pixfilter = v != 0;
        else if (!strcmp(line, "aa")) g_set.aa = v < 0 ? 0 : v > 3 ? 3 : v;
        else if (!strcmp(line, "msaa")) g_set.msaa = (v == 2 || v == 4 || v == 8) ? v : 0;
        else if (!strcmp(line, "fpscap")) g_set.fpscap = (v == -1 || v == 0 || v == 60 || v == 90 || v == 120 || v == 144 || v == 165 || v == 240) ? v : 60;
        else if (!strcmp(line, "framegen")) g_set.framegen = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "ssao")) g_set.ssao = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "tonemap")) g_set.tonemap = v < 0 ? 0 : v > 3 ? 3 : v;
        else if (!strcmp(line, "vibrance")) g_set.vibrance = v < 0 ? 0 : v > 200 ? 200 : v;
        else if (!strcmp(line, "crt")) g_set.crt = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "rumble")) g_set.rumble = v != 0;
        else if (!strcmp(line, "clock")) { long long c = strtoll(eq + 1, NULL, 10); g_set.clock = (c >= 200001010000LL && c <= 203512312359LL) ? c : 0; }
    }
    fclose(f);
}

void settings_save(void) {
    FILE* f = pbr_fopen(SETTINGS_FILE, "w");
    if (!f) return;
    fprintf(f, "scale=%d\naniso=%d\nfullscreen=%d\nlimit60=%d\nvolume=%d\nmute=%d\nfps=%d\nreverb=%d\nwidescreen=%d\nupscale=%d\nsharp=%d\nlanguage=%d\nsoundmode=%d\nclock=%lld\nvsync=%d\naspect=%d\noscursor=%d\npriority=%d\nbgpause=%d\n", g_set.scale, g_set.aniso, g_set.fullscreen, g_set.limit60, g_set.volume, g_set.mute, g_set.show_fps, g_set.reverb, g_set.widescreen, g_set.upscale, g_set.sharp, g_set.language, g_set.soundmode, g_set.clock, g_set.vsync, g_set.aspect, g_set.oscursor, g_set.priority, g_set.bgpause);
    fprintf(f, "bright=%d\ncontrast=%d\nsatur=%d\ngamma=%d\npixfilter=%d\naa=%d\n", g_set.bright, g_set.contrast, g_set.satur, g_set.gamma, g_set.pixfilter, g_set.aa);
    fprintf(f, "msaa=%d\nfpscap=%d\nframegen=%d\nssao=%d\ntonemap=%d\nvibrance=%d\ncrt=%d\nrumble=%d\n", g_set.msaa, g_set.fpscap, g_set.framegen, g_set.ssao, g_set.tonemap, g_set.vibrance, g_set.crt, g_set.rumble);
    fclose(f);
}

/* Applique tous les réglages au moteur (démarrage et après chaque modification). */
static void settings_apply(int startup) {
    g_uncapped = !g_set.limit60;
    g_audio_volume = g_set.volume;
    g_audio_silent = g_set.mute;
    g_reverb = g_set.reverb && !getenv("PBR_NOREVERB");
    { extern void gxr_set_upscale(int mode, int sharp); gxr_set_upscale(g_set.upscale, g_set.sharp); }
    SetPriorityClass(GetCurrentProcess(), g_set.priority ? HIGH_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    if (startup) {
        gxr_set_msaa(g_set.msaa);
    } else {
        gxr_request_quality(g_set.scale, g_set.aniso);
        gxr_request_msaa(g_set.msaa);
        platform_request_fullscreen(g_set.fullscreen);
        gxr_invalidate_state();   /* rebinding des textures (mise à l'échelle nette) et état GL après changement */
    }
}
void settings_apply_startup(void) { settings_apply(1); }

/* ------------------------------------------------------------------ rendu : police GDI + lots de rectangles/glyphes */

#define CELL_W 40
#define CELL_H 48
#define FONT_PX 32
static GLuint font_tex, ui_prog, ui_vao, ui_vbo, u_res, u_off, u_sc;
static float adv[256];
static int ui_ready;
typedef struct { float x, y, u, v, r, g, b, a; } UV;
static UV* vb; static int vn, vcap;

static void ui_init(void) {
    ui_ready = 1;
    int aw = CELL_W * 16, ah = CELL_H * 16;
    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = aw; bi.bmiHeader.biHeight = -ah; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HFONT font = CreateFontW(-FONT_PX, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, font);
    memset(bits, 0, (size_t)aw * ah * 4);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
    for (int c = 32; c < 256; c++) {
        WCHAR w = (WCHAR)c; INT wd = 0;
        GetCharWidth32W(dc, c, c, &wd);
        adv[c] = (float)wd;
        TextOutW(dc, (c & 15) * CELL_W + 4, (c >> 4) * CELL_H + 2, &w, 1);
    }
    uint8_t* a8 = (uint8_t*)malloc((size_t)aw * ah);
    const uint8_t* src = (const uint8_t*)bits;
    for (int i = 0; i < aw * ah; i++) a8[i] = src[i * 4 + 1];
    for (int y = 0; y < CELL_H; y++) for (int x = 0; x < CELL_W; x++) a8[y * aw + x] = 255;   /* cellule 0 : pleine, sert aux rectangles */
    SelectObject(dc, ob); SelectObject(dc, of); DeleteObject(bmp); DeleteObject(font); DeleteDC(dc);
    glGenTextures(1, &font_tex); glBindTexture(GL_TEXTURE_2D, font_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, ah, 0, GL_RED, GL_UNSIGNED_BYTE, a8);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(a8);
    const char* vs = "#version 330 core\nlayout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c;\n"
                     "uniform vec2 u_res; uniform vec2 u_off; uniform float u_sc; out vec2 v_t; out vec4 v_c;\n"
                     "void main(){ vec2 q=p*u_sc+u_off; gl_Position=vec4(q.x/u_res.x*2.0-1.0, 1.0-q.y/u_res.y*2.0, 0.0, 1.0); v_t=t; v_c=c; }\n";
    const char* fs = "#version 330 core\nin vec2 v_t; in vec4 v_c; out vec4 o; uniform sampler2D u_tex;\n"
                     "void main(){ o=vec4(v_c.rgb, v_c.a*texture(u_tex,v_t).r); }\n";
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 1, &vs, NULL); glCompileShader(v); glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
    ui_prog = glCreateProgram(); glAttachShader(ui_prog, v); glAttachShader(ui_prog, f); glLinkProgram(ui_prog);
    GLint ok = 0; glGetProgramiv(ui_prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[512]; glGetProgramInfoLog(ui_prog, sizeof log, NULL, log); hle_log("[menu] shader : %s\n", log); }
    u_res = (GLuint)glGetUniformLocation(ui_prog, "u_res"); u_off = (GLuint)glGetUniformLocation(ui_prog, "u_off"); u_sc = (GLuint)glGetUniformLocation(ui_prog, "u_sc");
    glUseProgram(ui_prog); glUniform1i(glGetUniformLocation(ui_prog, "u_tex"), 0);
    glGenVertexArrays(1, &ui_vao); glBindVertexArray(ui_vao);
    glGenBuffers(1, &ui_vbo); glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(UV), (const void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(UV), (const void*)8);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(UV), (const void*)16);
}

static void quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t rgba) {
    if (vn + 6 > vcap) { vcap = vcap ? vcap * 2 : 4096; vb = (UV*)realloc(vb, (size_t)vcap * sizeof(UV)); }
    float r = ((rgba >> 24) & 255) / 255.0f, g = ((rgba >> 16) & 255) / 255.0f, b = ((rgba >> 8) & 255) / 255.0f, a = (rgba & 255) / 255.0f;
    UV q[4] = { { x, y, u0, v0, r, g, b, a }, { x + w, y, u1, v0, r, g, b, a }, { x + w, y + h, u1, v1, r, g, b, a }, { x, y + h, u0, v1, r, g, b, a } };
    static const int ix[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++) vb[vn++] = q[ix[i]];
}
static void rect(float x, float y, float w, float h, uint32_t rgba) { quad(x, y, w, h, 0.002f, 0.002f, 0.006f, 0.006f, rgba); }

/* UTF-8 -> Latin-1 (les chaînes du menu sont en UTF-8). */
static int next_cp(const char** s) {
    const unsigned char* p = (const unsigned char*)*s; int c = *p++;
    if (c >= 0xC2 && c < 0xE0 && (*p & 0xC0) == 0x80) { c = ((c & 31) << 6) | (*p & 63); p++; }
    else if (c >= 0x80) { c = '?'; }
    *s = (const char*)p; return c < 256 ? c : '?';
}
static float text_w(const char* s, float px) {
    float w = 0; float k = px / FONT_PX;
    while (*s) { int c = next_cp(&s); w += adv[c] * k; }
    return w;
}
static void text(float x, float y, const char* s, float px, uint32_t rgba) {
    float k = px / FONT_PX; const float aw = CELL_W * 16.0f, ah = CELL_H * 16.0f;
    while (*s) {
        int c = next_cp(&s);
        if (c > 32) {
            float cx = (float)((c & 15) * CELL_W), cy = (float)((c >> 4) * CELL_H);
            quad(x - 4 * k, y - 2 * k, CELL_W * k, CELL_H * k, cx / aw, cy / ah, (cx + CELL_W) / aw, (cy + CELL_H) / ah, rgba);
        }
        x += adv[c] * k;
    }
}

/* ------------------------------------------------------------------ menu */

#define PX0 280.0f      /* panneau (espace virtuel 1280x720) */
#define PW 720.0f
#define ROW0 124.0f
#define ROWH 22.5f
#define MAXVIS 23       /* lignes visibles dans le panneau (hauteur utile / ROWH) */
enum { K_CHOICE, K_ACTION, K_HEAD };
enum { S_RENDU, S_AFFICHAGE, S_IMAGE, S_SON, S_CONSOLE, S_SYSTEME, S_ACTIONS, S_NB };
typedef struct { const char* label; int kind; int section; } Item;
/* Indices utilisés par value_text/change/activate. */
enum {
    I_SCALE, I_MSAA, I_ANISO, I_UPSCALE, I_SHARP, I_PIXF, I_AA, I_SSAO,
    I_FULL, I_ASPECT, I_VSYNC, I_WIDE, I_OSCUR, I_FPSCAP, I_FRAMEGEN, I_LIMIT, I_FPS,
    I_BRIGHT, I_CONTRAST, I_SATUR, I_VIBRANCE, I_GAMMA, I_TONEMAP, I_CRT,
    I_VOL, I_MUTE, I_REV, I_SND,
    I_LANG, I_CLOCK,
    I_RUMBLE, I_PRIO, I_BGPAUSE,
    A_CAPTURE, A_HELP, A_DEFAULTS, A_RESUME, A_QUIT,
    NITEMS
};
static const char* const section_names[S_NB] = { "Rendu", "Affichage", "Image", "Son", "Console Wii", "Système", "Actions" };
static const Item items[] = {
    { "Résolution interne", K_CHOICE, S_RENDU }, { "MSAA matériel (EFB 3D)", K_CHOICE, S_RENDU },
    { "Filtrage anisotrope", K_CHOICE, S_RENDU }, { "Mise à l'échelle (Upscaler)", K_CHOICE, S_RENDU },
    { "Netteté (FSR / NIS / CAS / TSR)", K_CHOICE, S_RENDU }, { "Mise à l'échelle nette (pixels nets)", K_CHOICE, S_RENDU },
    { "Antialiasage (post-traitement)", K_CHOICE, S_RENDU }, { "Occlusion ambiante (SSAO)", K_CHOICE, S_RENDU },
    { "Plein écran", K_CHOICE, S_AFFICHAGE }, { "Format d'affichage", K_CHOICE, S_AFFICHAGE }, { "Synchronisation verticale", K_CHOICE, S_AFFICHAGE },
    { "Écran large (16:9)", K_CHOICE, S_AFFICHAGE }, { "Curseur Windows visible", K_CHOICE, S_AFFICHAGE },
    { "Cadence d'affichage cible", K_CHOICE, S_AFFICHAGE }, { "Fluidité > 60 i/s (Flux optique)", K_CHOICE, S_AFFICHAGE },
    { "Limiter la logique à 60 Hz", K_CHOICE, S_AFFICHAGE }, { "Compteur / HUD performances", K_CHOICE, S_AFFICHAGE },
    { "Luminosité", K_CHOICE, S_IMAGE }, { "Contraste", K_CHOICE, S_IMAGE }, { "Saturation", K_CHOICE, S_IMAGE },
    { "Vibrance", K_CHOICE, S_IMAGE }, { "Gamma", K_CHOICE, S_IMAGE }, { "Tone mapping", K_CHOICE, S_IMAGE }, { "Filtre rétro CRT", K_CHOICE, S_IMAGE },
    { "Volume", K_CHOICE, S_SON }, { "Son coupé", K_CHOICE, S_SON }, { "Réverbération audio", K_CHOICE, S_SON }, { "Son de la console", K_CHOICE, S_SON },
    { "Langue de la console", K_CHOICE, S_CONSOLE }, { "Date de la console", K_CHOICE, S_CONSOLE },
    { "Vibrations manette (XInput)", K_CHOICE, S_SYSTEME }, { "Priorité haute", K_CHOICE, S_SYSTEME }, { "Pause hors de la fenêtre", K_CHOICE, S_SYSTEME },
    { "Capture d'écran (PNG)", K_ACTION, S_ACTIONS }, { "Commandes", K_ACTION, S_ACTIONS }, { "Réglages par défaut", K_ACTION, S_ACTIONS },
    { "Reprendre la partie", K_ACTION, S_ACTIONS }, { "Quitter le jeu", K_ACTION, S_ACTIONS },
};
static int sel, show_help, top;   /* top : première ligne affichée (défilement) */
static const int scales[] = { 1, 2, 3, 4, 5, 6, 8 };
static const int msaas[] = { 0, 2, 4, 8 };
static const int anisos[] = { 0, 2, 4, 8, 16 };
static const int fpscaps[] = { 60, 90, 120, 144, 165, 240, 0, -1 };

/* Table de disposition : lignes d'en-tête de section + lignes de réglages, dans l'ordre. */
static int lay_kind[96], lay_item[96], lay_n;
static void layout_build(void) {
    lay_n = 0;
    int last = -1;
    for (int i = 0; i < NITEMS; i++) {
        if (items[i].section != last) { lay_kind[lay_n] = K_HEAD; lay_item[lay_n] = items[i].section; lay_n++; last = items[i].section; }
        lay_kind[lay_n] = items[i].kind; lay_item[lay_n] = i; lay_n++;
    }
}
static int layout_row_of_item(int i) {   /* ligne de disposition d'un réglage */
    for (int r = 0; r < lay_n; r++)
        if (lay_kind[r] != K_HEAD && lay_item[r] == i) return r;
    return 0;
}
static void ensure_visible(void) {
    int r = layout_row_of_item(sel);
    if (r < top) top = r;
    if (r >= top + MAXVIS) top = r - MAXVIS + 1;
    if (top < 0) top = 0;
}
static int wrap_step(int v, int lo, int hi, int dir) { v += dir * 5; if (v > hi) v = lo; if (v < lo) v = hi; return v; }

static void value_text(int i, char* out, size_t n) {
    switch (i) {
    case I_SCALE: snprintf(out, n, "%dx  (%dx%d)", g_set.scale, 640 * g_set.scale, 528 * g_set.scale); break;
    case I_MSAA: if (g_set.msaa) snprintf(out, n, "%dx MSAA", g_set.msaa); else snprintf(out, n, "Désactivé"); break;
    case I_ANISO: if (g_set.aniso) snprintf(out, n, "%dx", g_set.aniso); else snprintf(out, n, "Désactivé"); break;
    case I_UPSCALE: { static const char* nm[6] = { "Bilinéaire", "AMD FSR 1", "NVIDIA NIS", "AMD CAS", "Qualcomm SGSR", "Temporal TSR" }; snprintf(out, n, "%s", nm[g_set.upscale]); } break;
    case I_SHARP: { static const char* nm[5] = { "Maximale", "Forte", "Moyenne", "Faible", "Minimale" }; snprintf(out, n, "%s", nm[g_set.sharp]); } break;
    case I_PIXF: snprintf(out, n, "%s", g_set.pixfilter ? "Oui" : "Non"); break;
    case I_AA: { static const char* nm[4] = { "Désactivé", "FXAA", "FXAA fort", "SMAA" }; snprintf(out, n, "%s", nm[g_set.aa]); } break;
    case I_SSAO: { static const char* nm[3] = { "Désactivé", "Subtil", "Moyen" }; snprintf(out, n, "%s", nm[g_set.ssao]); } break;
    case I_FULL: snprintf(out, n, "%s", g_set.fullscreen ? "Oui" : "Non"); break;
    case I_ASPECT: { static const char* nm[3] = { "Format conservé", "Étiré", "Pixels entiers" }; snprintf(out, n, "%s", nm[g_set.aspect]); } break;
    case I_VSYNC: snprintf(out, n, "%s", g_set.vsync ? "Oui" : "Non"); break;
    case I_WIDE: snprintf(out, n, "%s%s", g_set.widescreen ? "Oui" : "Non", g_set.widescreen != g_widescreen ? " (au prochain lancement)" : ""); break;   /* le jeu ne lit le format qu'au démarrage */
    case I_OSCUR: snprintf(out, n, "%s", g_set.oscursor ? "Oui" : "Non"); break;
    case I_FPSCAP: if (g_set.fpscap < 0) snprintf(out, n, "Illimité"); else if (g_set.fpscap == 0) snprintf(out, n, "Auto (écran)"); else snprintf(out, n, "%d i/s", g_set.fpscap); break;
    case I_FRAMEGEN: { static const char* nm[3] = { "Désactivé", "Standard", "Haute qualité" }; snprintf(out, n, "%s", nm[g_set.framegen]); } break;
    case I_LIMIT: snprintf(out, n, "%s", g_set.limit60 ? "Oui (60 Hz)" : "Non (jeu accéléré)"); break;
    case I_FPS: { static const char* nm[3] = { "Masqué", "Compact", "Télémétrie complète" }; snprintf(out, n, "%s", nm[g_set.show_fps]); } break;
    case I_BRIGHT: snprintf(out, n, "%d %%", g_set.bright); break;
    case I_CONTRAST: snprintf(out, n, "%d %%", g_set.contrast); break;
    case I_SATUR: snprintf(out, n, "%d %%", g_set.satur); break;
    case I_VIBRANCE: snprintf(out, n, "%d %%", g_set.vibrance); break;
    case I_GAMMA: snprintf(out, n, "%d %%", g_set.gamma); break;
    case I_TONEMAP: { static const char* nm[4] = { "Désactivé", "ACES Filmic", "Reinhard HDR", "Pokétopia vif" }; snprintf(out, n, "%s", nm[g_set.tonemap]); } break;
    case I_CRT: { static const char* nm[3] = { "Désactivé", "Scanlines", "CRT complet" }; snprintf(out, n, "%s", nm[g_set.crt]); } break;
    case I_VOL: snprintf(out, n, "%d %%", g_set.volume); break;
    case I_MUTE: snprintf(out, n, "%s", g_set.mute ? "Oui" : "Non"); break;
    case I_REV: snprintf(out, n, "%s", g_set.reverb ? "Oui" : "Non (moins de CPU)"); break;
    case I_SND: { static const char* nm[3] = { "Mono", "Stéréo", "Surround" }; snprintf(out, n, "%s%s", nm[g_set.soundmode], g_set.soundmode != g_sys_soundmode ? " (au prochain lancement)" : ""); } break;
    case I_LANG: { static const char* nm[7] = { "Japonais", "Anglais", "Allemand", "Français", "Espagnol", "Italien", "Néerlandais" };   /* le jeu ne lit la langue qu'au démarrage */
               snprintf(out, n, "%s%s", nm[g_set.language], g_set.language != g_sys_language ? " (au prochain lancement)" : ""); } break;
    case I_CLOCK: if (!g_set.clock) snprintf(out, n, "Horloge du PC");
             else { long long c = g_set.clock; snprintf(out, n, "%02d/%02d/%04d %02d:%02d (lanceur)", (int)(c / 10000 % 100), (int)(c / 1000000 % 100), (int)(c / 100000000), (int)(c / 100 % 100), (int)(c % 100));   /* JJ/MM/AAAA HH:MM */ } break;
    case I_RUMBLE: snprintf(out, n, "%s", g_set.rumble ? "Oui" : "Non"); break;
    case I_PRIO: snprintf(out, n, "%s", g_set.priority ? "Oui" : "Non"); break;
    case I_BGPAUSE: snprintf(out, n, "%s", g_set.bgpause ? "Oui" : "Non"); break;
    default: out[0] = 0;
    }
}

static unsigned long long held_since[256]; static int pad_prev;
static unsigned long long close_us;
static void close_menu(void) {
    g_menu_open = 0; g_paused = 0; g_input_blocked = 2; show_help = 0;
    close_us = host_now_us();
    memset(held_since, 0, sizeof held_since);
    memset(platform_latch, 0, sizeof platform_latch);
    pad_prev = 0;
    settings_save();
}   /* 2 : le jeu reste sourd jusqu'au relâchement des touches (borné à 400 ms) */
static void open_menu(void) { g_menu_open = 1; g_paused = 1; g_input_blocked = 1; sel = 0; show_help = 0; top = 0; layout_build(); ensure_visible(); }
void menu_toggle(void) { if (g_menu_open) close_menu(); else open_menu(); }

static void change(int i, int dir) {
    int k;
    switch (i) {
    case I_SCALE: for (k = 0; k < 7 && scales[k] != g_set.scale; k++); k = (k + dir + 7) % 7; g_set.scale = scales[k]; break;
    case I_MSAA: for (k = 0; k < 4 && msaas[k] != g_set.msaa; k++); k = (k + dir + 4) % 4; g_set.msaa = msaas[k]; break;
    case I_ANISO: for (k = 0; k < 5 && anisos[k] != g_set.aniso; k++); k = (k + dir + 5) % 5; g_set.aniso = anisos[k]; break;
    case I_UPSCALE: g_set.upscale = (g_set.upscale + (dir < 0 ? 5 : 1)) % 6; break;
    case I_SHARP: g_set.sharp = (g_set.sharp + (dir < 0 ? 4 : 1)) % 5; break;
    case I_PIXF: g_set.pixfilter = !g_set.pixfilter; break;
    case I_AA: g_set.aa = (g_set.aa + (dir < 0 ? 3 : 1)) % 4; break;
    case I_SSAO: g_set.ssao = (g_set.ssao + (dir < 0 ? 2 : 1)) % 3; break;
    case I_FULL: g_set.fullscreen = !g_set.fullscreen; break;
    case I_ASPECT: g_set.aspect = (g_set.aspect + (dir < 0 ? 2 : 1)) % 3; break;
    case I_VSYNC: g_set.vsync = !g_set.vsync; break;
    case I_WIDE: g_set.widescreen = !g_set.widescreen; break;
    case I_OSCUR: g_set.oscursor = !g_set.oscursor; break;
    case I_FPSCAP: for (k = 0; k < 8 && fpscaps[k] != g_set.fpscap; k++); k = (k + dir + 8) % 8; g_set.fpscap = fpscaps[k]; break;
    case I_FRAMEGEN: g_set.framegen = (g_set.framegen + (dir < 0 ? 2 : 1)) % 3; break;
    case I_LIMIT: g_set.limit60 = !g_set.limit60; break;
    case I_FPS: g_set.show_fps = (g_set.show_fps + (dir < 0 ? 2 : 1)) % 3; break;
    case I_BRIGHT: g_set.bright = wrap_step(g_set.bright, 50, 150, dir); break;
    case I_CONTRAST: g_set.contrast = wrap_step(g_set.contrast, 50, 150, dir); break;
    case I_SATUR: g_set.satur = wrap_step(g_set.satur, 0, 200, dir); break;
    case I_VIBRANCE: g_set.vibrance = wrap_step(g_set.vibrance, 0, 200, dir); break;
    case I_GAMMA: g_set.gamma = wrap_step(g_set.gamma, 50, 200, dir); break;
    case I_TONEMAP: g_set.tonemap = (g_set.tonemap + (dir < 0 ? 3 : 1)) % 4; break;
    case I_CRT: g_set.crt = (g_set.crt + (dir < 0 ? 2 : 1)) % 3; break;
    case I_VOL: g_set.volume += dir * 10; if (g_set.volume < 0) g_set.volume = 0; if (g_set.volume > 100) g_set.volume = 100; break;
    case I_MUTE: g_set.mute = !g_set.mute; break;
    case I_REV: g_set.reverb = !g_set.reverb; break;
    case I_SND: g_set.soundmode = (g_set.soundmode + (dir < 0 ? 2 : 1)) % 3; break;
    case I_LANG: g_set.language = (g_set.language - 1 + (dir < 0 ? 5 : 1)) % 6 + 1; break;   /* 1 à 6 (le japonais n'existe pas sur ce disque) */
    case I_CLOCK: g_set.clock = 0; break;   /* une date fixée se règle dans le lanceur ; ici : revenir à l'horloge du PC */
    case I_RUMBLE: g_set.rumble = !g_set.rumble; break;
    case I_PRIO: g_set.priority = !g_set.priority; break;
    case I_BGPAUSE: g_set.bgpause = !g_set.bgpause; break;
    default: return;
    }
    settings_apply(0);
    settings_save();
}

static void activate(int i, int dir) {
    if (items[i].kind == K_CHOICE) { change(i, dir); return; }
    switch (i) {
    case A_CAPTURE: close_menu(); platform_request_screenshot(); break;
    case A_HELP: show_help = !show_help; break;
    case A_DEFAULTS: { Settings d = { 1, 0, 0, 1, 100, 0, 0, 1, 0, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 100, 100, 100, 100, 0, 0, 0, 60, 0, 0, 0, 100, 0, 1 }; d.show_fps = g_set.show_fps; d.language = g_set.language; d.clock = g_set.clock; g_set = d; settings_apply(0); settings_save(); } break;   /* la langue et la date de la console sont conservées */
    case A_RESUME: close_menu(); break;
    case A_QUIT: close_menu(); sched_quit(); break;
    }
}

static int key_edge(int vk, int repeat) {   /* appui + répétition automatique (400 ms puis 70 ms) */
    static unsigned long long last[256];
    unsigned long long now = host_now_us();
    if (!platform_keys[vk]) { held_since[vk] = 0; return 0; }
    if (!held_since[vk]) { held_since[vk] = now; last[vk] = now; return 1; }
    if (repeat && now - held_since[vk] > 400000 && now - last[vk] > 70000) { last[vk] = now; return 1; }
    return 0;
}

/* Ligne du panneau -> réglage (en tenant compte des en-têtes et du défilement), -1 si rien. */
static int item_at_row(int row) {
    int r = top + row;
    if (row < 0 || r >= lay_n || lay_kind[r] == K_HEAD) return -1;
    return lay_item[r];
}

static void menu_input(int w, int h, float sc, float ox, float oy) {
    if (key_edge(0x26, 1)) sel = (sel + NITEMS - 1) % NITEMS;
    if (key_edge(0x28, 1)) sel = (sel + 1) % NITEMS;
    ensure_visible();
    if (key_edge(0x25, 1)) activate(sel, -1);
    if (key_edge(0x27, 1)) activate(sel, 1);
    if (key_edge(0x0D, 0) || key_edge(0x20, 0)) activate(sel, 1);
    if (key_edge(0x1B, 0)) { if (show_help) show_help = 0; else close_menu(); }
    unsigned short pb = 0;
    if (input_pad0_raw(&pb)) {
        unsigned short e = (unsigned short)(pb & ~pad_prev);
        if (e & 0x0001) { sel = (sel + NITEMS - 1) % NITEMS; ensure_visible(); }
        if (e & 0x0002) { sel = (sel + 1) % NITEMS; ensure_visible(); }
        if (e & 0x0004) activate(sel, -1);
        if (e & 0x0008) activate(sel, 1);
        if (e & 0x1000) activate(sel, 1);
        if (e & 0x2000) { if (show_help) show_help = 0; else close_menu(); }
        pad_prev = pb;
    }
    int mx, my;
    if (platform_mouse(&mx, &my)) {
        float vx = (mx - ox) / sc, vy = (my - oy) / sc;
        static int lmx = -1, lmy = -1;
        int row = (int)((vy - ROW0) / ROWH);
        int it = (vx > PX0 && vx < PX0 + PW && row >= 0 && row < MAXVIS) ? item_at_row(row) : -1;
        if ((mx != lmx || my != lmy) && it >= 0 && !show_help) { sel = it; ensure_visible(); }
        lmx = mx; lmy = my;
        if (platform_latch[1]) { platform_latch[1] = 0; if (it >= 0 && !show_help) { sel = it; activate(sel, 1); } else if (show_help) show_help = 0; }
        if (platform_latch[2]) { platform_latch[2] = 0; if (it >= 0) { sel = it; activate(sel, -1); } else close_menu(); }
        int wh = platform_wheel_take();
        if (wh) { sel = (sel - wh + NITEMS * 8) % NITEMS; ensure_visible(); }
    }
    (void)w; (void)h;
}

static void draw_menu(float sc, float ox, float oy, int w, int h) {
    /* Voile sombre sur toute la fenêtre (même hors bande 16:9 dans une fenêtre 4:3). */
    rect(-ox / sc, -oy / sc, (float)w / sc, (float)h / sc, 0x000000A0);
    rect(PX0, 30, PW, 670, 0x1D2029F2);
    rect(PX0, 30, PW, 6, 0xFFCB05FF);
    text(PX0 + 32, 46, "Réglages", 36, 0xFFCB05FF);
    text(PX0 + 32, 94, "Haut/Bas : choisir  |  Gauche/Droite : modifier  |  Souris : cliquer  |  F1 / Échap : fermer", 16, 0x8B90A0FF);
    int r_end = top + MAXVIS; if (r_end > lay_n) r_end = lay_n;
    for (int r = top; r < r_end; r++) {
        float y = ROW0 + (r - top) * ROWH;
        if (lay_kind[r] == K_HEAD) {
            rect(PX0 + 16, y + 3, 3, ROWH - 8, 0xFFCB05FF);
            text(PX0 + 30, y + 1, section_names[lay_item[r]], 15, 0xFFCB05FF);
        } else {
            int i = lay_item[r];
            if (i == sel) { rect(PX0 + 16, y, PW - 32, ROWH - 2, 0x3B5BA7FF); rect(PX0 + 16, y, 3, ROWH - 2, 0xFFCB05FF); }
            text(PX0 + 40, y, items[i].label, 17, i == sel ? 0xFFFFFFFF : 0xE8EAF0FF);
            if (items[i].kind == K_CHOICE) {
                char v[64]; value_text(i, v, sizeof v);
                char b[96]; snprintf(b, sizeof b, "< %s >", v);   /* flèches en ASCII : la police Latin-1 n'a pas ◄ ► */
                float bw = text_w(b, 17);
                rect(PX0 + PW - 32 - bw - 16, y + 2, bw + 16, ROWH - 6, i == sel ? 0x2A3350FF : 0x232838FF);
                text(PX0 + PW - 32 - bw - 8, y, b, 17, i == sel ? 0xFFCB05FF : 0xC8CCD8FF);
            }
        }
    }
    if (lay_n > MAXVIS) {   /* indicateur de défilement borné à la hauteur exacte de la liste */
        float track_h = MAXVIS * ROWH;
        float fh = track_h / (float)lay_n, fy = ROW0 + (float)top * fh;
        float thumb_h = fh * MAXVIS > 12.0f ? fh * MAXVIS : 12.0f;
        if (fy + thumb_h > ROW0 + track_h) fy = ROW0 + track_h - thumb_h;
        rect(PX0 + PW - 8, ROW0, 4, track_h, 0x333950FF);
        rect(PX0 + PW - 8, fy, 4, thumb_h, 0xFFCB05FF);
    }
    text(PX0 + 32, 676, "Changements appliqués immédiatement et enregistrés (pbr-settings.cfg).", 15, 0x8B90A0FF);
    if (show_help) {
        rect(PX0, 40, PW, 640, 0x14161CFF); rect(PX0, 40, PW, 6, 0xFFCB05FF);
        text(PX0 + 32, 62, "Commandes", 40, 0xFFCB05FF);
        static const char* lines[] = {
            "Souris : pointeur = viseur, clic gauche = A, clic droit = B",
            "Souris dans ce menu : survoler = choisir, clic = modifier",
            "Clavier : Entrée / Espace = A,  Retour arrière / X = B",
            "Flèches ou ZQSD = croix,  1 / 2,  + / - (ou P / M)",
            "Échap ou Tab = HOME,  F11 ou Alt+Entrée = plein écran",
            "F2 = avance rapide 2x,  F3 = HUD performances,  F12 = capture PNG",
            "Manettes 1 à 4 (XInput + vibrations, ou DirectInput : toute manette Windows)",
            "Mapping des boutons personnalisable : pbr-padmap.cfg (onglet Manettes du lanceur)",
            "Menu : F1, ou Retour + Démarrer sur la manette 1 (selon le mapping)",
            "Cliquez ou appuyez sur Échap pour fermer cette aide." };
        for (int i = 0; i < 10; i++) text(PX0 + 40, 126.0f + i * 44.0f, lines[i], 19, i == 9 ? 0x8B90A0FF : 0xE8EAF0FF);
    }
}

/* Appelé à chaque présentation (fil de rendu). */
static void menu_test_script(void) {   /* PBR_MENUSCRIPT="120:open,150:down,160:right,200:close" : essais automatiques du menu (numéro de présentation : commande) */
    static const char* sp; static int init; static int frame;
    if (!init) { init = 1; sp = getenv("PBR_MENUSCRIPT"); }
    frame++;
    if (!sp) return;
    for (const char* t = sp; t && *t; t = strchr(t, ',') ? strchr(t, ',') + 1 : NULL) {
        int f = atoi(t); const char* c = strchr(t, ':'); if (!c || f != frame) continue; c++;
        if (!strncmp(c, "open", 4) && !g_menu_open) menu_toggle();
        else if (!strncmp(c, "close", 5) && g_menu_open) menu_toggle();
        else if (!strncmp(c, "down", 4)) { sel = (sel + 1) % NITEMS; ensure_visible(); }
        else if (!strncmp(c, "up", 2)) { sel = (sel + NITEMS - 1) % NITEMS; ensure_visible(); }
        else if (!strncmp(c, "left", 4)) activate(sel, -1);
        else if (!strncmp(c, "right", 5)) activate(sel, 1);
        else if (!strncmp(c, "sel", 3)) { sel = atoi(c + 3) % NITEMS; ensure_visible(); }
    }
}

void menu_present(int w, int h) {
    unsigned short pb = 0; static int f1_prev, combo_prev;
    menu_test_script();
    int f1 = platform_keys[0x70], combo = 0;
    if (input_pad0_raw(&pb)) combo = (pb & 0x0030) == 0x0030;
    if ((f1 && !f1_prev) || (combo && !combo_prev)) { menu_toggle(); if (g_menu_open && input_pad0_raw(&pb)) pad_prev = pb; }
    f1_prev = f1; combo_prev = combo;

    if (g_input_blocked == 2 && !g_menu_open) {
        static const uint8_t used[] = { 0x1B, 0x0D, 0x20, 0x25, 0x26, 0x27, 0x28, 1, 2, 4 };
        int any = 0; for (size_t i = 0; i < sizeof used; i++) any |= platform_keys[used[i]];
        unsigned short pb2 = 0; if (input_pad0_raw(&pb2)) any |= (pb2 & 0xF03F) != 0;
        if (!any || (close_us && host_now_us() - close_us > 400000ULL)) g_input_blocked = 0;
    }
    int fps_on = g_set.show_fps && !g_paused;
    static unsigned long long t0; static int frames; static int fps_shown; static float ft_ms; unsigned long long now = host_now_us();
    frames++;
    if (now - t0 >= 500000) {
        double dt = (double)(now - t0);
        fps_shown = (int)((double)frames * 1000000.0 / dt + 0.5);
        ft_ms = frames > 0 ? (float)(dt / (1000.0 * (double)frames)) : 0.0f;
        frames = 0; t0 = now;
    }
    if (!g_menu_open && !fps_on && !g_bg_paused && !g_fastfwd) return;

    if (!ui_ready) ui_init();
    float sc = (float)w / 1280.0f; if ((float)h / 720.0f < sc) sc = (float)h / 720.0f;
    float ox = (w - 1280.0f * sc) * 0.5f, oy = (h - 720.0f * sc) * 0.5f;
    if (g_menu_open) menu_input(w, h, sc, ox, oy);
    vn = 0;
    if (g_menu_open) { if (!lay_n) layout_build(); ensure_visible(); draw_menu(sc, ox, oy, w, h); }
    if (g_bg_paused && !g_menu_open) { const char* m = "Pause : cliquez dans la fenêtre pour reprendre"; float tw = text_w(m, 26); rect(640 - tw / 2 - 20, 330, tw + 40, 52, 0x000000C0); text(640 - tw / 2, 342, m, 26, 0xFFCB05FF); }   /* pause hors de la fenêtre (réglage) : pas un gel */
    if (fps_on == 1) {
        char b[48];
        if (g_fastfwd) snprintf(b, sizeof b, "%d i/s  [2x]", fps_shown);
        else snprintf(b, sizeof b, "%d i/s", fps_shown);
        rect(8, 8, text_w(b, 22) + 20, 34, 0x0D111ACC);
        rect(8, 8, 3, 34, 0x7BD88FFF);
        text(18, 12, b, 22, 0x7BD88FFF);
    } else if (fps_on >= 2) {
        static const char* const up_nm[6] = { "Bilin", "FSR1", "NIS", "CAS", "SGSR", "TSR" };
        static const char* const aa_nm[4] = { "Off", "FXAA", "FXAA+", "SMAA" };
        char l1[96], l2[128];
        snprintf(l1, sizeof l1, "%d i/s  (%.1f ms)  |  GL %.2f ms%s", fps_shown, ft_ms, gxr_last_draw_ms(), g_fastfwd ? "  [2x]" : "");
        snprintf(l2, sizeof l2, "%dx (%dx%d)  MSAA %dx  %s  AA %s%s%s", g_set.scale, 640 * g_set.scale, 528 * g_set.scale,
                 g_set.msaa, up_nm[g_set.upscale], aa_nm[g_set.aa], g_set.ssao ? "  SSAO" : "", g_set.framegen ? "  FG" : "");
        float bw = text_w(l1, 18); float bw2 = text_w(l2, 15); if (bw2 > bw) bw = bw2;
        rect(8, 8, bw + 24, 52, 0x0D111AD8);
        rect(8, 8, 3, 52, 0xFFCB05FF);
        text(18, 12, l1, 18, 0x7BD88FFF);
        text(18, 36, l2, 15, 0xC8D2E8FF);
    } else if (g_fastfwd && !g_menu_open) {
        rect(8, 8, 72, 30, 0x0D111ACC);
        text(16, 12, ">> 2x", 18, 0xFFCB05FF);
    }
    if (!vn) return;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND); glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(ui_prog);
    glUniform2f((GLint)u_res, (float)w, (float)h); glUniform2f((GLint)u_off, ox, oy); glUniform1f((GLint)u_sc, sc);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, font_tex);
    glBindVertexArray(ui_vao); glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)((size_t)vn * sizeof(UV)), vb, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, vn);
    glDisable(GL_BLEND);
    gxr_invalidate_state();
}

int menu_wants_redraw(void) { return g_menu_open || g_bg_paused; }   /* image figée redessinée sous le menu ou le message de pause */
