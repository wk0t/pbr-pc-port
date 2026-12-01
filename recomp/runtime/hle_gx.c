/* HLE du GPU (GX). Étape transitoire : état « GPU au repos » en attendant l'interpréteur de FIFO. */
#include <windows.h>
#include <math.h>
#include "hle.h"

uint32_t vi_retrace_count(void);

/* GXGetGPStatus(overhi*, underlow*, readIdle*, cmdIdle*, brkpt*)
 * Le jeu (GSvideo, GSrender) interroge ce statut dans des boucles d'attente active qui attendent la prochaine image. Ici le GPU est toujours
 * au repos : quand le jeu a déjà appelé ce statut des centaines de fois pendant le même retrace, il ne fait qu'attendre ; l'hôte dort 1 ms
 * (au lieu de brûler un cœur à 100 %). Seuil élevé : une boucle légitime (quelques dizaines d'appels par image) n'est jamais ralentie. */
unsigned g_gpstatus_sleeps;
unsigned long long g_spin_tsc;   /* cycles passés endormis dans les boucles d'attente du jeu */
extern int g_det; void sched_service_now(ppc_ctx* c); void sched_idle_wait_ms(unsigned ms);
HLE(GXGetGPStatus) {
    static int spin_fix = -1; if (spin_fix < 0) spin_fix = getenv("PBR_NOSPINFIX") == NULL;   /* PBR_NOSPINFIX=1 : ancien comportement (comparaison) */
    /* Appels avant mise en attente (PBR_SPINN pour les essais). 100 a été essayé : moins de CPU en menu (0,64 contre 0,83 cœur) mais des boucles
     * légitimes (chargements, titre) étaient freinées jusqu'à 9 i/s ; on garde 600. */
    static int spin_n = -1; if (spin_n < 0) { const char* e = getenv("PBR_SPINN"); spin_n = e ? atoi(e) : 600; }
    uint32_t p[5] = { ARG(0), ARG(1), ARG(2), ARG(3), ARG(4) };
    static const uint8_t v[5] = { 0, 0, 1, 1, 0 };
    for (int i = 0; i < 5; i++) if (p[i]) wr8(p[i], v[i]);
    static uint32_t last_vi, calls;
    uint32_t vi = vi_retrace_count();
    if (vi != last_vi) { last_vi = vi; calls = 0; }
    else if (++calls >= (uint32_t)(spin_fix ? spin_n : 600) && sched_in_thread() && !PBR_ENVF("PBR_NOSPINSLEEP")) {
        calls = 0; g_gpstatus_sleeps++; extern unsigned long long g_spin_tsc; unsigned long long t0 = __builtin_ia32_rdtsc();
        if (g_det || !spin_fix) Sleep(1); else sched_idle_wait_ms(1);   /* réveillé dès qu'une interruption ou un événement arrive */
        g_spin_tsc += __builtin_ia32_rdtsc() - t0;
    }
    if (!g_det && spin_fix) sched_service_now(c);   /* interruptions dues livrées dans la boucle d'attente (hors --det : déterminisme inchangé) */
}

/* Racine carrée du SDK (fdlibm, boucle bit à bit) : l'arrondi IEEE exact de sqrt() donne le même résultat. */
HLE(__ieee754_sqrt) { F(1) = sqrt(F(1)); }
