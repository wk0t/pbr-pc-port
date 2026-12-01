/* HLE divers : IPC/IOS (pas de réseau ni de périphériques IOS), configuration système (SC). */
#include "hle.h"
#include <stdlib.h>
#include <string.h>

static int netemu_on(void);
int netemu_ipc_req(uint32_t phys);

/* Tas IPC de la console (haut de MEM2). */
HLE(IPCGetBufferLo) { RET(0x933E0000u); }
HLE(IPCGetBufferHi) { RET(0x93400000u); }

/* Registres matériels IPC (0xCC003000..). Sur la console, écrire la requête dans le registre 0
 * la transmet à IOS ; ici, avec PBR_NET=1, elle est traitée par netemu_ipc_req (réseau émulé).
 * Sans PBR_NET, simple stockage en mémoire guest (aucun périphérique IOS n'existe de toute façon). */
HLE(IPCWriteReg) {
    uint32_t a = 0xCC003000u + 4 * ARG(0);
    uint32_t v = ARG(1);
    if (netemu_on() && ARG(0) == 0 && v) netemu_ipc_req(v);
    { uint32_t be = __builtin_bswap32(v); memcpy(PPC_MEM(a), &be, 4); }
    RET(0);
}
HLE(IPCReadReg) {
    uint32_t a = 0xCC003000u + 4 * ARG(0);
    uint32_t be; memcpy(&be, PPC_MEM(a), 4);
    RET(__builtin_bswap32(be));
}

/* Périphériques IOS : aucun n'existe sur PC, sauf la pile réseau émulée pour le menu Wi-Fi (PBR_NET=1) :
 * /dev/net/* reçoit un fd fictif ; les ioctl (IOS_Ioctlv, signature réelle fd,cmd,inCnt,outCnt,iov dans
 * r3..r7) réussissent et remplissent les tampons de sortie ; les requêtes IPC brutes (__ios_Ipc2, qui
 * écrivent l'adresse physique de la requête dans 0xCC003000) sont traitées par netemu_ipc_req, appel
 * depuis gx_hw_store. */

static void ios_path(const char* what, uint32_t a, uint32_t lr, char* out, int outn) {
    int i = 0;
    if (a >= 0x80000000u && a < 0x94000000u) for (; i < 78 && i < outn - 1; i++) { uint8_t ch = rd8(a + (uint32_t)i); if (ch < 32 || ch > 126) break; out[i] = (char)ch; }
    out[i] = 0;
    hle_log("[ios] %s('%s') lr=%08X\n", what, out, lr);
}
/* Tas IOS fictif pour iosAllocAligned/iosFree (le boot IOS est sauté, aucun tas n'existe).
 * Structure attendue par fn_802A4134 : handle non nul en 0x80536BB0+hid*4, premier bloc
 * libre en 0x80536BBC+hid*0x10 ; bloc libre : [0]=0xBABE0000, [1]=taille, [2]=prev, [3]=next. */
static void netemu_ensure_heap(void) {
    static int done = 0;
    if (done) return; done = 1;
    uint32_t hid = rd32(0x8063DC4Cu);   /* global 'hid' */
    if (hid > 7) hid = 0;
    uint32_t B = 0x93300000u, sz = 0xE0000u;   /* sous le tampon IPC (0x933E0000) */
    wr32(0x80536BB0u + hid * 4, 0x93000000u);
    wr32(0x80536BBCu + hid * 0x10, B);
    wr32(B + 0, 0xBABE0000u); wr32(B + 4, sz); wr32(B + 8, 0); wr32(B + 0xC, 0);
    hle_log("[net] tas IOS fictif hid=%u bloc=%08X taille=%u\n", hid, B, sz);
}
static int netemu_on(void) { static int v = -1; if (v < 0) { v = getenv("PBR_NET") != NULL; if (v) netemu_ensure_heap(); } return v; }
static int is_netdev(const char* s) { return strstr(s, "/dev/net/") != NULL; }
/* Table fd fictif -> chemin du périphérique (fd fictifs à partir de 0x100). */
static char g_netfd[1024][40];
static const char* fd_path(int fd) { if (fd >= 0x100 && fd < 0x100 + 1024) return g_netfd[fd - 0x100]; return ""; }
static int fake_fd(const char* s) { static int n = 0x100; int fd = n++; if (fd < 0x100 + 1024) { strncpy(g_netfd[fd - 0x100], s, 39); g_netfd[fd - 0x100][39] = 0; } hle_log("[ios] fd fictif %d pour '%s'\n", fd, s); return fd; }
HLE(IOS_Open) {
    char s[80] = "";
    if (netemu_on()) { ios_path("Open", ARG(0), c->lr, s, sizeof s); if (is_netdev(s)) { RET((uint32_t)fake_fd(s)); return; } }
    else ios_path("Open", ARG(0), c->lr, s, sizeof s);

    RET((uint32_t)-6);
}
HLE(IOS_OpenAsync) {
    char s[80] = "";
    if (netemu_on()) { ios_path("OpenAsync", ARG(0), c->lr, s, sizeof s); if (is_netdev(s)) { RET((uint32_t)fake_fd(s)); return; } }
    else ios_path("OpenAsync", ARG(0), c->lr, s, sizeof s);

    RET((uint32_t)-6);
}
HLE(IOS_Close) { hle_log("[ios] Close(fd=%d) lr=%08X\n", (int)ARG(0), c->lr); RET(0); }

/* iov : tableau de {base,len} ; les outCnt derniers sont des sorties (adresses guest). */
static void iov_write_out(uint32_t iov, uint32_t inCnt, uint32_t outCnt, uint32_t k, const void* data, uint32_t n) {
    uint32_t e = iov + (inCnt + k) * 8;
    uint32_t a = rd32(e), len = rd32(e + 4);
    if (n > len) n = len;
    if (a >= 0x80000000u && a < 0x94000000u && n) memcpy(PPC_MEM(a), data, n);
}
static void zero_iov_out(uint32_t iov, uint32_t inCnt, uint32_t outCnt) {
    for (uint32_t k = 0; k < outCnt; k++) {
        uint32_t e = iov + (inCnt + k) * 8;
        uint32_t a = rd32(e), n = rd32(e + 4);
        if (a >= 0x80000000u && a < 0x94000000u && n && n < 0x10000) memset(PPC_MEM(a), 0, n);
    }
}
/* ncd/manage cmd 7 : état de la connexion, tampon 0x20 octets. fn_802ED524 renvoie word0 si != 0
 * sinon word1 ; le jeu veut 3..5 ("connecté") pour poursuivre -> word0=0, word1=4. */
static int netemu_ioctlv(int fd, uint32_t cmd, uint32_t inCnt, uint32_t outCnt, uint32_t iov) {
    const char* p = fd_path(fd);
    hle_log("[net] ioctlv %s fd=%d cmd=%u in=%u out=%u iov=%08X\n", p, fd, cmd, inCnt, outCnt, iov);
    if (strstr(p, "/dev/net/ncd/manage") && cmd == 7 && outCnt >= 1) {
        uint32_t st[8] = { 0, 4, 0, 0, 0, 0, 0, 0 };
        iov_write_out(iov, inCnt, outCnt, 0, st, 0x20);
        return 0;
    }
    zero_iov_out(iov, inCnt, outCnt);   /* autres cmd ncd (config 3/5/6...) et autres périphériques : succès, tampons à zéro */
    return 0;
}
HLE(IOS_Ioctlv) {
    if (netemu_on() && (int)ARG(0) >= 0x100) { RET((uint32_t)netemu_ioctlv((int)ARG(0), ARG(1), ARG(2), ARG(3), ARG(4))); return; }
    hle_log("[ios] Ioctlv(fd=%d cmd=%u) lr=%08X\n", (int)ARG(0), ARG(1), c->lr);
    RET((uint32_t)-6);
}
HLE(IOS_Ioctl) {
    hle_log("[ios] Ioctl(fd=%d cmd=%u in=%08X out=%08X) lr=%08X\n", (int)ARG(0), ARG(1), ARG(2), ARG(3), c->lr);
    if (netemu_on() && (int)ARG(0) >= 0x100) RET(0);
    RET((uint32_t)-6);
}
HLE(IOS_IoctlAsync) {
    hle_log("[ios] IoctlAsync(fd=%d cmd=%u) lr=%08X\n", (int)ARG(0), ARG(1), c->lr);
    if (netemu_on() && (int)ARG(0) >= 0x100) { if (ARG(4)) zero_iov_out(ARG(4), ARG(2), ARG(3)); RET(0); }
    RET((uint32_t)-6);
}

/* --- Requêtes IPC brutes (__ios_Ipc2) vers IOS ------------------------------
 * Le SDK écrit l'adresse PHYSIQUE de la requête dans 0xCC003000, dort sur la file
 * req+0x2C, et lit le résultat dans req+4 au réveil. Bloc : +0 cmd (6=ioctl),
 * +4 résultat, +8 fd, +0xC cmd ioctl, +0x10 in(phys), +0x14 len in, +0x18 out(phys),
 * +0x1C len out, +0x2C file d'attente du thread. */
static void ipc_wake(void* p) { sched_wake_key(((uint32_t)(uintptr_t)p) + 0x2C); }
/* Appelé depuis gx_hw_store pour les écritures de registres matériels 0xCC003xxx. */
int netemu_ipc_write(uint32_t a, uint32_t v) {
    if (!netemu_on()) return 0;
    if (a == 0xCC003000u) { netemu_ipc_req(v); return 1; }
    return 0;
}
/* Traite une requête IPC brute. v = adresse du bloc (guest si >= 0x80000000, physique sinon).
 * Bloc : +0 cmd (6=ioctl), +4 résultat, +8 fd, +0xC cmd ioctl, +0x10 in, +0x14 len in,
 * +0x18 out, +0x1C len out, +0x20 rappel (async), +0x24 arg rappel, +0x2C file d'attente. */
int netemu_ipc_req(uint32_t v) {
    uint32_t req = (v >= 0x80000000u) ? v : v + 0x80000000u;
    if (v == 0 || req >= 0x94000000u) return 0;
    uint32_t cmd = rd32(req), fd = rd32(req + 8), icmd = rd32(req + 0xC);
    uint32_t inA = rd32(req + 0x10), inN = rd32(req + 0x14), outA = rd32(req + 0x18), outN = rd32(req + 0x1C);
    hle_log("[net] ipc req=%08X cmd=%u fd=%d(%s) ioctl=%u in=%08X/%u out=%08X/%u\n", req, cmd, fd, fd_path((int)fd), icmd, inA, inN, outA, outN);
    if (outA && outN && outA < 0x14000000u && outN < 0x10000) {
        uint32_t ga = (outA >= 0x80000000u) ? outA : outA + 0x80000000u;
        if (ga < 0x94000000u) memset(PPC_MEM(ga), 0, outN);   /* tampon de sortie remis à zéro */
    }
    wr32(req + 4, 0);   /* résultat : succès */
    return 1;
}
/* Test de connexion Internet de la CWF (fn_802F60C4, adresse 0x802F60C4) : réussi localement
 * sous PBR_NET=1 (les serveurs Nintendo sont fermés ; le jeu en ligne passera par le serveur local). */
HLE(NetConnTest) { RET(netemu_on() ? 0u : (uint32_t)-0x4C); }

/* Allocateur du tas IOS : sans boot IOS, iosAllocAligned échouait (NULL) et __ios_Ipc2 n'était
 * jamais appelé. Sous PBR_NET=1, bump-allocateur dans la zone libre sous le tampon IPC. */
HLE(iosAllocAligned) {
    if (!netemu_on()) { RET(0); return; }
    uint32_t size = ARG(1), align = ARG(2);
    static uint32_t bump = 0;
    if (!bump) bump = 0x93300000u;
    if (align < 0x20) align = 0x20;
    uint32_t p = (bump + align - 1) & ~(align - 1);
    bump = p + ((size + 0x1F) & ~0x1Fu) + 0x20;
    if (bump >= 0x933E0000u) { RET(0); return; }
    RET(p + 0x10);   /* comme fn_802A4134 : rend bloc+0x10 */
}
HLE(iosFree) { RET(0); }

/* __ios_Ipc2(req, async) remplacé : la requête est traitée immédiatement (synchrone) ou
 * complétée peu après (async : réveil de la file req+0x2C et appel du rappel req+0x20). */
static void ipc_complete_async(void* p) {
    uint32_t req = (uint32_t)(uintptr_t)p;
    sched_wake_key(req + 0x2C);
    uint32_t cb = rd32(req + 0x20);
    if (cb) irq_call(cb, rd32(req + 4), rd32(req + 0x24), 0);
}
HLE(__ios_Ipc2) {
    uint32_t req = ARG(0);
    int async = (int)ARG(1);
    if (!req || req < 0x80000000u || req >= 0x94000000u) { RET((uint32_t)-4); return; }
    int done = 0;
    if (netemu_on()) done = netemu_ipc_req(req);
    if (!done) wr32(req + 4, 0);
    if (async) {
        sched_post(host_now_us() + 2000, ipc_complete_async, (void*)(uintptr_t)req);
        RET(0);
    } else {
        RET(rd32(req + 4));
    }
}

/* --- DWC (Wi-Fi) : émulation locale sous PBR_NET=1 -----------------------------
 * Les serveurs Nintendo WFC sont fermés. DWC_LoginAsync (0x80322260) et DWC_UpdateServersAsync
 * (0x803223C4) sont remplacés : succès local, le rappel est appelé peu après avec result=0
 * (fn_80264E14 / fn_80264ED8 font avancer la machine d'état WiFiNetwork). Le matchmaking
 * (ConnectToAnybody/SetupGameServer) reste à brancher sur un transport UDP local. */
typedef struct { uint32_t cb, a, self; } dwc_cb_t;
static void dwc_call_cb(void* p) {
    dwc_cb_t* q = (dwc_cb_t*)p;
    if (q->cb >= 0x80000000u && q->cb < 0x94000000u) irq_call(q->cb, 0, q->a, q->self);   /* cb(result=0, a, self) */
    free(q);
}
static void dwc_sched_cb(uint32_t cb, uint32_t a, uint32_t self) {
    dwc_cb_t* q = (dwc_cb_t*)malloc(sizeof *q);
    if (!q) return;
    q->cb = cb; q->a = a; q->self = self;
    sched_post(host_now_us() + 5000, dwc_call_cb, q);
}
/* s32 DWC_LoginAsync(work, pid, cb, param) : r3=work r4=pid r5=cb r6=param */
HLE(DWC_LoginAsync) {
    if (!netemu_on()) { RET((uint32_t)-1); return; }
    uint32_t cb = ARG(2), param = ARG(3);
    hle_log("[dwc] LoginAsync cb=%08X param=%08X -> succes local\n", cb, param);
    dwc_sched_cb(cb, 1, param);
    RET(0);
}
/* s32 DWC_UpdateServersAsync(a, cb1, self1, cb2, self2, cb3, self3) : r3=a r4=cb1 r5=self1 ... */
HLE(DWC_UpdateServersAsync) {
    if (!netemu_on()) { RET((uint32_t)-1); return; }
    uint32_t cb1 = ARG(1), self1 = ARG(2);
    hle_log("[dwc] UpdateServersAsync cb1=%08X self=%08X -> succes local\n", cb1, self1);
    dwc_sched_cb(cb1, 0, self1);
    RET(0);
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
