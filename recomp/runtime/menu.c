/* Menu en jeu v1.6.1 (F1, ou Retour + Démarrer sur une manette) : interface à 7 onglets horizontaux,
 * descriptions contextuelles, notifications toast, et HUD de télémétrie avec graphe de temps d'image 60 trames.
 * Réglages persistants partagés avec le lanceur dans pbr-settings.cfg. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glf.h"
#include "pal.h"
#include "hle.h"
#include "gx.h"
#include "menu.h"

#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif

static const Settings DEFAULT_SET = {
    1, 0, 0, 1, 100, 0, 0, 1, 0, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 100, 100, 100, 100, 0, 0,
    0, 60, 0, 0, 0, 100, 0, 1,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 2, 0, 0,
    0, 100, 1,
    100, 20, 100, 0
};

Settings g_set = {
    1, 0, 0, 1, 100, 0, 0, 1, 0, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 100, 100, 100, 100, 0, 0,
    0, 60, 0, 0, 0, 100, 0, 1,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 2, 0, 0,
    0, 100, 1,
    100, 20, 100, 0
};
volatile int g_paused;
volatile int g_bg_paused;
volatile int g_bg_muted;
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

static unsigned long long menu_real_us(void) {
#ifdef _WIN32
    static double mult;
    if (mult == 0.0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); mult = 1e6 / (double)f.QuadPart; }
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (unsigned long long)((double)t.QuadPart * mult);
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000ULL + (unsigned long long)ts.tv_nsec / 1000ULL;
#endif
}

/* ---- Notifications toast temporaires (2,5 s en bas de l'écran) ---- */
static char toast_msg[128];
static unsigned long long toast_until_us;

void menu_toast(const char* msg) {
    if (!msg || !msg[0]) return;
    strncpy(toast_msg, msg, sizeof toast_msg - 1);
    toast_msg[sizeof toast_msg - 1] = 0;
    toast_until_us = menu_real_us() + 2600000ULL;
}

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
        else if (!strcmp(line, "upscale")) g_set.upscale = v < 0 ? 0 : v > 6 ? 6 : v;
        else if (!strcmp(line, "sharp")) g_set.sharp = v < 0 ? 0 : v > 4 ? 4 : v;
        else if (!strcmp(line, "language")) g_set.language = v < 1 ? 1 : v > 6 ? 6 : v;
        else if (!strcmp(line, "soundmode")) g_set.soundmode = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "vsync")) g_set.vsync = v != 0;
        else if (!strcmp(line, "aspect")) g_set.aspect = v < 0 ? 0 : v > 4 ? 4 : v;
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
        else if (!strcmp(line, "overscan")) g_set.overscan = v < 0 ? 0 : v > 8 ? 8 : v;
        else if (!strcmp(line, "texfilter")) g_set.texfilter = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "lodbias")) g_set.lodbias = v < -8 ? -8 : v > 8 ? 8 : v;
        else if (!strcmp(line, "bloom")) g_set.bloom = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "deband")) g_set.deband = v != 0;
        else if (!strcmp(line, "colorblind")) g_set.colorblind = v < 0 ? 0 : v > 3 ? 3 : v;
        else if (!strcmp(line, "vignette")) g_set.vignette = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "grain")) g_set.grain = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "monitor")) g_set.monitor = v < 0 ? 0 : v > 8 ? 8 : v;
        else if (!strcmp(line, "clipcursor")) g_set.clipcursor = v != 0;
        else if (!strcmp(line, "hud_pos")) g_set.hud_pos = v < 0 ? 0 : v > 3 ? 3 : v;
        else if (!strcmp(line, "ffspeed")) g_set.ffspeed = (v == 0 || (v >= 2 && v <= 4)) ? v : 2;
        else if (!strcmp(line, "bgmute")) g_set.bgmute = v != 0;
        else if (!strcmp(line, "lowlat")) g_set.lowlat = v != 0;
        else if (!strcmp(line, "audiobuf")) g_set.audiobuf = v < 0 ? 0 : v > 2 ? 2 : v;
        else if (!strcmp(line, "stereowidth")) g_set.stereowidth = v < 0 ? 0 : v > 200 ? 200 : v;
        else if (!strcmp(line, "limiter")) g_set.limiter = v != 0;
        else if (!strcmp(line, "ptrsens")) g_set.ptrsens = v < 50 ? 50 : v > 200 ? 200 : v;
        else if (!strcmp(line, "deadzone")) g_set.deadzone = v < 5 ? 5 : v > 40 ? 40 : v;
        else if (!strcmp(line, "rumble_str")) g_set.rumble_str = (v == 25 || v == 50 || v == 75 || v == 100) ? v : 100;
        else if (!strcmp(line, "invy")) g_set.invy = v != 0;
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
    fprintf(f, "overscan=%d\ntexfilter=%d\nlodbias=%d\nbloom=%d\ndeband=%d\ncolorblind=%d\nvignette=%d\ngrain=%d\n", g_set.overscan, g_set.texfilter, g_set.lodbias, g_set.bloom, g_set.deband, g_set.colorblind, g_set.vignette, g_set.grain);
    fprintf(f, "monitor=%d\nclipcursor=%d\nhud_pos=%d\nffspeed=%d\nbgmute=%d\nlowlat=%d\naudiobuf=%d\nstereowidth=%d\nlimiter=%d\nptrsens=%d\ndeadzone=%d\nrumble_str=%d\ninvy=%d\n",
            g_set.monitor, g_set.clipcursor, g_set.hud_pos, g_set.ffspeed, g_set.bgmute, g_set.lowlat,
            g_set.audiobuf, g_set.stereowidth, g_set.limiter, g_set.ptrsens, g_set.deadzone, g_set.rumble_str, g_set.invy);
    fclose(f);
}

static void settings_apply(int startup) {
    g_uncapped = !g_set.limit60;
    g_audio_volume = g_set.volume;
    g_audio_silent = g_set.mute;
    g_reverb = g_set.reverb && !getenv("PBR_NOREVERB");
    { extern void gxr_set_upscale(int mode, int sharp); gxr_set_upscale(g_set.upscale, g_set.sharp); }
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), g_set.priority ? HIGH_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
#endif
    if (startup) {
        gxr_set_msaa(g_set.msaa);
    } else {
        gxr_request_quality(g_set.scale, g_set.aniso);
        gxr_request_msaa(g_set.msaa);
        platform_request_fullscreen(g_set.fullscreen);
        gxr_invalidate_state();
    }
}
void settings_apply_startup(void) { settings_apply(1); }

/* ------------------------------------------------------------------ rendu : police GDI (Windows) / bitmap 8x8 (POSIX) */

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
    uint8_t* a8 = (uint8_t*)calloc((size_t)aw * ah, 1);
#ifdef _WIN32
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
    const uint8_t* src = (const uint8_t*)bits;
    for (int i = 0; i < aw * ah; i++) a8[i] = src[i * 4 + 1];
    SelectObject(dc, ob); SelectObject(dc, of); DeleteObject(bmp); DeleteObject(font); DeleteDC(dc);
#else
    /* Police matricielle 5x7 embarquee (Linux / macOS / Android : menu F1 et HUD lisibles sans dependance FreeType). */
    static const uint8_t f5x7[96][5] = {
        {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
        {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
        {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
        {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
        {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
        {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
        {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
        {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
        {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
        {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
        {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
        {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
        {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
        {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
        {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
        {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
        {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
        {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
        {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
        {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
        {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
        {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
        {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08},{0x00,0x00,0x00,0x00,0x00}
    };
    for (int c = 32; c < 256; c++) {
        int g = c;
        if (c >= 0xC0 && c <= 0xC5) g = 'A'; else if (c == 0xC7) g = 'C';
        else if (c >= 0xC8 && c <= 0xCB) g = 'E'; else if (c >= 0xCC && c <= 0xCF) g = 'I';
        else if (c >= 0xD2 && c <= 0xD6) g = 'O'; else if (c >= 0xD9 && c <= 0xDC) g = 'U';
        else if (c >= 0xE0 && c <= 0xE5) g = 'a'; else if (c == 0xE7) g = 'c';
        else if (c >= 0xE8 && c <= 0xEB) g = 'e'; else if (c >= 0xEC && c <= 0xEF) g = 'i';
        else if (c >= 0xF2 && c <= 0xF6) g = 'o'; else if (c >= 0xF9 && c <= 0xFC) g = 'u';
        else if (c >= 128) g = ' ';
        adv[c] = 18.0f;
        int bx = (c & 15) * CELL_W + 5, by = (c >> 4) * CELL_H + 8;
        for (int col = 0; col < 5; col++) {
            uint8_t bits = f5x7[g - 32][col];
            for (int row = 0; row < 7; row++) if (bits & (1 << row)) {
                for (int dy = 0; dy < 3; dy++) for (int dx = 0; dx < 3; dx++)
                    a8[(by + row * 3 + dy) * aw + (bx + col * 3 + dx)] = 255;
            }
        }
    }
#endif
    for (int y = 0; y < CELL_H; y++) for (int x = 0; x < CELL_W; x++) a8[y * aw + x] = 255;   /* cellule 0 : pleine, sert aux rectangles */
    glGenTextures(1, &font_tex); glBindTexture(GL_TEXTURE_2D, font_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, ah, 0, GL_RED, GL_UNSIGNED_BYTE, a8);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(a8);
#ifdef PBR_GLES
    const char* vs = "#version 300 es\nprecision highp float;\nlayout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c;\n"
                     "uniform vec2 u_res; uniform vec2 u_off; uniform float u_sc; out vec2 v_t; out vec4 v_c;\n"
                     "void main(){ vec2 q=p*u_sc+u_off; gl_Position=vec4(q.x/u_res.x*2.0-1.0, 1.0-q.y/u_res.y*2.0, 0.0, 1.0); v_t=t; v_c=c; }\n";
    const char* fs = "#version 300 es\nprecision mediump float;\nin vec2 v_t; in vec4 v_c; out vec4 o; uniform sampler2D u_tex;\n"
                     "void main(){ o=vec4(v_c.rgb, v_c.a*texture(u_tex,v_t).r); }\n";
#else
    const char* vs = "#version 330 core\nlayout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c;\n"
                     "uniform vec2 u_res; uniform vec2 u_off; uniform float u_sc; out vec2 v_t; out vec4 v_c;\n"
                     "void main(){ vec2 q=p*u_sc+u_off; gl_Position=vec4(q.x/u_res.x*2.0-1.0, 1.0-q.y/u_res.y*2.0, 0.0, 1.0); v_t=t; v_c=c; }\n";
    const char* fs = "#version 330 core\nin vec2 v_t; in vec4 v_c; out vec4 o; uniform sampler2D u_tex;\n"
                     "void main(){ o=vec4(v_c.rgb, v_c.a*texture(u_tex,v_t).r); }\n";
#endif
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

/* ------------------------------------------------------------------ menu 7 onglets */

#define PX0 180.0f      /* panneau large (espace virtuel 1280x720) */
#define PW  920.0f
#define PY0  28.0f
#define PH  664.0f
#define TAB_Y 88.0f
#define TAB_H 34.0f
#define ROW0 142.0f
#define ROWH  38.0f
#define MAXVIS 12

enum { K_CHOICE, K_ACTION };
enum { T_RENDU, T_AFFICHAGE, T_IMAGE, T_AUDIO, T_CONTROLES, T_CONSOLE, T_ACTIONS, T_NB };

static const char* const tab_names[T_NB] = {
    "Rendu", "Affichage", "Image & FX", "Audio", "Contrôles", "Console", "Actions"
};

enum {
    /* Rendu (10) */
    I_SCALE, I_MSAA, I_ANISO, I_TEXFILT, I_LODBIAS, I_UPSCALE, I_SHARP, I_PIXF, I_AA, I_SSAO,
    /* Affichage (12) */
    I_FULL, I_MONITOR, I_ASPECT, I_OVERSCAN, I_WIDE, I_VSYNC, I_LOWLAT, I_FPSCAP, I_FRAMEGEN, I_LIMIT, I_FPS, I_HUDPOS,
    /* Image & FX (11) */
    I_BLOOM, I_TONEMAP, I_DEBAND, I_BRIGHT, I_CONTRAST, I_SATUR, I_VIBRANCE, I_GAMMA, I_COLORBLIND, I_VIGNETTE, I_GRAIN, I_CRT,
    /* Audio (8) */
    I_VOL, I_MUTE, I_BGMUTE, I_REV, I_AUDIOBUF, I_STEREO, I_LIMITER, I_SND,
    /* Contrôles (8) */
    I_RUMBLE, I_RUMBLESTR, I_PTRSENS, I_DEADZONE, I_INVY, I_OSCUR, I_CLIPCUR, I_FFSPEED,
    /* Console & Système (4) */
    I_LANG, I_CLOCK, I_PRIO, I_BGPAUSE,
    /* Actions (5) */
    A_CAPTURE, A_HELP, A_DEFAULTS, A_RESUME, A_QUIT,
    NITEMS
};

typedef struct { const char* label; const char* desc; int kind; int tab; } Item;
static const Item items[NITEMS] = {
    /* Rendu */
    { "Résolution interne", "Multiplicateur de l'EFB (1x = 640x528 natif, 4x = 2560x2112, 8x = 5K).", K_CHOICE, T_RENDU },
    { "MSAA matériel (EFB 3D)", "Antialiasage géométrique multisampling sur le rendu 3D interne.", K_CHOICE, T_RENDU },
    { "Filtrage anisotrope", "Améliore la netteté des sols et arènes vus en angle rasant (jusqu'à 16x).", K_CHOICE, T_RENDU },
    { "Filtrage des textures", "Fidèle au jeu, linéaire forcé (lisse), ou plus proche (pixel art net).", K_CHOICE, T_RENDU },
    { "Décalage LOD (Mipmaps)", "Biais de netteté des textures (-2.0 très net à +2.0 doux).", K_CHOICE, T_RENDU },
    { "Mise à l'échelle (Upscaler)", "Algorithme d'agrandissement final : FSR 1, NIS, CAS, SGSR, TSR ou Lanczos-3.", K_CHOICE, T_RENDU },
    { "Netteté de l'upscaler", "Force d'accentuation pour FSR, NIS, CAS, SGSR, TSR et Lanczos-3.", K_CHOICE, T_RENDU },
    { "Pixels nets (sans upscaler)", "Affiche des pixels francs au lieu d'un flou bilinéaire quand l'upscaler est désactivé.", K_CHOICE, T_RENDU },
    { "Antialiasage post-traitement", "Lissage des contours en passe finale : FXAA, FXAA fort ou SMAA 2 passes.", K_CHOICE, T_RENDU },
    { "Occlusion ambiante (SSAO)", "Ajoute des ombres de contact 3D subtiles depuis le tampon de profondeur réel.", K_CHOICE, T_RENDU },
    /* Affichage */
    { "Plein écran sans bordure", "Bascule immédiatement entre fenêtré et plein écran (raccourci F11 / Alt+Entrée).", K_CHOICE, T_AFFICHAGE },
    { "Écran cible (multi-moniteurs)", "Choisit l'écran Windows utilisé pour le plein écran et le centrage de la fenêtre.", K_CHOICE, T_AFFICHAGE },
    { "Format d'affichage", "Format conservé, étiré, pixels entiers, Ultrawide 21:9 ou 4:3 forcé.", K_CHOICE, T_AFFICHAGE },
    { "Rognage bordures (Overscan)", "Rogne de 0 à 8 % les fines bordures noires de l'image Wii 480p.", K_CHOICE, T_AFFICHAGE },
    { "Écran large natif (16:9)", "Informe le jeu de rendre en 16:9 natif (appliqué au prochain lancement).", K_CHOICE, T_AFFICHAGE },
    { "Synchronisation verticale (VSync)", "Élimine le déchirement d'écran en calant la présentation sur le moniteur.", K_CHOICE, T_AFFICHAGE },
    { "Mode faible latence CPU/GP", "Réduit la file d'avance à 0 image pour une réactivité maximale des contrôles.", K_CHOICE, T_AFFICHAGE },
    { "Cadence d'affichage cible", "Plafond de fréquence avec génération d'images (60 à 240 i/s, Auto ou Illimité).", K_CHOICE, T_AFFICHAGE },
    { "Fluidité > 60 i/s (Flux optique)", "Synthétise des images intermédiaires GPU tout en gardant la logique Wii à 60 Hz.", K_CHOICE, T_AFFICHAGE },
    { "Limiter la logique à 60 Hz", "Maintient la vitesse normale du jeu (désactiver = mode débridé).", K_CHOICE, T_AFFICHAGE },
    { "HUD performances (F3)", "Masqué, compact ou télémétrie complète avec graphe temps d'image 60 trames.", K_CHOICE, T_AFFICHAGE },
    { "Position du HUD", "Coin d'affichage du compteur d'images et du graphe de télémétrie.", K_CHOICE, T_AFFICHAGE },
    /* Image & FX */
    { "Bloom (halo lumineux)", "Ajoute une lueur douce sur les attaques et effets lumineux (2 passes quart-rés).", K_CHOICE, T_IMAGE },
    { "Tone mapping", "Courbe de dynamique : ACES Filmic, Reinhard HDR ou Pokétopia vif.", K_CHOICE, T_IMAGE },
    { "Débandement (Debanding)", "Atténue les bandes de quantification 8 bits dans les ciels et dégradés.", K_CHOICE, T_IMAGE },
    { "Luminosité", "Ajuste l'exposition globale de l'image (50 % à 150 %, défaut 100 %).", K_CHOICE, T_IMAGE },
    { "Contraste", "Ajuste l'écart entre zones sombres et claires (50 % à 150 %).", K_CHOICE, T_IMAGE },
    { "Saturation", "Intensité globale des couleurs (0 % monochrome à 200 %).", K_CHOICE, T_IMAGE },
    { "Vibrance intelligente", "Rehausse les couleurs ternes sans saturer excessivement les tons déjà vifs.", K_CHOICE, T_IMAGE },
    { "Correction gamma", "Ajuste les tons moyens (50 % à 200 %, défaut 100 %).", K_CHOICE, T_IMAGE },
    { "Accessibilité daltonisme", "Filtre de daltonisation temps réel (Protanopie, Deutéranopie ou Tritanopie).", K_CHOICE, T_IMAGE },
    { "Vignette cinématique", "Assombrit subtilement les bords de l'écran (0 % à 100 %).", K_CHOICE, T_IMAGE },
    { "Grain pellicule", "Ajoute une légère texture de grain argentique (0 % à 100 %).", K_CHOICE, T_IMAGE },
    { "Filtre rétro CRT", "Scanlines légères ou masque RVB CRT complet style téléviseur cathodique.", K_CHOICE, T_IMAGE },
    /* Audio */
    { "Volume principal", "Volume de la sortie audio (0 % à 100 %).", K_CHOICE, T_AUDIO },
    { "Son coupé", "Coupe immédiatement toute sortie audio sans mettre le jeu en pause.", K_CHOICE, T_AUDIO },
    { "Couper le son en arrière-plan", "Coupe le son automatiquement lorsque la fenêtre perd le focus.", K_CHOICE, T_AUDIO },
    { "Réverbération AXFX", "Effet de réverbération des stades (implémentation C native asynchrone).", K_CHOICE, T_AUDIO },
    { "Tampon de latence audio", "Standard 90 ms, faible latence 45 ms ou tampon sûr 140 ms (anti-craquements).", K_CHOICE, T_AUDIO },
    { "Largeur stéréo (Mid/Side)", "0 % = mono, 100 % = stéréo d'origine, 150-200 % = scène sonore élargie.", K_CHOICE, T_AUDIO },
    { "Limiteur de crêtes doux", "Empêche toute saturation numérique lors des attaques très bruyantes.", K_CHOICE, T_AUDIO },
    { "Mode sonore console Wii", "Mono, Stéréo ou Surround (lu par le jeu au prochain lancement).", K_CHOICE, T_AUDIO },
    /* Contrôles */
    { "Vibrations manette", "Active ou coupe les moteurs de vibration XInput / SDL.", K_CHOICE, T_CONTROLES },
    { "Intensité des vibrations", "Puissance des vibrations de la manette (25 %, 50 %, 75 % ou 100 %).", K_CHOICE, T_CONTROLES },
    { "Sensibilité pointeur stick droit", "Vitesse de déplacement du curseur virtuel au stick droit (50 % à 200 %).", K_CHOICE, T_CONTROLES },
    { "Zone morte des sticks", "Seuil neutre anti-dérive des sticks analogiques (5 % à 40 %).", K_CHOICE, T_CONTROLES },
    { "Inverser l'axe Y du pointeur", "Inverse le sens vertical du pointeur contrôlé au stick droit.", K_CHOICE, T_CONTROLES },
    { "Curseur système visible", "Affiche le curseur Windows en plus du curseur Poké Ball du jeu.", K_CHOICE, T_CONTROLES },
    { "Confiner la souris (plein écran)", "Empêche le curseur de sortir sur un écran secondaire en plein écran.", K_CHOICE, T_CONTROLES },
    { "Vitesse avance rapide (F2)", "Multiplicateur appliqué par la touche F2 (2x, 3x, 4x ou Illimitée).", K_CHOICE, T_CONTROLES },
    /* Console & Système */
    { "Langue de la console Wii", "Langue du jeu (FR, EN, DE, ES, IT, NL - appliquée au prochain lancement).", K_CHOICE, T_CONSOLE },
    { "Date de la console", "Utilise l'horloge du PC ou la date personnalisée du lanceur.", K_CHOICE, T_CONSOLE },
    { "Priorité haute du processus", "Demande une priorité CPU élevée à Windows (réduit les micro-saccades).", K_CHOICE, T_CONSOLE },
    { "Pause hors de la fenêtre", "Met le jeu en pause automatiquement lors d'un Alt+Tab.", K_CHOICE, T_CONSOLE },
    /* Actions */
    { "Capture d'écran (PNG - F12)", "Enregistre une capture haute qualité sans le menu dans screenshots/.", K_ACTION, T_ACTIONS },
    { "Aide des commandes", "Affiche tous les raccourcis clavier, souris et manettes.", K_ACTION, T_ACTIONS },
    { "Réinitialiser les réglages", "Restaure les valeurs par défaut (conserve langue et horloge).", K_ACTION, T_ACTIONS },
    { "Reprendre la partie", "Ferme ce menu et reprend immédiatement la partie.", K_ACTION, T_ACTIONS },
    { "Quitter le jeu", "Enregistre les réglages et ferme proprement l'application.", K_ACTION, T_ACTIONS },
};

static int cur_tab, tab_sel[T_NB], tab_top[T_NB], show_help;
static int tab_items[T_NB][32], tab_cnt[T_NB], tabs_built;

static void tabs_build(void) {
    if (tabs_built) return;
    tabs_built = 1;
    for (int t = 0; t < T_NB; t++) tab_cnt[t] = 0;
    for (int i = 0; i < NITEMS; i++) {
        int t = items[i].tab;
        tab_items[t][tab_cnt[t]++] = i;
    }
}

static int current_item(void) {
    tabs_build();
    int s = tab_sel[cur_tab];
    if (s < 0 || s >= tab_cnt[cur_tab]) s = 0;
    return tab_items[cur_tab][s];
}

static void ensure_visible(void) {
    int s = tab_sel[cur_tab], tp = tab_top[cur_tab];
    if (s < tp) tp = s;
    if (s >= tp + MAXVIS) tp = s - MAXVIS + 1;
    if (tp < 0) tp = 0;
    tab_top[cur_tab] = tp;
}

static const int scales[] = { 1, 2, 3, 4, 5, 6, 8 };
static const int msaas[] = { 0, 2, 4, 8 };
static const int anisos[] = { 0, 2, 4, 8, 16 };
static const int fpscaps[] = { 60, 90, 120, 144, 165, 240, 0, -1 };
static const int ffspeeds[] = { 2, 3, 4, 0 };
static const int rstrs[] = { 25, 50, 75, 100 };

static int wrap_step(int v, int lo, int hi, int step, int dir) {
    v += dir * step;
    if (v > hi) v = lo;
    if (v < lo) v = hi;
    return v;
}

static void value_text(int i, char* out, size_t n) {
    switch (i) {
    case I_SCALE: snprintf(out, n, "%dx  (%dx%d)", g_set.scale, 640 * g_set.scale, 528 * g_set.scale); break;
    case I_MSAA: if (g_set.msaa) snprintf(out, n, "%dx MSAA", g_set.msaa); else snprintf(out, n, "Désactivé"); break;
    case I_ANISO: if (g_set.aniso) snprintf(out, n, "%dx", g_set.aniso); else snprintf(out, n, "Désactivé"); break;
    case I_TEXFILT: { static const char* nm[3] = { "Fidèle au jeu", "Linéaire forcé", "Plus proche (Pixel)" }; snprintf(out, n, "%s", nm[g_set.texfilter]); } break;
    case I_LODBIAS: snprintf(out, n, "%+.2f", (float)g_set.lodbias * 0.25f); break;
    case I_UPSCALE: { static const char* nm[7] = { "Bilinéaire", "AMD FSR 1", "NVIDIA NIS", "AMD CAS", "Qualcomm SGSR", "Temporal TSR", "Lanczos-3" }; snprintf(out, n, "%s", nm[g_set.upscale]); } break;
    case I_SHARP: { static const char* nm[5] = { "Maximale", "Forte", "Moyenne", "Faible", "Minimale" }; snprintf(out, n, "%s", nm[g_set.sharp]); } break;
    case I_PIXF: snprintf(out, n, "%s", g_set.pixfilter ? "Oui" : "Non"); break;
    case I_AA: { static const char* nm[4] = { "Désactivé", "FXAA", "FXAA fort", "SMAA" }; snprintf(out, n, "%s", nm[g_set.aa]); } break;
    case I_SSAO: { static const char* nm[3] = { "Désactivé", "Subtil", "Moyen" }; snprintf(out, n, "%s", nm[g_set.ssao]); } break;
    case I_FULL: snprintf(out, n, "%s", g_set.fullscreen ? "Oui" : "Non"); break;
    case I_MONITOR: if (g_set.monitor == 0) snprintf(out, n, "Principal"); else snprintf(out, n, "Écran #%d", g_set.monitor); break;
    case I_ASPECT: { static const char* nm[5] = { "Format conservé", "Étiré", "Pixels entiers", "Ultrawide 21:9", "4:3 forcé" }; snprintf(out, n, "%s", nm[g_set.aspect]); } break;
    case I_OVERSCAN: if (g_set.overscan) snprintf(out, n, "%d %%", g_set.overscan); else snprintf(out, n, "Désactivé"); break;
    case I_WIDE: snprintf(out, n, "%s%s", g_set.widescreen ? "Oui" : "Non", g_set.widescreen != g_widescreen ? " (redémarrage)" : ""); break;
    case I_VSYNC: snprintf(out, n, "%s", g_set.vsync ? "Oui" : "Non"); break;
    case I_LOWLAT: snprintf(out, n, "%s", g_set.lowlat ? "Activé (0 trame)" : "Standard (1 trame)"); break;
    case I_FPSCAP: if (g_set.fpscap < 0) snprintf(out, n, "Illimité"); else if (g_set.fpscap == 0) snprintf(out, n, "Auto (écran)"); else snprintf(out, n, "%d i/s", g_set.fpscap); break;
    case I_FRAMEGEN: { static const char* nm[3] = { "Désactivé", "Standard", "Haute qualité" }; snprintf(out, n, "%s", nm[g_set.framegen]); } break;
    case I_LIMIT: snprintf(out, n, "%s", g_set.limit60 ? "Oui (60 Hz)" : "Non (débridé)"); break;
    case I_FPS: { static const char* nm[3] = { "Masqué", "Compact", "Télémétrie + graphe" }; snprintf(out, n, "%s", nm[g_set.show_fps]); } break;
    case I_HUDPOS: { static const char* nm[4] = { "Haut-gauche", "Haut-droite", "Bas-gauche", "Bas-droite" }; snprintf(out, n, "%s", nm[g_set.hud_pos]); } break;
    case I_BLOOM: { static const char* nm[3] = { "Désactivé", "Subtil", "Moyen" }; snprintf(out, n, "%s", nm[g_set.bloom]); } break;
    case I_TONEMAP: { static const char* nm[4] = { "Désactivé", "ACES Filmic", "Reinhard HDR", "Pokétopia vif" }; snprintf(out, n, "%s", nm[g_set.tonemap]); } break;
    case I_DEBAND: snprintf(out, n, "%s", g_set.deband ? "Activé" : "Désactivé"); break;
    case I_BRIGHT: snprintf(out, n, "%d %%", g_set.bright); break;
    case I_CONTRAST: snprintf(out, n, "%d %%", g_set.contrast); break;
    case I_SATUR: snprintf(out, n, "%d %%", g_set.satur); break;
    case I_VIBRANCE: snprintf(out, n, "%d %%", g_set.vibrance); break;
    case I_GAMMA: snprintf(out, n, "%d %%", g_set.gamma); break;
    case I_COLORBLIND: { static const char* nm[4] = { "Désactivé", "Protanopie", "Deutéranopie", "Tritanopie" }; snprintf(out, n, "%s", nm[g_set.colorblind]); } break;
    case I_VIGNETTE: if (g_set.vignette) snprintf(out, n, "%d %%", g_set.vignette); else snprintf(out, n, "Désactivé"); break;
    case I_GRAIN: if (g_set.grain) snprintf(out, n, "%d %%", g_set.grain); else snprintf(out, n, "Désactivé"); break;
    case I_CRT: { static const char* nm[3] = { "Désactivé", "Scanlines", "CRT complet" }; snprintf(out, n, "%s", nm[g_set.crt]); } break;
    case I_VOL: snprintf(out, n, "%d %%", g_set.volume); break;
    case I_MUTE: snprintf(out, n, "%s", g_set.mute ? "Oui" : "Non"); break;
    case I_BGMUTE: snprintf(out, n, "%s", g_set.bgmute ? "Oui" : "Non"); break;
    case I_REV: snprintf(out, n, "%s", g_set.reverb ? "Activée (C natif)" : "Désactivée"); break;
    case I_AUDIOBUF: { static const char* nm[3] = { "Standard (90 ms)", "Faible latence (45 ms)", "Tampon sûr (140 ms)" }; snprintf(out, n, "%s", nm[g_set.audiobuf]); } break;
    case I_STEREO: snprintf(out, n, "%d %%", g_set.stereowidth); break;
    case I_LIMITER: snprintf(out, n, "%s", g_set.limiter ? "Activé" : "Désactivé"); break;
    case I_SND: { static const char* nm[3] = { "Mono", "Stéréo", "Surround" }; snprintf(out, n, "%s%s", nm[g_set.soundmode], g_set.soundmode != g_sys_soundmode ? " (redémarrage)" : ""); } break;
    case I_RUMBLE: snprintf(out, n, "%s", g_set.rumble ? "Activées" : "Désactivées"); break;
    case I_RUMBLESTR: snprintf(out, n, "%d %%", g_set.rumble_str); break;
    case I_PTRSENS: snprintf(out, n, "%d %%", g_set.ptrsens); break;
    case I_DEADZONE: snprintf(out, n, "%d %%", g_set.deadzone); break;
    case I_INVY: snprintf(out, n, "%s", g_set.invy ? "Oui" : "Non"); break;
    case I_OSCUR: snprintf(out, n, "%s", g_set.oscursor ? "Oui" : "Non"); break;
    case I_CLIPCUR: snprintf(out, n, "%s", g_set.clipcursor ? "Activé" : "Désactivé"); break;
    case I_FFSPEED: if (g_set.ffspeed == 0) snprintf(out, n, "Illimitée"); else snprintf(out, n, "%dx", g_set.ffspeed); break;
    case I_LANG: { static const char* nm[7] = { "Japonais", "Anglais", "Allemand", "Français", "Espagnol", "Italien", "Néerlandais" };
               snprintf(out, n, "%s%s", nm[g_set.language], g_set.language != g_sys_language ? " (redémarrage)" : ""); } break;
    case I_CLOCK: if (!g_set.clock) snprintf(out, n, "Horloge du PC");
             else { long long c = g_set.clock; snprintf(out, n, "%02d/%02d/%04d %02d:%02d", (int)(c / 10000 % 100), (int)(c / 1000000 % 100), (int)(c / 100000000), (int)(c / 100 % 100), (int)(c % 100)); } break;
    case I_PRIO: snprintf(out, n, "%s", g_set.priority ? "Oui" : "Non"); break;
    case I_BGPAUSE: snprintf(out, n, "%s", g_set.bgpause ? "Oui" : "Non"); break;
    default: out[0] = 0;
    }
}

static unsigned long long held_since[256]; static int pad_prev;
static unsigned long long close_us;
static void close_menu(void) {
    g_menu_open = 0; g_paused = 0; g_input_blocked = 2; show_help = 0;
    close_us = menu_real_us();
    memset(held_since, 0, sizeof held_since);
    memset(platform_latch, 0, sizeof platform_latch);
    pad_prev = 0;
    settings_save();
}
static void open_menu(void) { tabs_build(); g_menu_open = 1; g_paused = 1; g_input_blocked = 1; show_help = 0; ensure_visible(); }
void menu_toggle(void) { if (g_menu_open) close_menu(); else open_menu(); }

static void change(int i, int dir) {
    int k;
    switch (i) {
    case I_SCALE: for (k = 0; k < 7 && scales[k] != g_set.scale; k++); g_set.scale = scales[(k + dir + 7) % 7]; break;
    case I_MSAA: for (k = 0; k < 4 && msaas[k] != g_set.msaa; k++); g_set.msaa = msaas[(k + dir + 4) % 4]; break;
    case I_ANISO: for (k = 0; k < 5 && anisos[k] != g_set.aniso; k++); g_set.aniso = anisos[(k + dir + 5) % 5]; break;
    case I_TEXFILT: g_set.texfilter = (g_set.texfilter + dir + 3) % 3; break;
    case I_LODBIAS: g_set.lodbias = wrap_step(g_set.lodbias, -8, 8, 1, dir); break;
    case I_UPSCALE: g_set.upscale = (g_set.upscale + dir + 7) % 7; break;
    case I_SHARP: g_set.sharp = (g_set.sharp + dir + 5) % 5; break;
    case I_PIXF: g_set.pixfilter = !g_set.pixfilter; break;
    case I_AA: g_set.aa = (g_set.aa + dir + 4) % 4; break;
    case I_SSAO: g_set.ssao = (g_set.ssao + dir + 3) % 3; break;
    case I_FULL: g_set.fullscreen = !g_set.fullscreen; break;
    case I_MONITOR: g_set.monitor = (g_set.monitor + dir + 5) % 5; break;
    case I_ASPECT: g_set.aspect = (g_set.aspect + dir + 5) % 5; break;
    case I_OVERSCAN: g_set.overscan = wrap_step(g_set.overscan, 0, 8, 1, dir); break;
    case I_WIDE: g_set.widescreen = !g_set.widescreen; break;
    case I_VSYNC: g_set.vsync = !g_set.vsync; break;
    case I_LOWLAT: g_set.lowlat = !g_set.lowlat; break;
    case I_FPSCAP: for (k = 0; k < 8 && fpscaps[k] != g_set.fpscap; k++); g_set.fpscap = fpscaps[(k + dir + 8) % 8]; break;
    case I_FRAMEGEN: g_set.framegen = (g_set.framegen + dir + 3) % 3; break;
    case I_LIMIT: g_set.limit60 = !g_set.limit60; break;
    case I_FPS: g_set.show_fps = (g_set.show_fps + dir + 3) % 3; break;
    case I_HUDPOS: g_set.hud_pos = (g_set.hud_pos + dir + 4) % 4; break;
    case I_BLOOM: g_set.bloom = (g_set.bloom + dir + 3) % 3; break;
    case I_TONEMAP: g_set.tonemap = (g_set.tonemap + dir + 4) % 4; break;
    case I_DEBAND: g_set.deband = !g_set.deband; break;
    case I_BRIGHT: g_set.bright = wrap_step(g_set.bright, 50, 150, 5, dir); break;
    case I_CONTRAST: g_set.contrast = wrap_step(g_set.contrast, 50, 150, 5, dir); break;
    case I_SATUR: g_set.satur = wrap_step(g_set.satur, 0, 200, 5, dir); break;
    case I_VIBRANCE: g_set.vibrance = wrap_step(g_set.vibrance, 0, 200, 5, dir); break;
    case I_GAMMA: g_set.gamma = wrap_step(g_set.gamma, 50, 200, 5, dir); break;
    case I_COLORBLIND: g_set.colorblind = (g_set.colorblind + dir + 4) % 4; break;
    case I_VIGNETTE: g_set.vignette = wrap_step(g_set.vignette, 0, 100, 10, dir); break;
    case I_GRAIN: g_set.grain = wrap_step(g_set.grain, 0, 100, 10, dir); break;
    case I_CRT: g_set.crt = (g_set.crt + dir + 3) % 3; break;
    case I_VOL: g_set.volume += dir * 10; if (g_set.volume < 0) g_set.volume = 0; if (g_set.volume > 100) g_set.volume = 100; break;
    case I_MUTE: g_set.mute = !g_set.mute; break;
    case I_BGMUTE: g_set.bgmute = !g_set.bgmute; break;
    case I_REV: g_set.reverb = !g_set.reverb; break;
    case I_AUDIOBUF: g_set.audiobuf = (g_set.audiobuf + dir + 3) % 3; break;
    case I_STEREO: g_set.stereowidth = wrap_step(g_set.stereowidth, 0, 200, 10, dir); break;
    case I_LIMITER: g_set.limiter = !g_set.limiter; break;
    case I_SND: g_set.soundmode = (g_set.soundmode + dir + 3) % 3; break;
    case I_RUMBLE: g_set.rumble = !g_set.rumble; break;
    case I_RUMBLESTR: for (k = 0; k < 4 && rstrs[k] != g_set.rumble_str; k++); g_set.rumble_str = rstrs[(k + dir + 4) % 4]; break;
    case I_PTRSENS: g_set.ptrsens = wrap_step(g_set.ptrsens, 50, 200, 10, dir); break;
    case I_DEADZONE: g_set.deadzone = wrap_step(g_set.deadzone, 5, 40, 5, dir); break;
    case I_INVY: g_set.invy = !g_set.invy; break;
    case I_OSCUR: g_set.oscursor = !g_set.oscursor; break;
    case I_CLIPCUR: g_set.clipcursor = !g_set.clipcursor; break;
    case I_FFSPEED: for (k = 0; k < 4 && ffspeeds[k] != g_set.ffspeed; k++); g_set.ffspeed = ffspeeds[(k + dir + 4) % 4]; break;
    case I_LANG: g_set.language = (g_set.language - 1 + dir + 6) % 6 + 1; break;
    case I_CLOCK: g_set.clock = 0; break;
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
    case A_DEFAULTS: {
        Settings d = DEFAULT_SET;
        d.show_fps = g_set.show_fps; d.language = g_set.language; d.clock = g_set.clock;
        g_set = d; settings_apply(0); settings_save();
        menu_toast("Réglages réinitialisés par défaut");
    } break;
    case A_RESUME: close_menu(); break;
    case A_QUIT: close_menu(); sched_quit(); break;
    }
}

static int key_edge(int vk, int repeat) {
    static unsigned long long last[256];
    unsigned long long now = host_now_us();
    if (!platform_keys[vk]) { held_since[vk] = 0; return 0; }
    if (!held_since[vk]) { held_since[vk] = now; last[vk] = now; return 1; }
    if (repeat && now - held_since[vk] > 400000 && now - last[vk] > 70000) { last[vk] = now; return 1; }
    return 0;
}

static void switch_tab(int dir) {
    cur_tab = (cur_tab + dir + T_NB) % T_NB;
    ensure_visible();
}

static void menu_input(int w, int h, float sc, float ox, float oy) {
    tabs_build();
    int cnt = tab_cnt[cur_tab];
    if (key_edge(0x09, 0)) switch_tab(platform_keys[0x10] ? -1 : 1);   /* Tab / Shift+Tab */
    if (key_edge('Q', 0)) switch_tab(-1);
    if (key_edge('E', 0)) switch_tab(1);
    if (key_edge(0x26, 1) && cnt > 0) { tab_sel[cur_tab] = (tab_sel[cur_tab] + cnt - 1) % cnt; ensure_visible(); }
    if (key_edge(0x28, 1) && cnt > 0) { tab_sel[cur_tab] = (tab_sel[cur_tab] + 1) % cnt; ensure_visible(); }
    if (key_edge(0x25, 1)) activate(current_item(), -1);
    if (key_edge(0x27, 1)) activate(current_item(), 1);
    if (key_edge(0x0D, 0) || key_edge(0x20, 0)) activate(current_item(), 1);
    if (key_edge(0x1B, 0)) { if (show_help) show_help = 0; else close_menu(); }
    unsigned short pb = 0;
    if (input_pad0_raw(&pb)) {
        unsigned short e = (unsigned short)(pb & ~pad_prev);
        if (e & 0x0001 && cnt > 0) { tab_sel[cur_tab] = (tab_sel[cur_tab] + cnt - 1) % cnt; ensure_visible(); }
        if (e & 0x0002 && cnt > 0) { tab_sel[cur_tab] = (tab_sel[cur_tab] + 1) % cnt; ensure_visible(); }
        if (e & 0x0004) activate(current_item(), -1);
        if (e & 0x0008) activate(current_item(), 1);
        if (e & 0x4000) switch_tab(-1);
        if (e & 0x8000) switch_tab(1);
        if (e & 0x1000) activate(current_item(), 1);
        if (e & 0x2000) { if (show_help) show_help = 0; else close_menu(); }
        pad_prev = pb;
    }
    int mx, my;
    if (platform_mouse(&mx, &my)) {
        float vx = (mx - ox) / sc, vy = (my - oy) / sc;
        static int lmx = -1, lmy = -1;
        float tw = (PW - 32.0f) / (float)T_NB;
        int over_tab = -1;
        if (vx >= PX0 + 16.0f && vx < PX0 + PW - 16.0f && vy >= TAB_Y && vy < TAB_Y + TAB_H)
            over_tab = (int)((vx - (PX0 + 16.0f)) / tw);
        int row = (int)((vy - ROW0) / ROWH);
        int ridx = tab_top[cur_tab] + row;
        int over_row = (vx > PX0 + 16.0f && vx < PX0 + PW - 16.0f && row >= 0 && row < MAXVIS && ridx < tab_cnt[cur_tab]) ? ridx : -1;
        if ((mx != lmx || my != lmy) && over_row >= 0 && !show_help) { tab_sel[cur_tab] = over_row; ensure_visible(); }
        lmx = mx; lmy = my;
        if (platform_latch[1]) {
            platform_latch[1] = 0;
            if (show_help) show_help = 0;
            else if (over_tab >= 0 && over_tab < T_NB) { cur_tab = over_tab; ensure_visible(); }
            else if (over_row >= 0) { tab_sel[cur_tab] = over_row; activate(current_item(), 1); }
        }
        if (platform_latch[2]) {
            platform_latch[2] = 0;
            if (over_row >= 0 && !show_help) { tab_sel[cur_tab] = over_row; activate(current_item(), -1); }
            else close_menu();
        }
        int wh = platform_wheel_take();
        if (wh && cnt > 0) { tab_sel[cur_tab] = (tab_sel[cur_tab] - wh + cnt * 8) % cnt; ensure_visible(); }
    }
    (void)w; (void)h;
}

static void draw_menu(float sc, float ox, float oy, int w, int h) {
    tabs_build();
    rect(-ox / sc, -oy / sc, (float)w / sc, (float)h / sc, 0x05070DB8);
    /* Panneau principal style Pokétopia sobre et lisible */
    rect(PX0, PY0, PW, PH, 0x141824F5);
    rect(PX0, PY0, PW, 4, 0xFFCB05FF);
    rect(PX0, PY0 + PH - 2, PW, 2, 0x2A3248FF);
    text(PX0 + 24, PY0 + 18, "Pokémon Battle Revolution - Réglages v1.6.1", 22, 0xF5F7FAFF);
    const char* hint = "Tab / Q-E : onglets  |  Flèches : régler  |  F1 / Échap : fermer";
    text(PX0 + PW - 24 - text_w(hint, 13), PY0 + 24, hint, 13, 0x8F98B2FF);

    /* Barre des 7 onglets */
    float tw = (PW - 32.0f) / (float)T_NB;
    rect(PX0 + 16, TAB_Y, PW - 32, TAB_H, 0x0E111AFF);
    for (int t = 0; t < T_NB; t++) {
        float tx = PX0 + 16.0f + tw * (float)t;
        int act = (t == cur_tab);
        if (act) {
            rect(tx, TAB_Y, tw, TAB_H, 0x263A6BFF);
            rect(tx, TAB_Y + TAB_H - 3, tw, 3, 0xFFCB05FF);
        }
        float lw = text_w(tab_names[t], 15);
        text(tx + (tw - lw) * 0.5f, TAB_Y + 8, tab_names[t], 15, act ? 0xFFFFFFFF : 0x9BA3BCFF);
    }

    /* Liste des réglages de l'onglet actif */
    int cnt = tab_cnt[cur_tab], tp = tab_top[cur_tab], s = tab_sel[cur_tab];
    int rend = tp + MAXVIS; if (rend > cnt) rend = cnt;
    for (int r = tp; r < rend; r++) {
        int i = tab_items[cur_tab][r];
        float y = ROW0 + (float)(r - tp) * ROWH;
        int is_sel = (r == s);
        if (is_sel) {
            rect(PX0 + 16, y, PW - 32, ROWH - 4, 0x253B73FF);
            rect(PX0 + 16, y, 4, ROWH - 4, 0xFFCB05FF);
        } else if ((r - tp) & 1) {
            rect(PX0 + 16, y, PW - 32, ROWH - 4, 0x191E2EFF);
        }
        text(PX0 + 34, y + 7, items[i].label, 18, is_sel ? 0xFFFFFFFF : 0xDCE1EEFF);
        if (items[i].kind == K_CHOICE) {
            char v[72]; value_text(i, v, sizeof v);
            char b[96]; snprintf(b, sizeof b, "< %s >", v);
            float bw = text_w(b, 17);
            float pill_w = bw + 24.0f;
            float pill_x = PX0 + PW - 28.0f - pill_w;
            rect(pill_x, y + 4, pill_w, ROWH - 12, is_sel ? 0x132042FF : 0x101420FF);
            text(pill_x + 12.0f, y + 7, b, 17, is_sel ? 0xFFCB05FF : 0xC4CCE0FF);
        } else {
            const char* go = "Exécuter >";
            float bw = text_w(go, 16);
            text(PX0 + PW - 34.0f - bw, y + 8, go, 16, is_sel ? 0xFFCB05FF : 0x8F98B2FF);
        }
    }
    if (cnt > MAXVIS) {
        float track_h = MAXVIS * ROWH - 4.0f;
        float fh = track_h / (float)cnt, fy = ROW0 + (float)tp * fh;
        float th = fh * MAXVIS > 18.0f ? fh * MAXVIS : 18.0f;
        if (fy + th > ROW0 + track_h) fy = ROW0 + track_h - th;
        rect(PX0 + PW - 10, ROW0, 4, track_h, 0x283045FF);
        rect(PX0 + PW - 10, fy, 4, th, 0xFFCB05FF);
    }

    /* Barre de description contextuelle en pied de panneau */
    int ci = current_item();
    rect(PX0 + 16, PY0 + PH - 78, PW - 32, 62, 0x0E121CFF);
    rect(PX0 + 16, PY0 + PH - 78, 3, 62, 0x3B5BA7FF);
    text(PX0 + 30, PY0 + PH - 68, items[ci].desc, 15, 0xD8DFEEFF);
    text(PX0 + 30, PY0 + PH - 40, "Appliqué en direct et enregistré dans pbr-settings.cfg (partagé avec le lanceur).", 13, 0x7E88A4FF);

    if (show_help) {
        rect(PX0 + 20, PY0 + 16, PW - 40, PH - 32, 0x101420FA);
        rect(PX0 + 20, PY0 + 16, PW - 40, 4, 0xFFCB05FF);
        text(PX0 + 48, PY0 + 36, "Raccourcis et commandes", 32, 0xFFCB05FF);
        static const char* const lines[] = {
            "Souris : viseur IR = pointeur, clic gauche = A, clic droit / molette = B",
            "Clavier : Entrée / Espace = A,  Retour / X / C = B,  Flèches / ZQSD = croix",
            "Touches : 1 / 2,  + / - (ou P / M),  Échap / Tab = HOME",
            "F1 (ou Retour+Démarrer manette) = ce menu de réglages (Tab / Q / E = onglets)",
            "F2 = avance rapide configurable (2x / 3x / 4x / illimitée)",
            "F3 = cycle HUD (masqué / compact / télémétrie + graphe 60 trames)",
            "F11 ou Alt+Entrée = plein écran sans bordure  |  F12 = capture PNG",
            "Manettes 1 à 4 : XInput (vibrations réglables) ou DirectInput / SDL",
            "Mapping personnalisé : pbr-padmap.cfg (onglet Contrôles du lanceur)",
            "Cliquez ou appuyez sur Échap pour fermer cette aide." };
        for (int i = 0; i < 10; i++)
            text(PX0 + 48, PY0 + 96.0f + (float)i * 48.0f, lines[i], 18, i == 9 ? 0x8F98B2FF : 0xE8ECF4FF);
    }
}

/* ---- Graphe de temps d'image 60 trames pour le HUD télémétrie ---- */
#define FT_HIST 60
static float ft_ring[FT_HIST];
static int ft_pos;
static unsigned long long ft_prev_us;

static void draw_hud(int fps_shown, float ft_ms, int fps_on) {
    float x = 10.0f, y = 10.0f;
    if (fps_on == 1) {
        char b[64];
        if (g_fastfwd) {
            if (g_set.ffspeed == 0) snprintf(b, sizeof b, "%d i/s  [MAX]", fps_shown);
            else snprintf(b, sizeof b, "%d i/s  [%dx]", fps_shown, g_set.ffspeed >= 2 ? g_set.ffspeed : 2);
        } else snprintf(b, sizeof b, "%d i/s", fps_shown);
        float bw = text_w(b, 20) + 22.0f, bh = 32.0f;
        if (g_set.hud_pos == 1 || g_set.hud_pos == 3) x = 1280.0f - bw - 10.0f;
        if (g_set.hud_pos == 2 || g_set.hud_pos == 3) y = 720.0f - bh - 10.0f;
        rect(x, y, bw, bh, 0x0C101AD8);
        rect(x, y, 3, bh, 0x7BD88FFF);
        text(x + 11, y + 5, b, 20, 0x7BD88FFF);
    } else if (fps_on >= 2) {
        static const char* const up_nm[7] = { "Bilin", "FSR1", "NIS", "CAS", "SGSR", "TSR", "Lanczos" };
        static const char* const aa_nm[4] = { "Off", "FXAA", "FXAA+", "SMAA" };
        char l1[112], l2[144];
        snprintf(l1, sizeof l1, "%d i/s  (%.1f ms)  |  GL %.2f ms  |  %u appels%s",
                 fps_shown, ft_ms, gxr_last_draw_ms(), gxr_last_frame_draws(), g_fastfwd ? "  [FF]" : "");
        snprintf(l2, sizeof l2, "%dx (%dx%d)  MSAA %dx  %s  AA %s%s%s%s",
                 g_set.scale, 640 * g_set.scale, 528 * g_set.scale,
                 g_set.msaa, up_nm[g_set.upscale], aa_nm[g_set.aa],
                 g_set.ssao ? "  SSAO" : "", g_set.bloom ? "  Bloom" : "", g_set.framegen ? "  FG" : "");
        float bw = text_w(l1, 16), bw2 = text_w(l2, 14);
        if (bw2 > bw) bw = bw2;
        if (bw < 280.0f) bw = 280.0f;
        float box_w = bw + 24.0f, box_h = 88.0f;
        if (g_set.hud_pos == 1 || g_set.hud_pos == 3) x = 1280.0f - box_w - 10.0f;
        if (g_set.hud_pos == 2 || g_set.hud_pos == 3) y = 720.0f - box_h - 10.0f;
        rect(x, y, box_w, box_h, 0x0B0F19E2);
        rect(x, y, 3, box_h, 0xFFCB05FF);
        text(x + 12, y + 6, l1, 16, 0x7BD88FFF);
        text(x + 12, y + 26, l2, 14, 0xC6D0E6FF);
        /* Graphe temps d'image sur 60 trames (échelle 0..33.3 ms, ligne repère 16.7 ms) */
        float gx = x + 12.0f, gy = y + 48.0f, gw = box_w - 24.0f, gh = 32.0f;
        rect(gx, gy, gw, gh, 0x070A12FF);
        rect(gx, gy + gh * 0.5f, gw, 1.0f, 0x3A466699);   /* repère 16.7 ms (60 i/s) */
        float bar_w = gw / (float)FT_HIST;
        for (int k = 0; k < FT_HIST; k++) {
            float ms = ft_ring[(ft_pos + k) % FT_HIST];
            if (ms <= 0.1f) continue;
            float frac = ms / 33.33f;
            if (frac > 1.0f) frac = 1.0f;
            float bh = frac * gh;
            uint32_t col = ms <= 17.5f ? 0x5AD680FF : ms <= 25.0f ? 0xFFCB05FF : 0xEB5757FF;
            rect(gx + (float)k * bar_w, gy + gh - bh, bar_w > 1.5f ? bar_w - 0.8f : bar_w, bh, col);
        }
    } else if (g_fastfwd && !g_menu_open) {
        char b[24];
        if (g_set.ffspeed == 0) snprintf(b, sizeof b, ">> MAX");
        else snprintf(b, sizeof b, ">> %dx", g_set.ffspeed >= 2 ? g_set.ffspeed : 2);
        rect(10, 10, text_w(b, 18) + 18, 30, 0x0D111ACC);
        text(19, 14, b, 18, 0xFFCB05FF);
    }
}

/* Appelé à chaque présentation (fil de rendu). */
static void menu_test_script(void) {
    static const char* sp; static int init; static int frame;
    if (!init) { init = 1; sp = getenv("PBR_MENUSCRIPT"); }
    frame++;
    if (!sp) return;
    tabs_build();
    for (const char* t = sp; t && *t; t = strchr(t, ',') ? strchr(t, ',') + 1 : NULL) {
        int f = atoi(t); const char* c = strchr(t, ':'); if (!c || f != frame) continue; c++;
        if (!strncmp(c, "open", 4) && !g_menu_open) menu_toggle();
        else if (!strncmp(c, "close", 5) && g_menu_open) menu_toggle();
        else if (!strncmp(c, "tab", 3)) { cur_tab = atoi(c + 3) % T_NB; ensure_visible(); }
        else if (!strncmp(c, "down", 4)) { int n = tab_cnt[cur_tab]; if (n) tab_sel[cur_tab] = (tab_sel[cur_tab] + 1) % n; ensure_visible(); }
        else if (!strncmp(c, "up", 2)) { int n = tab_cnt[cur_tab]; if (n) tab_sel[cur_tab] = (tab_sel[cur_tab] + n - 1) % n; ensure_visible(); }
        else if (!strncmp(c, "left", 4)) activate(current_item(), -1);
        else if (!strncmp(c, "right", 5)) activate(current_item(), 1);
        else if (!strncmp(c, "toast", 5)) menu_toast("Capture enregistrée (screenshots/)");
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
        if (!any || (close_us && menu_real_us() - close_us > 400000ULL)) g_input_blocked = 0;
    }

    int fps_on = g_paused ? 0 : g_set.show_fps;
    static unsigned long long t0; static int frames; static int fps_shown; static float ft_ms;
    unsigned long long now = menu_real_us();
    if (ft_prev_us && now > ft_prev_us) {
        float dt_ms = (float)(now - ft_prev_us) * 0.001f;
        if (dt_ms < 200.0f) { ft_ring[ft_pos] = dt_ms; ft_pos = (ft_pos + 1) % FT_HIST; }
    }
    ft_prev_us = now;
    frames++;
    if (now - t0 >= 500000) {
        double dt = (double)(now - t0);
        fps_shown = (int)((double)frames * 1000000.0 / dt + 0.5);
        ft_ms = frames > 0 ? (float)(dt / (1000.0 * (double)frames)) : 0.0f;
        frames = 0; t0 = now;
    }
    int toast_on = (toast_until_us > now && toast_msg[0] != 0);
    if (!g_menu_open && !fps_on && !g_bg_paused && !g_fastfwd && !toast_on) return;

    if (!ui_ready) ui_init();
    float sc = (float)w / 1280.0f; if ((float)h / 720.0f < sc) sc = (float)h / 720.0f;
    float ox = (w - 1280.0f * sc) * 0.5f, oy = (h - 720.0f * sc) * 0.5f;
    if (g_menu_open) menu_input(w, h, sc, ox, oy);
    vn = 0;
    if (g_menu_open) draw_menu(sc, ox, oy, w, h);
    if (g_bg_paused && !g_menu_open) {
        const char* m = "Pause : cliquez dans la fenêtre pour reprendre";
        float tw = text_w(m, 24);
        rect(640 - tw / 2 - 22, 330, tw + 44, 52, 0x0D111AE6);
        rect(640 - tw / 2 - 22, 330, 4, 52, 0xFFCB05FF);
        text(640 - tw / 2, 342, m, 24, 0xFFCB05FF);
    }
    draw_hud(fps_shown, ft_ms, fps_on);
    if (toast_on && !g_menu_open) {
        float tw = text_w(toast_msg, 17);
        float bx = 640.0f - (tw + 32.0f) * 0.5f, by = 668.0f;
        rect(bx, by, tw + 32.0f, 36.0f, 0x101522E8);
        rect(bx, by, 4.0f, 36.0f, 0xFFCB05FF);
        text(bx + 16.0f, by + 8.0f, toast_msg, 17, 0xF5F7FAFF);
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

int menu_wants_redraw(void) { return g_menu_open || g_bg_paused; }
