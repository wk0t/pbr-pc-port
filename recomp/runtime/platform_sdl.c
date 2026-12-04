/* Plateforme portable Linux / macOS / Android via SDL2 (OpenGL 3.3 Core sur bureau, OpenGL ES 3.2 sur Android).
 * Implemente exactement la meme interface platform_* que platform.c (Windows natif). */
#ifndef _WIN32
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "glf.h"
#include "pal.h"
#include "hle.h"
#include "gx.h"
#include "menu.h"
#include "mods.h"

void gxr_apply_pending(void);
void gxr_force_redraw(void);
volatile int g_fastfwd;

#if !defined(__ANDROID__) && !defined(__APPLE__)
#define X(ret, name, args) PFN_gl##name gl##name;
GLF_LIST(X)
#undef X
#endif

static SDL_Window* win;
static SDL_GLContext glctx;
static int win_w = 1024, win_h = 768;
static int presented;
uint8_t platform_keys[256];
uint8_t platform_latch[8];
static int mouse_x, mouse_y, mouse_seen;
static volatile int req_fs = -1, req_shot;
static int wheel_ticks;
static int fullscreen;
static volatile int g_monitor_hz = 60, g_swap_interval_ok, g_vsync_locked;

int g_widescreen;
int g_show_window = 1;
int g_shot_frame = -1;
const char* g_shot_path = "frame.bmp";
int g_exit_after_shot;
int g_shot_every;
const char* g_shot_dir = "shots";
volatile int g_paused;
volatile int g_bg_paused;
volatile int g_bg_muted;

/* Manettes SDL2 (jusqu'a 4 joueurs) + surcouche tactile Android */
static SDL_GameController* g_pads[4];
static volatile uint32_t g_touch_mask;
static volatile int g_touch_ptr_valid;
static volatile float g_touch_ptr_x, g_touch_ptr_y;

void platform_android_set_buttons(uint32_t mask) { g_touch_mask = mask; }
void platform_android_set_pointer(int valid, float nx, float ny) {
    g_touch_ptr_x = nx; g_touch_ptr_y = ny; g_touch_ptr_valid = valid;
}

unsigned platform_presented_count(void) { return (unsigned)presented; }
int platform_mouse(int* x, int* y) { if (!mouse_seen) return 0; *x = mouse_x; *y = mouse_y; return 1; }
void platform_request_fullscreen(int want) { req_fs = want ? 1 : 0; }
void platform_request_screenshot(void) { req_shot = 3; }
int platform_wheel_take(void) { int t = wheel_ticks; wheel_ticks = 0; return t; }
void platform_set_window(int w, int h) { if (w >= 320 && h >= 240) { win_w = w; win_h = h; } }
void platform_window_size(int* w, int* h) { *w = win_w; *h = win_h; }
int platform_refresh_hz(void) { return g_monitor_hz; }

int platform_target_fps(void) {
    extern int g_det;
    if (g_det || g_set.framegen <= 0) return 60;
    if (g_set.fpscap < 0) return 0;
    if (g_set.fpscap == 0) return g_monitor_hz > 60 ? g_monitor_hz : 120;
    return g_set.fpscap;
}
int platform_interp_active(void) {
    extern int g_det;
    return !g_det && g_show_window && win && !g_paused && !g_bg_paused &&
           g_set.framegen > 0 && (g_set.fpscap < 0 || g_set.fpscap == 0 || g_set.fpscap > 60) && gxr_can_interp();
}
int platform_vsync_60hz(void) {
    extern int g_det;
    if (platform_interp_active()) return 0;
    return !g_det && g_set.vsync && g_swap_interval_ok && g_show_window && win && g_monitor_hz >= 58 && g_monitor_hz <= 62;
}
int platform_vsync_locked(void) { return g_vsync_locked && platform_vsync_60hz(); }
void platform_vsync_unlock(void) { g_vsync_locked = 0; }

void platform_display_rect(int w, int h, int* x0, int* y0, int* dw, int* dh) {
    int num = g_widescreen ? 16 : 4, den = g_widescreen ? 9 : 3;
    if (g_set.aspect == 1) { *x0 = 0; *y0 = 0; *dw = w; *dh = h; return; }
    if (g_set.aspect == 3) { num = 21; den = 9; }
    else if (g_set.aspect == 4) { num = 4; den = 3; }
    *dw = w; *dh = w * den / num;
    if (*dh > h) { *dh = h; *dw = h * num / den; }
    if (g_set.aspect == 2) {
        int bw = g_widescreen ? 854 : 640, k = (w / bw < h / 480) ? w / bw : h / 480;
        if (k >= 1) { *dw = bw * k; *dh = 480 * k; }
    }
    *x0 = (w - *dw) / 2; *y0 = (h - *dh) / 2;
}

#define WIDE_PTR_X (407.3f / 512.0f)
#define WIDE_PTR_Y (305.1f / 288.0f)
int platform_pointer(float* nx, float* ny) {
    if (g_touch_ptr_valid) { *nx = g_touch_ptr_x; *ny = g_touch_ptr_y; return 1; }
    if (!mouse_seen) return 0;
    int x0, y0, dw, dh;
    platform_display_rect(win_w, win_h, &x0, &y0, &dw, &dh);
    if (dw <= 0 || dh <= 0 || mouse_x < x0 || mouse_x >= x0 + dw || mouse_y < y0 || mouse_y >= y0 + dh) return 0;
    float x = (float)(mouse_x - x0) / (float)dw * 2.0f - 1.0f;
    float y = (float)(mouse_y - y0) / (float)dh * 2.0f - 1.0f;
    if (g_widescreen) { x /= WIDE_PTR_X; y /= WIDE_PTR_Y; }
    *nx = x; *ny = y;
    return 1;
}

#if !defined(__ANDROID__) && !defined(__APPLE__)
int glf_load(void) {
#define X(ret, name, args) gl##name = (PFN_gl##name)SDL_GL_GetProcAddress("gl" #name); if (!gl##name) { fprintf(stderr, "GL manquant : gl" #name "\n"); return -1; }
    GLF_LIST(X)
#undef X
    return 0;
}
#endif

static int sdl_key_to_vk(SDL_Keycode k) {
    if (k >= SDLK_a && k <= SDLK_z) return 'A' + (int)(k - SDLK_a);
    if (k >= SDLK_0 && k <= SDLK_9) return '0' + (int)(k - SDLK_0);
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0D;
    case SDLK_ESCAPE: return 0x1B;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_SPACE: return 0x20;
    case SDLK_LEFT: return 0x25;
    case SDLK_UP: return 0x26;
    case SDLK_RIGHT: return 0x27;
    case SDLK_DOWN: return 0x28;
    case SDLK_LSHIFT: case SDLK_RSHIFT: return 0x10;
    case SDLK_LCTRL: case SDLK_RCTRL: return 0x11;
    case SDLK_LALT: case SDLK_RALT: return 0x12;
    case SDLK_F1: return 0x70;
    case SDLK_F2: return 0x71;
    case SDLK_F3: return 0x72;
    case SDLK_F4: return 0x73;
    case SDLK_F5: return 0x74;
    case SDLK_F11: return 0x7A;
    case SDLK_F12: return 0x7B;
    default: return 0;
    }
}

static void refresh_pads(void) {
    int n = SDL_NumJoysticks();
    for (int i = 0; i < 4; i++) {
        if (g_pads[i] && !SDL_GameControllerGetAttached(g_pads[i])) {
            SDL_GameControllerClose(g_pads[i]);
            g_pads[i] = NULL;
        }
    }
    for (int j = 0; j < n; j++) {
        if (!SDL_IsGameController(j)) continue;
        int already = 0;
        SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(j);
        for (int i = 0; i < 4; i++)
            if (g_pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[i])) == jid) { already = 1; break; }
        if (already) continue;
        for (int i = 0; i < 4; i++) {
            if (!g_pads[i]) { g_pads[i] = SDL_GameControllerOpen(j); break; }
        }
    }
}

int platform_sdl_get_pad(int ch, uint32_t* buttons, float* lx, float* ly, float* rx, float* ry) {
    *buttons = 0; *lx = 0.0f; *ly = 0.0f; *rx = 0.0f; *ry = 0.0f;
    if (ch < 0 || ch >= 4) return 0;
    int active = 0;
    if (ch == 0 && g_touch_mask) {
        *buttons |= g_touch_mask;
        active = 1;
    }
    SDL_GameController* gc = g_pads[ch];
    if (!gc) return active;
    uint32_t m = *buttons;
    /* Mapping identique a XInput dans hle_input.c (masques KPAD/WPAD) */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  m |= 0x0001u;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) m |= 0x0002u;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  m |= 0x0004u;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP))    m |= 0x0008u;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START))      m |= 0x0010u; /* PLUS */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y))          m |= 0x0100u; /* TWO */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X))          m |= 0x0200u; /* ONE */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B) ||
        SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  m |= 0x0400u; /* B */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A) ||
        SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) m |= 0x0800u; /* A */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK))       m |= 0x1000u; /* MINUS */
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE))      m |= 0x8000u; /* HOME */
    *buttons = m;
    *lx = (float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX) / 32767.0f;
    *ly = (float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY) / 32767.0f;
    *rx = (float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.0f;
    *ry = (float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.0f;
    return 1;
}

void platform_sdl_rumble(int ch, int on, int strength_pct) {
    if (ch < 0 || ch >= 4 || !g_pads[ch]) return;
    Uint16 mag = on ? (Uint16)(65535 * (strength_pct < 0 ? 0 : strength_pct > 100 ? 100 : strength_pct) / 100) : 0;
    SDL_GameControllerRumble(g_pads[ch], mag, mag, on ? 120 : 0);
}

static void update_monitor_hz(void) {
    if (!win) return;
    int idx = SDL_GetWindowDisplayIndex(win);
    SDL_DisplayMode dm;
    if (idx >= 0 && SDL_GetCurrentDisplayMode(idx, &dm) == 0 && dm.refresh_rate >= 24 && dm.refresh_rate <= 500)
        g_monitor_hz = dm.refresh_rate;
}

static void toggle_fullscreen(void) {
    if (!win) return;
    fullscreen = !fullscreen;
    SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_GL_GetDrawableSize(win, &win_w, &win_h);
    update_monitor_hz();
    g_vsync_locked = 0;
    g_set.fullscreen = fullscreen;
}

int platform_init(void) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) {
        fprintf(stderr, "SDL_Init echoue : %s\n", SDL_GetError());
        return -1;
    }
#ifdef PBR_GLES
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#ifdef __APPLE__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (!g_show_window) flags |= SDL_WINDOW_HIDDEN;
#ifdef __ANDROID__
    flags |= SDL_WINDOW_FULLSCREEN;
    fullscreen = 1;
#endif
    int disp = g_set.monitor > 0 ? g_set.monitor - 1 : 0;
    if (disp >= SDL_GetNumVideoDisplays()) disp = 0;
    win = SDL_CreateWindow("Pokemon Battle Revolution", SDL_WINDOWPOS_CENTERED_DISPLAY(disp),
                           SDL_WINDOWPOS_CENTERED_DISPLAY(disp), win_w, win_h, flags);
    if (!win) { fprintf(stderr, "SDL_CreateWindow echoue : %s\n", SDL_GetError()); return -2; }
    glctx = SDL_GL_CreateContext(win);
    if (!glctx) { fprintf(stderr, "SDL_GL_CreateContext echoue : %s\n", SDL_GetError()); return -3; }
    SDL_GL_MakeCurrent(win, glctx);
    if (glf_load()) return -5;
    SDL_GL_GetDrawableSize(win, &win_w, &win_h);
    update_monitor_hz();
    refresh_pads();
    if (g_set.fullscreen && !fullscreen && g_show_window) toggle_fullscreen();
    g_swap_interval_ok = (SDL_GL_SetSwapInterval(g_set.vsync ? 1 : 0) == 0);
    hle_log("[plateforme] SDL2 + OpenGL : %s (%s) %dx%d %d Hz\n",
            (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION), win_w, win_h, g_monitor_hz);
    return 0;
}

void platform_gl_detach(void) { if (win) SDL_GL_MakeCurrent(win, NULL); }
void platform_gl_attach(void) { if (win && glctx) SDL_GL_MakeCurrent(win, glctx); }

void platform_poll(void) {
    if (req_fs >= 0) { int want = req_fs; req_fs = -1; if (want != fullscreen) toggle_fullscreen(); }
    SDL_ShowCursor((g_set.oscursor || g_menu_open) ? SDL_ENABLE : SDL_DISABLE);
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT: sched_quit(); break;
        case SDL_WINDOWEVENT:
            if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESIZED) {
                SDL_GL_GetDrawableSize(win, &win_w, &win_h);
                update_monitor_hz();
            } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                memset(platform_keys, 0, sizeof platform_keys);
                memset(platform_latch, 0, sizeof platform_latch);
                if (g_set.bgpause) g_bg_paused = 1;
                if (g_set.bgmute) g_bg_muted = 1;
            } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_bg_paused = 0; g_bg_muted = 0;
            }
            break;
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
            refresh_pads();
            break;
        case SDL_KEYDOWN: {
            if (!ev.key.repeat) {
                SDL_Keycode k = ev.key.keysym.sym;
                if (k == SDLK_F11 || (k == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT))) { toggle_fullscreen(); break; }
                if (k == SDLK_F1) { menu_toggle(); break; }
                if (k == SDLK_F2) { g_fastfwd = !g_fastfwd; menu_toast(g_fastfwd ? "Avance rapide : activee" : "Avance rapide : normale"); break; }
                if (k == SDLK_F3) { g_paused = !g_paused; menu_toast(g_paused ? "Pause" : "Reprise"); break; }
                if (k == SDLK_F12) { platform_request_screenshot(); break; }
                if (k == SDLK_ESCAPE && g_menu_open) { menu_toggle(); break; }
            }
            int vk = sdl_key_to_vk(ev.key.keysym.sym);
            if (vk > 0 && vk < 256) platform_keys[vk] = 1;
            break;
        }
        case SDL_KEYUP: {
            int vk = sdl_key_to_vk(ev.key.keysym.sym);
            if (vk > 0 && vk < 256) platform_keys[vk] = 0;
            break;
        }
        case SDL_MOUSEMOTION: {
            int ww = 1, wh = 1;
            SDL_GetWindowSize(win, &ww, &wh);
            mouse_x = (int)((long long)ev.motion.x * win_w / (ww > 0 ? ww : 1));
            mouse_y = (int)((long long)ev.motion.y * win_h / (wh > 0 ? wh : 1));
            mouse_seen = 1;
            break;
        }
        case SDL_MOUSEBUTTONDOWN:
            if (ev.button.button == SDL_BUTTON_LEFT) { platform_keys[1] = 1; platform_latch[1] = 1; }
            else if (ev.button.button == SDL_BUTTON_RIGHT) { platform_keys[2] = 1; platform_latch[2] = 1; }
            else if (ev.button.button == SDL_BUTTON_MIDDLE) { platform_keys[4] = 1; platform_latch[4] = 1; }
            break;
        case SDL_MOUSEBUTTONUP:
            if (ev.button.button == SDL_BUTTON_LEFT) platform_keys[1] = 0;
            else if (ev.button.button == SDL_BUTTON_RIGHT) platform_keys[2] = 0;
            else if (ev.button.button == SDL_BUTTON_MIDDLE) platform_keys[4] = 0;
            break;
        case SDL_MOUSEWHEEL:
            wheel_ticks += ev.wheel.y;
            break;
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION: {
            mouse_x = (int)(ev.tfinger.x * (float)win_w);
            mouse_y = (int)(ev.tfinger.y * (float)win_h);
            mouse_seen = 1;
            break;
        }
        default: break;
        }
    }
}

static void save_bmp(const char* path, int w, int h) {
    uint8_t* px = (uint8_t*)malloc((size_t)w * (size_t)h * 4);
    if (!px) return;
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    /* Conversion RGBA -> BGRA pour BMP 32 bits compatible avec Windows */
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint8_t r = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = r;
    }
    FILE* f = pbr_fopen(path, "wb");
    if (f) {
        uint32_t size = 54 + (uint32_t)w * (uint32_t)h * 4;
        uint8_t hdr[54] = { 'B', 'M' };
        memcpy(hdr + 2, &size, 4); hdr[10] = 54; hdr[14] = 40;
        memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &h, 4); hdr[26] = 1; hdr[28] = 32;
        fwrite(hdr, 1, 54, f); fwrite(px, 1, (size_t)w * (size_t)h * 4, f); fclose(f);
    }
    free(px);
}

static void save_screenshot_png(int w, int h) {
    uint8_t* px = (uint8_t*)malloc((size_t)w * (size_t)h * 4);
    if (!px) return;
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    uint8_t* row = (uint8_t*)malloc((size_t)w * 4);
    if (row) {
        for (int y = 0; y < h / 2; y++) {
            uint8_t* a = px + (size_t)y * (size_t)w * 4;
            uint8_t* b = px + (size_t)(h - 1 - y) * (size_t)w * 4;
            memcpy(row, a, (size_t)w * 4); memcpy(a, b, (size_t)w * 4); memcpy(b, row, (size_t)w * 4);
        }
        free(row);
    }
    pbr_mkdir("screenshots");
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    static unsigned shot_n;
    char p[128];
    snprintf(p, sizeof p, "screenshots/pbr-%04d%02d%02d-%02d%02d%02d-%02u.png",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ++shot_n % 100);
    if (mods_save_png(p, px, w, h)) menu_toast("Capture enregistree (screenshots/)");
    else { snprintf(p, sizeof p, "capture-%04u.bmp", shot_n); save_bmp(p, w, h); menu_toast("Capture BMP enregistree"); }
    free(px);
}

void platform_present_interp(float alpha) {
    if (!win) return;
    { extern void gxr_sync(void); gxr_sync(); }
    SDL_GL_GetDrawableSize(win, &win_w, &win_h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    gxr_blit_interp(win_w, win_h, alpha);
    menu_present(win_w, win_h);
    SDL_GL_SwapWindow(win);
}

void platform_present(void) {
    if (!win) return;
    { extern void gxr_sync(void); gxr_sync(); }
    {
        static int cur_vs = -1;
        int want_vs = (g_set.vsync && !platform_interp_active()) ? 1 : 0;
        if (cur_vs != want_vs) { g_swap_interval_ok = (SDL_GL_SetSwapInterval(want_vs) == 0); cur_vs = want_vs; g_vsync_locked = 0; }
    }
    if (menu_wants_redraw()) gxr_force_redraw();
    gxr_apply_pending();
    if (!gxr_frame_ready()) { g_vsync_locked = 0; return; }
    SDL_GL_GetDrawableSize(win, &win_w, &win_h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    gxr_blit_to_screen(win_w, win_h);
    presented++;
    if (req_shot && --req_shot == 0) save_screenshot_png(win_w, win_h);
    menu_present(win_w, win_h);
    if (g_shot_frame >= 0 && presented == g_shot_frame) {
        save_bmp(g_shot_path, win_w, win_h);
        if (g_exit_after_shot) { fflush(NULL); _exit(0); }
    }
    if (g_shot_every > 0 && presented % (unsigned)g_shot_every == 0) {
        char p[600]; snprintf(p, sizeof p, "%s/s%05u.bmp", g_shot_dir, presented);
        save_bmp(p, win_w, win_h);
    }
    extern unsigned long long g_swap_tsc;
    unsigned long long t0 = pbr_rdtsc();
    SDL_GL_SwapWindow(win);
    g_swap_tsc += pbr_rdtsc() - t0;
}
#endif /* !_WIN32 */
