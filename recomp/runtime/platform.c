/* Plateforme Windows : fenêtre, contexte OpenGL 3.3, clavier, présentation, capture d'écran. */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glf.h"
#include <mmsystem.h>
#include "hle.h"
#include "gx.h"
#include "menu.h"
#include "mods.h"
void gxr_apply_pending(void);
void gxr_force_redraw(void);
volatile int g_fastfwd;

#define X(ret, name, args) PFN_gl##name gl##name;
GLF_LIST(X)
#undef X

typedef HGLRC (WINAPI* PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int*);
typedef BOOL (WINAPI* PFN_wglSwapIntervalEXT)(int);

static HWND hwnd;
static HDC hdc;
static HGLRC hglrc;
static int win_w = 1024, win_h = 768;
static int presented;
uint8_t platform_keys[256];
uint8_t platform_latch[8];
static int mouse_x, mouse_y, mouse_seen, mouse_tracking;
static volatile int req_fs = -1, req_shot;   /* demandes du menu : plein écran (traité par le fil de la fenêtre) et capture d'écran */
int platform_mouse(int* x, int* y) { if (!mouse_seen) return 0; *x = mouse_x; *y = mouse_y; return 1; }
void platform_request_fullscreen(int want) { req_fs = want ? 1 : 0; }
void platform_request_screenshot(void) { req_shot = 3; }
static int wheel_ticks;
/* Crans de molette accumulés depuis le dernier appel (positif = vers le haut). */
int platform_wheel_take(void) { int t = wheel_ticks; wheel_ticks = 0; return t; }

/* Plein écran sans bordure (F11 ou Alt+Entrée). */
static int fullscreen; static WINDOWPLACEMENT saved_place; static LONG saved_exstyle; static int have_saved_place;
static volatile int g_monitor_hz = 60, g_swap_interval_ok, g_vsync_locked;

/* Sélection multi-moniteurs native Windows (EnumDisplayMonitors) : monitor 0 = principal, 1..N = écrans détectés. */
typedef struct { HMONITOR list[8]; int count; } MonEnum;
static BOOL CALLBACK mon_enum_cb(HMONITOR hm, HDC dc, LPRECT rc, LPARAM lp) {
    (void)dc; (void)rc;
    MonEnum* me = (MonEnum*)lp;
    if (me->count < 8) me->list[me->count++] = hm;
    return TRUE;
}
static HMONITOR target_monitor(void) {
    if (g_set.monitor > 0) {
        MonEnum me; me.count = 0;
        EnumDisplayMonitors(NULL, NULL, mon_enum_cb, (LPARAM)&me);
        int idx = g_set.monitor - 1;
        if (idx >= 0 && idx < me.count) return me.list[idx];
    }
    return hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
}
static void update_clip_cursor(void) {
    if (!hwnd) return;
    if (g_set.clipcursor && fullscreen && !g_menu_open && GetForegroundWindow() == hwnd) {
        RECT r;
        if (GetWindowRect(hwnd, &r)) ClipCursor(&r);
    } else {
        ClipCursor(NULL);
    }
}
static void apply_dark_titlebar(HWND h) {
    /* Barre de titre sombre native Windows 10/11 (DwmSetWindowAttribute chargé dynamiquement : zéro dépendance statique). */
    typedef HRESULT (WINAPI* PFN_DwmSet)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    PFN_DwmSet fn = (PFN_DwmSet)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        BOOL dark = TRUE;
        if (FAILED(fn(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark)))
            fn(h, 19, &dark, sizeof dark);
    }
}

static void update_monitor_hz(void) {
    if (!hwnd) return;
    MONITORINFOEXA mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
    if (GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi)) {
        DEVMODEA dm; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 24 && dm.dmDisplayFrequency <= 500)
            g_monitor_hz = (int)dm.dmDisplayFrequency;
    }
}
int platform_refresh_hz(void) { return g_monitor_hz; }
int platform_target_fps(void) {
    extern int g_det;
    if (g_det || g_set.framegen <= 0) return 60;
    if (g_set.fpscap < 0) return 0;   /* illimité */
    if (g_set.fpscap == 0) return g_monitor_hz > 60 ? g_monitor_hz : 120;
    return g_set.fpscap;
}
int platform_interp_active(void) {
    extern int g_det;
    return !g_det && g_show_window && hwnd && !IsIconic(hwnd) && !g_paused && !g_bg_paused &&
           g_set.framegen > 0 && (g_set.fpscap < 0 || g_set.fpscap == 0 || g_set.fpscap > 60) && gxr_can_interp();
}
int platform_vsync_60hz(void) {
    extern int g_det;
    if (platform_interp_active()) return 0;
    return !g_det && g_set.vsync && g_swap_interval_ok && g_show_window && hwnd && !IsIconic(hwnd) && g_monitor_hz >= 58 && g_monitor_hz <= 62;
}
int platform_vsync_locked(void) { return g_vsync_locked && platform_vsync_60hz(); }
void platform_vsync_unlock(void) { g_vsync_locked = 0; }
static void toggle_fullscreen(void) {
    if (!hwnd) return;
    if (!fullscreen) {
        MONITORINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
        saved_place.length = sizeof saved_place;
        have_saved_place = GetWindowPlacement(hwnd, &saved_place) != 0;
        saved_exstyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
        if (GetMonitorInfoA(target_monitor(), &mi)) {
            int mw = mi.rcMonitor.right - mi.rcMonitor.left;
            int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
            SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowLongA(hwnd, GWL_EXSTYLE, saved_exstyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mw, mh, SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            if (mw > 0 && mh > 0) { win_w = mw; win_h = mh; }
            fullscreen = 1;
        }
    } else {
        SetWindowLongA(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowLongA(hwnd, GWL_EXSTYLE, saved_exstyle);
        if (have_saved_place) SetWindowPlacement(hwnd, &saved_place);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        RECT cr;
        if (GetClientRect(hwnd, &cr) && cr.right > 0 && cr.bottom > 0) { win_w = cr.right; win_h = cr.bottom; }
        fullscreen = 0;
    }
    update_monitor_hz();
    update_clip_cursor();
    g_vsync_locked = 0;
    g_set.fullscreen = fullscreen;   /* enregistré à la fermeture du menu ou au prochain changement de réglage */
}

int g_widescreen;   /* 1 = 16:9 (jeu informé par SCGetAspectRatio, image étirée à la présentation) */

/* Rectangle de l'image du jeu dans une fenêtre w x h : 4:3, 16:9, étiré, pixels entiers, 21:9 ou 4:3 forcé. */
void platform_display_rect(int w, int h, int* x0, int* y0, int* dw, int* dh) {
    int num = g_widescreen ? 16 : 4, den = g_widescreen ? 9 : 3;
    if (g_set.aspect == 1) { *x0 = 0; *y0 = 0; *dw = w; *dh = h; return; }   /* étiré à toute la fenêtre */
    if (g_set.aspect == 3) { num = 21; den = 9; }                            /* ultrawide 21:9 */
    else if (g_set.aspect == 4) { num = 4; den = 3; }                        /* 4:3 forcé */
    *dw = w; *dh = w * den / num;
    if (*dh > h) { *dh = h; *dw = h * num / den; }
    if (g_set.aspect == 2) {   /* pixels entiers : plus grand multiple entier de l'image native (640x480, ou 854x480 en 16:9) qui tient */
        int bw = g_widescreen ? 854 : 640, k = (w / bw < h / 480) ? w / bw : h / 480;
        if (k >= 1) { *dw = bw * k; *dh = 480 * k; }
    }
    *x0 = (w - *dw) / 2; *y0 = (h - *dh) / 2;
}

/* Position KPAD du pointeur pour que le curseur du jeu soit sous la souris. Renvoie 0 si la souris est hors de l'image.
 * 4:3 : le jeu place le curseur à pos * demi-taille de l'image (mesuré : 511,8 px/unité pour 512, 383,0 pour 384 en 1024x768).
 * 16:9 : le jeu réduit sa zone de pointage (mesuré par --pointer ±0,5 en 1024x576 : 407,3 px/unité en x pour 512, 305,1 en y
 * pour 288) ; on divise donc par ces rapports. Les scénarios (--pointer, --path, --auto) et le stick restent en coordonnées KPAD. */
#define WIDE_PTR_X (407.3f / 512.0f)
#define WIDE_PTR_Y (305.1f / 288.0f)
int platform_pointer(float* nx, float* ny) {
    if (!mouse_seen) return 0;
    int x0, y0, dw, dh;
    platform_display_rect(win_w, win_h, &x0, &y0, &dw, &dh);
    float fx = (float)(mouse_x - x0) / dw, fy = (float)(mouse_y - y0) / dh;
    *nx = fx * 2.0f - 1.0f; *ny = fy * 2.0f - 1.0f;   /* y positif vers le bas, comme KPAD */
    if (g_widescreen) { *nx /= WIDE_PTR_X; *ny /= WIDE_PTR_Y; }
    return fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1;
}
int g_start_fullscreen;
void platform_set_window(int w, int h) { if (w >= 320 && h >= 240) { win_w = w; win_h = h; } }
int g_shot_frame = -1, g_exit_after_shot;
const char* g_shot_path = "";
int g_shot_every;
const char* g_shot_dir = ".";
int g_show_window = 1;

int glf_load(void) {
#define X(ret, name, args) \
    gl##name = (PFN_gl##name)(void*)wglGetProcAddress("gl" #name); \
    if (!gl##name) { hle_log("[gl] fonction manquante : gl%s\n", #name); return -1; }
    GLF_LIST(X)
#undef X
    return 0;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    {   /* PBR_MSGLOG=1 : messages de fenêtre hors souris et dessin (diagnostic de l'activation, Alt+Tab) */
        static int lg = -1; if (lg < 0) lg = getenv("PBR_MSGLOG") != NULL;
        if (lg && m != WM_MOUSEMOVE && m != WM_SETCURSOR && m != WM_NCHITTEST && m != WM_PAINT && m != WM_TIMER) hle_log("[msg] %04X w=%llX l=%llX fg=%d\n", m, (unsigned long long)w, (unsigned long long)l, GetForegroundWindow() == h);
    }
    switch (m) {
    case WM_CLOSE: sched_quit(); return 0;
    case WM_SIZE: if (LOWORD(l) > 0 && HIWORD(l) > 0) { win_w = LOWORD(l); win_h = HIWORD(l); } return 0;
    case WM_DISPLAYCHANGE: case WM_MOVE: update_monitor_hz(); return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (w == VK_F11 || (w == VK_RETURN && (GetKeyState(VK_MENU) & 0x8000))) { if (!(l & 0x40000000)) { toggle_fullscreen(); settings_save(); menu_toast(fullscreen ? "Plein écran activé" : "Mode fenêtré"); } return 0; }   /* pas de répétition automatique */
        if (w == VK_F2 && !(l & 0x40000000)) {
            g_fastfwd = !g_fastfwd;
            char tb[64];
            if (g_fastfwd) {
                if (g_set.ffspeed == 0) snprintf(tb, sizeof tb, "Avance rapide : Illimitée");
                else snprintf(tb, sizeof tb, "Avance rapide : %dx", g_set.ffspeed >= 2 ? g_set.ffspeed : 2);
            } else snprintf(tb, sizeof tb, "Avance rapide désactivée");
            hle_log("[jeu] %s\n", tb);
            menu_toast(tb);
            return 0;
        }
        if (w == VK_F3 && !(l & 0x40000000)) {
            g_set.show_fps = (g_set.show_fps + 1) % 3;
            settings_save();
            static const char* const fm[3] = { "HUD masqué", "HUD compact activé", "Télémétrie complète + graphe" };
            menu_toast(fm[g_set.show_fps]);
            return 0;
        }
        if (w == VK_F12 && !(l & 0x40000000)) { platform_request_screenshot(); return 0; }
        if (w < 256) platform_keys[w] = 1;
        if (w == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) sched_quit();
        return 0;
    case WM_KEYUP: case WM_SYSKEYUP: if (w < 256) platform_keys[w] = 0; return 0;
    case WM_MOUSEMOVE:
        mouse_x = (short)LOWORD(l); mouse_y = (short)HIWORD(l); mouse_seen = 1;
        if (!mouse_tracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); mouse_tracking = 1; }
        return 0;
    case WM_MOUSELEAVE: {   /* pointeur hors de la fenêtre : pointeur IR perdu */
        /* Windows envoie aussi WM_MOUSELEAVE quand la fenêtre capture la souris (SetCapture au clic) : le curseur Poké Ball du jeu
         * disparaissait alors à chaque clic tant que la souris ne bougeait pas. On vérifie la position réelle du curseur. */
        /* Le curseur doit être au-dessus de NOTRE fenêtre, pas seulement dans son rectangle : quand une autre fenêtre la recouvre
         * (Alt+Tab, plein écran), TrackMouseEvent renvoyait aussitôt WM_MOUSELEAVE, en boucle (des centaines de milliers de messages),
         * et Windows ne parvenait plus à réactiver le jeu. */
        POINT pt;
        mouse_tracking = 0;
        if (GetCursorPos(&pt) && WindowFromPoint(pt) == h) {
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
            if (GetCapture() != h && TrackMouseEvent(&t)) mouse_tracking = 1;   /* sous capture, le suivi reprend au prochain WM_MOUSEMOVE */
            return 0;
        }
        mouse_seen = 0;
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            int hide = !g_menu_open && !g_bg_paused && !g_set.oscursor;
            if (hide) {
                int x0, y0, dw, dh;
                platform_display_rect(win_w, win_h, &x0, &y0, &dw, &dh);
                if (!mouse_seen || mouse_x < x0 || mouse_x > x0 + dw || mouse_y < y0 || mouse_y > y0 + dh) hide = 0;
            }
            SetCursor(hide ? NULL : LoadCursor(NULL, IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_ACTIVATEAPP:
        g_bg_paused = !w && g_set.bgpause;
        g_bg_muted = !w && g_set.bgmute;
        update_clip_cursor();
        if (w) {
            POINT pt;
            if (GetCursorPos(&pt) && ScreenToClient(h, &pt) && pt.x >= 0 && pt.y >= 0 && pt.x < win_w && pt.y < win_h) {
                mouse_x = pt.x; mouse_y = pt.y; mouse_seen = 1;
            }
        }
        return 0;
    case WM_LBUTTONDOWN: mouse_x = (short)LOWORD(l); mouse_y = (short)HIWORD(l); mouse_seen = 1; platform_keys[1] = 1; platform_latch[1] = 1; SetCapture(h); return 0;
    case WM_LBUTTONUP: platform_keys[1] = 0; if (!platform_keys[2] && !platform_keys[4]) ReleaseCapture(); return 0;
    case WM_RBUTTONDOWN: mouse_x = (short)LOWORD(l); mouse_y = (short)HIWORD(l); mouse_seen = 1; platform_keys[2] = 1; platform_latch[2] = 1; SetCapture(h); return 0;
    case WM_RBUTTONUP: platform_keys[2] = 0; if (!platform_keys[1] && !platform_keys[4]) ReleaseCapture(); return 0;
    case WM_MBUTTONDOWN: mouse_x = (short)LOWORD(l); mouse_y = (short)HIWORD(l); mouse_seen = 1; platform_keys[4] = 1; platform_latch[4] = 1; return 0;   /* molette cliquée = B aussi (VK_MBUTTON = 4) */
    case WM_MBUTTONUP: platform_keys[4] = 0; return 0;
    case WM_MOUSEWHEEL: wheel_ticks += GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA; return 0;
    case WM_KILLFOCUS: memset(platform_keys, 0, sizeof platform_keys); memset(platform_latch, 0, sizeof platform_latch); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int platform_init(void) {
    {   /* Per-Monitor DPI v2 si disponible (Windows 10+), sinon SetProcessDPIAware : plein écran et pointeur IR exacts sur tout écran */
        typedef BOOL (WINAPI* PFN_SetDpiCtx)(HANDLE);
        HMODULE u32 = GetModuleHandleA("user32.dll");
        PFN_SetDpiCtx fn = u32 ? (PFN_SetDpiCtx)(void*)GetProcAddress(u32, "SetProcessDpiAwarenessContext") : NULL;
        if (!fn || !fn((HANDLE)(intptr_t)-4)) SetProcessDPIAware();
    }
    /* Résolution d'horloge 1 ms (WinMM) + empêche la mise en veille pendant le jeu à la manette. */
    timeBeginPeriod(1);
    if (g_show_window) SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "PBRRecomp";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    {   /* icône : launcher/assets/pbr.ico (image fournie par le joueur, hors dépôt) ou PBR_ICON ; à défaut, icône Windows par défaut */
        const char* ip = getenv("PBR_ICON"); if (!ip) ip = "launcher\\assets\\pbr.ico";
        wc.hIcon = (HICON)LoadImageA(NULL, ip, IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    }
    RegisterClassA(&wc);
    RECT r = { 0, 0, win_w, win_h };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
    if (g_set.monitor > 0) {
        MONITORINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
        if (GetMonitorInfoA(target_monitor(), &mi)) {
            int ww = r.right - r.left, wh = r.bottom - r.top;
            wx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - ww) / 2;
            wy = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - wh) / 2;
        }
    }
    hwnd = CreateWindowA("PBRRecomp", "Pokemon Battle Revolution - portage natif", WS_OVERLAPPEDWINDOW | (g_show_window ? WS_VISIBLE : 0),
                         wx, wy, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) return -1;
    apply_dark_titlebar(hwnd);
    if (wc.hIcon) { const char* ip = getenv("PBR_ICON"); HICON sm = (HICON)LoadImageA(NULL, ip ? ip : "launcher\\assets\\pbr.ico", IMAGE_ICON, 16, 16, LR_LOADFROMFILE);
                    SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)wc.hIcon); if (sm) SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)sm); }
    hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd = { sizeof pfd, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32, 0,0,0,0,0,0,0,0,0,0,0,0,0, 24, 8, 0, PFD_MAIN_PLANE, 0, 0, 0, 0 };
    int pf = ChoosePixelFormat(hdc, &pfd);
    if (!pf || !SetPixelFormat(hdc, pf, &pfd)) { hle_log("[gl] format de pixel OpenGL refuse\n"); DestroyWindow(hwnd); hwnd = NULL; return -2; }
    HGLRC tmp = wglCreateContext(hdc);
    if (!tmp || !wglMakeCurrent(hdc, tmp)) { hle_log("[gl] contexte OpenGL de base impossible\n"); DestroyWindow(hwnd); hwnd = NULL; return -3; }
    hle_log("[gl] pilote : %s | %s\n", (const char*)glGetString(0x1F01 /* GL_RENDERER */), (const char*)glGetString(0x1F02 /* GL_VERSION */));
    PFN_wglCreateContextAttribsARB create = (PFN_wglCreateContextAttribsARB)(void*)wglGetProcAddress("wglCreateContextAttribsARB");
    if (create) {
        int attrs[] = { 0x2091, 3, 0x2092, 3, 0x9126, 0x1 /* core */, 0 };
        hglrc = create(hdc, NULL, attrs);
    }
    if (!hglrc) { hle_log("[gl] contexte 3.3 core indisponible\n"); wglMakeCurrent(NULL, NULL); wglDeleteContext(tmp); DestroyWindow(hwnd); hwnd = NULL; return -4; }
    wglMakeCurrent(NULL, NULL); wglDeleteContext(tmp);
    wglMakeCurrent(hdc, hglrc);
    if (glf_load()) return -5;
    PFN_wglSwapIntervalEXT swap = (PFN_wglSwapIntervalEXT)(void*)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap) { g_swap_interval_ok = swap(g_set.vsync ? 1 : 0) ? 1 : 0; }
    update_monitor_hz();
    hle_log("[gl] %s | %s (ecran %d Hz)\n", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION), g_monitor_hz);
    if (g_start_fullscreen && g_show_window) toggle_fullscreen();
    return 0;
}

/* Portables hybrides : demande le GPU dédié (NVIDIA Optimus / AMD PowerXpress) pour le contexte OpenGL. */
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

void platform_gl_detach(void) { wglMakeCurrent(NULL, NULL); }
void platform_gl_attach(void) { wglMakeCurrent(hdc, hglrc); }

unsigned platform_presented_count(void) { static int last; unsigned d = (unsigned)(presented - last); last = presented; return d; }

void platform_poll(void) {
    if (req_fs >= 0) { int want = req_fs; req_fs = -1; if (want != fullscreen) toggle_fullscreen(); }
    static int prev_clip = -1, prev_menu = -1, prev_hide = -1;
    if (prev_clip != g_set.clipcursor || prev_menu != (int)g_menu_open) {
        prev_clip = g_set.clipcursor; prev_menu = (int)g_menu_open;
        update_clip_cursor();
    }
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    /* Synchronise la position souris même au démarrage plein écran / après clic ou Alt+Tab sans mouvement,
     * et rafraîchit immédiatement le curseur Windows quand F1, la pause ou l'option oscursor change. */
    if (hwnd && g_show_window && !IsIconic(hwnd) && GetForegroundWindow() == hwnd) {
        POINT pt;
        if (GetCursorPos(&pt)) {
            HWND over = WindowFromPoint(pt);
            POINT cl = pt;
            if (ScreenToClient(hwnd, &cl) && cl.x >= 0 && cl.y >= 0 && cl.x < win_w && cl.y < win_h && (over == hwnd || GetCapture() == hwnd || fullscreen)) {
                mouse_x = cl.x; mouse_y = cl.y; mouse_seen = 1;
            }
            int hide = !g_menu_open && !g_bg_paused && !g_set.oscursor && mouse_seen;
            if (hide) {
                int x0, y0, dw, dh;
                platform_display_rect(win_w, win_h, &x0, &y0, &dw, &dh);
                if (mouse_x < x0 || mouse_x > x0 + dw || mouse_y < y0 || mouse_y > y0 + dh) hide = 0;
            }
            if (prev_hide != hide) {
                prev_hide = hide;
                if (over == hwnd || fullscreen) SetCursor(hide ? NULL : LoadCursor(NULL, IDC_ARROW));
            }
        }
    } else {
        prev_hide = -1;
    }
}

void platform_window_size(int* w, int* h) { *w = win_w; *h = win_h; }

static void save_bmp(const char* path, int w, int h) {
    uint8_t* px = (uint8_t*)malloc((size_t)w * h * 4);
    if (!px) return;
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px);
    FILE* f = pbr_fopen(path, "wb");
    if (f) {
        uint32_t size = 54 + (uint32_t)w * h * 4;
        uint8_t hdr[54] = { 'B', 'M' };
        memcpy(hdr + 2, &size, 4); hdr[10] = 54; hdr[14] = 40;
        memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &h, 4); hdr[26] = 1; hdr[28] = 32;
        fwrite(hdr, 1, 54, f); fwrite(px, 1, (size_t)w * h * 4, f); fclose(f);
        hle_log("[plateforme] capture ecrite : %s (%dx%d)\n", path, w, h);
    }
    free(px);
}

static void save_screenshot_png(int w, int h) {
    uint8_t* px = (uint8_t*)malloc((size_t)w * h * 4);
    if (!px) return;
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    /* OpenGL lit de bas en haut : retournement vertical pour PNG */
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
    SYSTEMTIME st; GetLocalTime(&st);
    static unsigned shot_n;
    char p[128];
    snprintf(p, sizeof p, "screenshots\\pbr-%04u%02u%02u-%02u%02u%02u-%02u.png",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, ++shot_n % 100);
    if (mods_save_png(p, px, w, h)) {
        hle_log("[plateforme] capture PNG ecrite : %s (%dx%d)\n", p, w, h);
        menu_toast("Capture enregistrée (screenshots/)");
    } else {
        snprintf(p, sizeof p, "capture-%04u.bmp", shot_n);
        save_bmp(p, w, h);
        menu_toast("Capture BMP enregistrée");
    }
    free(px);
}

/* Présentation d'une image intermédiaire générée par flux optique GPU (> 60 i/s) sans incrémenter la logique Wii. */
void platform_present_interp(float alpha) {
    if (!hdc || !hwnd || IsIconic(hwnd)) return;
    /* IMPORTANT : vider les dessins EFB en attente (ex. curseur Poké Ball en fin d'image) AVANT de basculer sur le framebuffer 0 ! */
    { extern void gxr_sync(void); gxr_sync(); }
    RECT cr;
    if (GetClientRect(hwnd, &cr) && cr.right > 0 && cr.bottom > 0) { win_w = cr.right; win_h = cr.bottom; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    gxr_blit_interp(win_w, win_h, alpha);
    menu_present(win_w, win_h);
    SwapBuffers(hdc);
}

void platform_present(void) {
    if (!hdc) return;
    if (g_show_window && hwnd && IsIconic(hwnd) && g_shot_frame < 0) { g_vsync_locked = 0; return; }
    { extern void gxr_sync(void); gxr_sync(); }
    {   /* synchronisation verticale modifiée par le menu (le contexte GL est courant sur ce fil) */
        static int cur_vs = -1;
        int want_vs = (g_set.vsync && !platform_interp_active()) ? 1 : 0;
        if (cur_vs != want_vs) { PFN_wglSwapIntervalEXT sw = (PFN_wglSwapIntervalEXT)(void*)wglGetProcAddress("wglSwapIntervalEXT"); if (sw) g_swap_interval_ok = sw(want_vs) ? 1 : 0; cur_vs = want_vs; g_vsync_locked = 0; }
    }   /* dessins en attente vers l'EFB avant de quitter son framebuffer (curseur perdu sinon) */
    if (menu_wants_redraw()) gxr_force_redraw();   /* menu ouvert : le jeu est en pause, l'image figée est redessinée sous le menu */
    gxr_apply_pending();                           /* résolution interne / anisotropie / MSAA modifiés par le menu */
    if (!gxr_frame_ready()) { g_vsync_locked = 0; return; }
    RECT cr;
    if (GetClientRect(hwnd, &cr) && cr.right > 0 && cr.bottom > 0) { win_w = cr.right; win_h = cr.bottom; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    gxr_blit_to_screen(win_w, win_h);
    presented++;
    if (req_shot && --req_shot == 0) {   /* capture demandée par F12 ou par le menu : image du jeu sans le menu */
        save_screenshot_png(win_w, win_h);
    }
    menu_present(win_w, win_h);
    /* --shot / --shot-every capturent aussi le menu et le compteur d'images quand ils sont affichés */
    if (g_shot_frame >= 0 && presented == g_shot_frame) {
        save_bmp(g_shot_path, win_w, win_h);
        const char* dm = getenv("PBR_DUMPMEM");   /* PBR_DUMPMEM=préfixe : écrit MEM1 (24 Mo) et MEM2 (64 Mo) du jeu à la capture finale (diagnostic) */
        if (dm) {
            char fn[512]; FILE* f;
            { extern void sched_dump(void); sched_dump(); }
            /* copie préalable en mémoire hôte : une page gardée (copie EFB paresseuse) ferait échouer fwrite, alors qu'un memcpy déclenche la relecture */
            uint8_t* tmp = (uint8_t*)malloc(0x4000000u);
            if (tmp) {
                memcpy(tmp, PPC_MEM(0x80000000u), 0x1800000u);
                snprintf(fn, sizeof fn, "%s_mem1.bin", dm); if ((f = fopen(fn, "wb"))) { fwrite(tmp, 1, 0x1800000u, f); fclose(f); }
                memcpy(tmp, PPC_MEM(0x90000000u), 0x4000000u);
                snprintf(fn, sizeof fn, "%s_mem2.bin", dm); if ((f = fopen(fn, "wb"))) { fwrite(tmp, 1, 0x4000000u, f); fclose(f); }
                free(tmp);
            }
        }
        if (g_exit_after_shot) { fflush(NULL);
#ifdef PBR_PGO_GEN
            { extern void __gcov_dump(void); __gcov_dump(); }   /* profil PGO écrit avant la fin brutale du processus */
#endif
            TerminateProcess(GetCurrentProcess(), 0); } }
    static long long shot_from = -2; if (shot_from == -2) { const char* e = getenv("PBR_SHOTFROM"); shot_from = e ? atoll(e) : -1; }   /* PBR_SHOTFROM=n : pas de série avant l'image n */
    if (g_shot_every > 0 && presented % (unsigned)g_shot_every == 0 && (long long)presented >= shot_from) {   /* --shot-every N dossier : série de captures */
        char p[600]; snprintf(p, sizeof p, "%s\\s%05u.bmp", g_shot_dir, presented);
        save_bmp(p, win_w, win_h);
    }
    {
        extern unsigned long long g_swap_tsc;
        unsigned long long t0 = __builtin_ia32_rdtsc();
        SwapBuffers(hdc);
        g_swap_tsc += __builtin_ia32_rdtsc() - t0;
        /* Mesure réelle de la cadence de SwapBuffers pour la synchronisation verticale 60 Hz :
         * verrouille la cadence VI sur VSync uniquement quand l'écran est ~60 Hz et que SwapBuffers bloque bien ~16,7 ms. */
        static uint64_t prev_swap;
        static int vs_good, vs_logged;
        uint64_t t_after = host_now_us();
        if (platform_vsync_60hz() && prev_swap) {
            uint64_t dt = t_after - prev_swap;
            if (dt >= 14500 && dt <= 19000) {
                if (++vs_good >= 4 && !g_vsync_locked) {
                    g_vsync_locked = 1;
                    if (!vs_logged) { vs_logged = 1; hle_log("[vi] cadence verrouillee sur VSync (%d Hz)\n", g_monitor_hz); }
                }
            } else if (dt < 12000) {
                vs_good = 0;
                if (g_vsync_locked) { g_vsync_locked = 0; hle_log("[vi] VSync non bloquante (dt=%llu us) : retour a l'horloge 60 Hz\n", (unsigned long long)dt); }
            } else {
                vs_good = 0;
            }
        } else {
            vs_good = 0; g_vsync_locked = 0;
        }
        prev_swap = t_after;
    }
}
#endif /* _WIN32 */
