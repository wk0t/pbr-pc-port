/* HLE divers : IPC/IOS (pas de réseau ni de périphériques IOS), configuration système (SC). */
#include "hle.h"
#include <stdlib.h>
#include <string.h>

/* Tas IPC de la console (haut de MEM2). */
HLE(IPCGetBufferLo) { RET(0x933E0000u); }
HLE(IPCGetBufferHi) { RET(0x93400000u); }

/* Périphériques IOS : aucun n'existe sur PC, sauf la pile réseau émulée pour le menu Wi-Fi (PBR_NET=1) :
 * /dev/net/* reçoit un fd fictif ; les ioctl sont journalisés (cmd, tampons) et réussissent (retour 0,
 * tampons de sortie remis à zéro) — à affiner d'après la trace pour faire progresser le menu Wi-Fi. */
static void ios_path(const char* what, uint32_t a, uint32_t lr, char* out, int outn) {
    int i = 0;
    if (a >= 0x80000000u && a < 0x94000000u) for (; i < 78 && i < outn - 1; i++) { uint8_t ch = rd8(a + (uint32_t)i); if (ch < 32 || ch > 126) break; out[i] = (char)ch; }
    out[i] = 0;
    hle_log("[ios] %s('%s') lr=%08X\n", what, out, lr);
}
static int netemu_on(void) { static int v = -1; if (v < 0) v = getenv("PBR_NET") != NULL; return v; }
static int is_netdev(const char* s) { return strstr(s, "/dev/net/") != NULL; }
static int fake_fd(const char* s) { static int n = 0x100; int fd = n++; hle_log("[ios] fd fictif %d pour '%s'\n", fd, s); return fd; }
HLE(IOS_Open) {
    char s[80] = "";
    if (netemu_on()) { ios_path("Open", ARG(0), c->lr, s, sizeof s); if (is_netdev(s)) RET((uint32_t)fake_fd(s)); }
    else ios_path("Open", ARG(0), c->lr, s, sizeof s);
    RET((uint32_t)-6);
}
HLE(IOS_OpenAsync) {
    char s[80] = "";
    if (netemu_on()) { ios_path("OpenAsync", ARG(0), c->lr, s, sizeof s); if (is_netdev(s)) RET((uint32_t)fake_fd(s)); }
    else ios_path("OpenAsync", ARG(0), c->lr, s, sizeof s);
    RET((uint32_t)-6);
}
HLE(IOS_Close) { RET(0); }
static void zero_iov_out(uint32_t iov, uint32_t cnt) {
    for (uint32_t k = 0; k < cnt; k++) {
        uint32_t a = rd32(iov + k * 8), n = rd32(iov + k * 8 + 4);
        if (!(a & 1) && a >= 0x80000000u && a < 0x94000000u && n && n < 0x10000) for (uint32_t j = 0; j < n; j++) wr8(a + j, 0);
    }
}
HLE(IOS_Ioctlv) {
    hle_log("[ios] Ioctlv(fd=%d cmd=%u iov=%08X cnt=%u) lr=%08X\n", (int)ARG(0), ARG(1), ARG(2), ARG(3), c->lr);
    if (netemu_on() && (int)ARG(0) >= 0x100) { zero_iov_out(ARG(2), ARG(3)); RET(0); }
    RET((uint32_t)-6);
}
HLE(IOS_Ioctl) {
    hle_log("[ios] Ioctl(fd=%d cmd=%u in=%08X out=%08X) lr=%08X\n", (int)ARG(0), ARG(1), ARG(2), ARG(3), c->lr);
    if (netemu_on() && (int)ARG(0) >= 0x100) RET(0);
    RET((uint32_t)-6);
}
HLE(IOS_IoctlAsync) {
    hle_log("[ios] IoctlAsync(fd=%d cmd=%u iov=%08X cnt=%u) lr=%08X\n", (int)ARG(0), ARG(1), ARG(2), ARG(3), c->lr);
    if (netemu_on() && (int)ARG(0) >= 0x100) { zero_iov_out(ARG(2), ARG(3)); RET(0); }
    RET((uint32_t)-6);
}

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
