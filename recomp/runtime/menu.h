/* Menu en jeu (F1 ou Retour+Démarrer) et réglages persistants (pbr-settings.cfg). */
#ifndef PBR_MENU_H
#define PBR_MENU_H

typedef struct {
    int scale, aniso, fullscreen, limit60, volume, mute, show_fps, reverb, widescreen, upscale, sharp, language, soundmode;
    long long clock;
    int vsync, aspect, oscursor, priority, bgpause, bright, contrast, satur, gamma, pixfilter, aa;
    /* Ajouts v1.4 : MSAA matériel, cadence d'affichage > 60 i/s + flux optique, SSAO, tone mapping, vibrance, CRT, vibrations. */
    int msaa, fpscap, framegen, ssao, tonemap, vibrance, crt, rumble;
    /* Ajouts v1.5 : overscan, filtrage/LOD textures, bloom, débandement, daltonisme, vignette, grain,
     * moniteur, capture curseur, position HUD, vitesse F2, muet arrière-plan, faible latence,
     * tampon/largeur stéréo/limiteur audio, sensibilité/zone morte/intensité vibrations/inversion Y. */
    int overscan, texfilter, lodbias, bloom, deband, colorblind, vignette, grain;
    int monitor, clipcursor, hud_pos, ffspeed, bgmute, lowlat;
    int audiobuf, stereowidth, limiter;
    int ptrsens, deadzone, rumble_str, invy;
} Settings;
/* upscale : 0 bilinéaire, 1 AMD FSR 1, 2 NVIDIA NIS, 3 AMD CAS, 4 Qualcomm SGSR, 5 Temporal TSR, 6 Lanczos-3 ; sharp : 0 (max)..4.
 * aa : 0 off, 1 FXAA, 2 FXAA fort, 3 SMAA ; msaa : 0 off, 2, 4, 8 (multisampling matériel EFB).
 * aspect : 0 conservé, 1 étiré, 2 pixels entiers, 3 ultrawide 21:9, 4 4:3 forcé.
 * fpscap : 60 (défaut), 90, 120, 144, 165, 240, 0 (Auto écran), -1 (Illimité).
 * framegen : 0 off, 1 Flux optique standard, 2 Flux optique haute qualité (génération d'images > 60 i/s à logique 60 Hz).
 * show_fps : 0 off, 1 compact, 2 télémétrie complète + graphe temps d'image ; hud_pos : 0 HG, 1 HD, 2 BG, 3 BD.
 * ssao : 0 off, 1 subtil, 2 moyen ; bloom : 0 off, 1 subtil, 2 moyen ; tonemap : 0 off, 1 ACES, 2 Reinhard, 3 Pokétopia.
 * vibrance : 0..200 (100 neutre) ; crt : 0 off, 1 scanlines, 2 CRT ; colorblind : 0 off, 1 protan, 2 deutan, 3 tritan.
 * texfilter : 0 jeu, 1 linéaire forcé, 2 plus proche ; lodbias : -8..+8 (en quarts de LOD) ; overscan : 0..8 %.
 * ffspeed : 2, 3, 4, 0 (illimité) ; audiobuf : 0 standard (90 ms), 1 court (45 ms), 2 sûr (140 ms). */
extern Settings g_set;
extern volatile int g_paused;     /* 1 quand le menu est ouvert : la boucle VI ne délivre plus de retraces au jeu */
extern volatile int g_bg_paused;  /* 1 quand la fenêtre est à l'arrière-plan et que bgpause est actif */
extern volatile int g_bg_muted;   /* 1 quand la fenêtre est à l'arrière-plan et que bgmute est actif */
extern volatile int g_menu_open;
extern int g_widescreen;     /* 1 = 16:9 (fixé au démarrage par pbr-settings.cfg ou --wide) */
extern int g_sys_language;   /* langue Wii (SCGetLanguage) : 1 EN, 2 DE, 3 FR, 4 ES, 5 IT, 6 NL */
extern int g_sys_soundmode;  /* mode sonore Wii (SCGetSoundMode) : 0 mono, 1 stéréo, 2 surround */
extern volatile int g_fastfwd; /* 1 = avance rapide (touche F2, multiplicateur g_set.ffspeed) */

void settings_load(void);
void settings_save(void);
void settings_apply_startup(void);
void menu_toggle(void);
void menu_toast(const char* msg);
void menu_present(int w, int h);
int menu_wants_redraw(void);

#endif
