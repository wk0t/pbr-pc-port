/* Réglages et menu en jeu (menu.c). */
#ifndef PBR_MENU_H
#define PBR_MENU_H
typedef struct { int scale, aniso, fullscreen, limit60, volume, mute, show_fps, reverb, widescreen, upscale, sharp, language, soundmode; long long clock; int vsync, aspect, oscursor, priority, bgpause, bright, contrast, satur, gamma, pixfilter, aa; } Settings;   /* bright..gamma : pourcentages (100 = neutre) ; pixfilter : 1 = mise à l'échelle nette ; aa : 0 off, 1 FXAA, 2 FXAA fort (post-traitement) */
/* upscale : 0 bilinéaire, 1 AMD FSR 1, 2 NVIDIA NIS ; sharp : netteté 0 (maximale) à 4 (voir gx_render.c).
 * Console Wii (lus par le jeu au démarrage, comme sur la console) : language = valeur SCGetLanguage (1 anglais, 2 allemand, 3 français,
 * 4 espagnol, 5 italien, 6 néerlandais) ; soundmode = SCGetSoundMode (0 mono, 1 stéréo, 2 surround) ;
 * vsync : synchronisation verticale ; aspect : 0 format conservé, 1 étiré à la fenêtre, 2 pixels entiers ; oscursor : curseur Windows visible
 * en plus de la Poké Ball ; priority : priorité haute du processus ; bgpause : pause quand la fenêtre perd le focus.
 * clock = 0 : horloge du PC, sinon date et heure de départ de la console AAAAMMJJHHMM (l'horloge avance ensuite normalement). */
extern Settings g_set;
extern int g_widescreen;   /* format actif (fixé au démarrage : le jeu ne lit SCGetAspectRatio qu'une fois) ; g_set.widescreen = préférence enregistrée */
extern int g_paused, g_menu_open;
extern int g_sys_language, g_sys_soundmode;
extern volatile int g_bg_paused;   /* fenêtre inactive et réglage « pause hors de la fenêtre » */   /* valeurs actives de la console (fixées au démarrage) */
void settings_load(void);            /* pbr-settings.cfg (répertoire courant) */
void settings_save(void);
void settings_apply_startup(void);   /* applique cadence, volume et muet ; résolution/anisotropie/plein écran passent par boot.c */
void menu_present(int w, int h);     /* à chaque présentation, après l'image du jeu */
void menu_toggle(void);
int menu_wants_redraw(void);
#endif
