/* HLE divers : IPC/IOS (pas de réseau ni de périphériques IOS), configuration système (SC). */
#include "hle.h"

/* Tas IPC de la console (haut de MEM2). */
HLE(IPCGetBufferLo) { RET(0x933E0000u); }
HLE(IPCGetBufferHi) { RET(0x93400000u); }

/* Aucun périphérique IOS n'existe sur PC : toutes les ouvertures échouent (IPC_ENOENT = -6). */
static void ios_path(const char* what, uint32_t a, uint32_t lr) {
    char s[80] = ""; int i = 0;
    if (a >= 0x80000000u && a < 0x94000000u) for (; i < 78; i++) { uint8_t ch = rd8(a + (uint32_t)i); if (ch < 32 || ch > 126) break; s[i] = (char)ch; }
    s[i] = 0;
    hle_log("[ios] %s('%s') lr=%08X\n", what, s, lr);
}
HLE(IOS_Open) { ios_path("Open", ARG(0), c->lr); RET((uint32_t)-6); }
HLE(IOS_OpenAsync) { ios_path("OpenAsync", ARG(0), c->lr); RET((uint32_t)-6); }
HLE(IOS_Close) { RET(0); }
HLE(IOS_Ioctlv) { hle_log("[ios] Ioctlv(fd=%d cmd=%u) lr=%08X\n", (int)ARG(0), ARG(1), c->lr); RET((uint32_t)-6); }
HLE(IOS_IoctlAsync) { hle_log("[ios] IoctlAsync(fd=%d cmd=%u) lr=%08X\n", (int)ARG(0), ARG(1), c->lr); RET((uint32_t)-6); }

/* Audio : voir hle_audio.c (AX du jeu exécuté, DSP et AI émulés). */

/* Bouton Reset / alimentation : jamais pressé (le vrai code interroge le périphérique STM d'IOS à chaque appel). */
HLE(OSGetResetButtonState) { RET(0); }
HLE(OSSetResetCallback) { RET(0); }
HLE(OSSetPowerCallback) { RET(0); }

/* Configuration système (SC) : langue et mode sonore choisis par l'utilisateur (pbr-settings.cfg, menu F1, lanceur ; français et stéréo
 * par défaut), 60 Hz (EuRGB60), format d'image choisi par l'utilisateur. Les fichiers de sauvegarde retiennent la langue de la console qui
 * les a créés : le jeu refuse un fichier créé dans une autre langue (« la langue de votre console Wii doit être en anglais »).
 * SCGetAspectRatio (0 = 4:3, 1 = 16:9) n'est lu qu'une fois, par le constructeur GSvideo (0x8023EFB0) au démarrage :
 * le jeu règle alors lui-même sa projection 16:9 (image anamorphosée dans l'EFB 640x528, comme sur une console Wii
 * réglée en écran large). La présentation étire ensuite l'image en 16:9 (platform_display_rect). */
extern int g_widescreen;
int g_sys_language = 3, g_sys_soundmode = 1;   /* fixés au démarrage (boot.c) */
HLE(SCGetLanguage) { RET((uint32_t)g_sys_language); }
HLE(SCGetEuRgb60Mode) { RET(1); }
HLE(SCGetAspectRatio) { RET(g_widescreen ? 1u : 0u); }
HLE(SCGetProgressiveMode) { RET(0); }
/* Mode sonore de la console : 0 mono, 1 stéréo, 2 surround. Stéréo (en mono, NW4R envoie tout sur le seul canal gauche). */
HLE(SCGetSoundMode) { RET((uint32_t)g_sys_soundmode); }
