/* Menu en jeu (F1 ou Retour+Démarrer) et réglages persistants (pbr-settings.cfg). */
#ifndef PBR_MENU_H
#define PBR_MENU_H

typedef struct {
    int scale, aniso, fullscreen, limit60, volume, mute, show_fps, reverb, widescreen, upscale, sharp, language, soundmode;
    long long clock;
    int vsync, aspect, oscursor, priority, bgpause, bright, contrast, satur, gamma, pixfilter, aa;
    /* Ajouts v1.4 : MSAA matériel, cadence d'affichage > 60 i/s + flux optique, SSAO, tone mapping, vibrance, CRT, vibrations. */
    int msaa, fpscap, framegen, ssao, tonemap, vibrance, crt, rumble;
} Settings;
/* upscale : 0 bilinéaire, 1 AMD FSR 1, 2 NVIDIA NIS, 3 AMD CAS, 4 Qualcomm SGSR, 5 Temporal TSR ; sharp : 0 (max)..4.
 * aa : 0 off, 1 FXAA, 2 FXAA fort, 3 SMAA ; msaa : 0 off, 2, 4, 8 (multisampling matériel EFB).
 * fpscap : 60 (défaut), 90, 120, 144, 165, 240, 0 (Auto écran), -1 (Illimité).
 * framegen : 0 off, 1 Flux optique standard, 2 Flux optique haute qualité (génération d'images > 60 i/s à logique 60 Hz).
 * show_fps : 0 off, 1 compact, 2 télémétrie complète ; ssao : 0 off, 1 subtil, 2 moyen ; tonemap : 0 off, 1 ACES, 2 Reinhard, 3 Pokétopia.
 * vibrance : 0..200 (100 neutre) ; crt : 0 off, 1 scanlines, 2 CRT ; rumble : 0/1 (vibrations XInput). */
extern Settings g_set;
extern volatile int g_paused;    /* 1 quand le menu est ouvert : la boucle VI ne délivre plus de retraces au jeu */
extern volatile int g_bg_paused; /* 1 quand la fenêtre est à l'arrière-plan et que bgpause est actif */
extern volatile int g_menu_open;
extern int g_widescreen;     /* 1 = 16:9 (fixé au démarrage par pbr-settings.cfg ou --wide) */
extern int g_sys_language;   /* langue Wii (SCGetLanguage) : 1 EN, 2 DE, 3 FR, 4 ES, 5 IT, 6 NL */
extern int g_sys_soundmode;  /* mode sonore Wii (SCGetSoundMode) : 0 mono, 1 stéréo, 2 surround */
extern volatile int g_fastfwd; /* 1 = avance rapide 2x (touche F2) */

void settings_load(void);
void settings_save(void);
void settings_apply_startup(void);
void menu_toggle(void);
void menu_present(int w, int h);
int menu_wants_redraw(void);

#endif
