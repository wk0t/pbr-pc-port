/* Effets auxiliaires AX (réverbération du jeu) exécutés par un fil hôte dédié.
 *
 * Le callback d'effet du jeu (AXFXReverbHiExpCallback, code recompilé) traite les tampons auxiliaires sur place, une fois par trame AX
 * (3 ms). Exécuté sur le fil CPU, il coûtait ~13 % d'images par seconde en combat. Un crochet d'entrée (recomp/hle.txt : entry-hook) appelle
 * aux_offload : au lieu d'exécuter le corps, il copie le contexte du processeur et met le travail en file ; ce fil rappelle alors la fonction
 * d'origine (le crochet renvoie 0 sur ce fil) avec une pile guest privée. Les tampons auxiliaires forment un anneau de 3 entrées (DSP écrit,
 * CPU traite, DSP lit) : le fil CPU n'attend que si le travail n'est pas fini quand le mélangeur relit la sortie (aux_wait, appelé par
 * ax_mixer.c). En mode déterministe (--det) ou avec PBR_AUXASYNC=0, le callback s'exécute sur place comme avant. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

extern int g_det;
void fn_802928E4(ppc_ctx* c);   /* AXFXReverbHiExpCallback (code recompilé) */

#define WSTACK_TOP 0x93FF0000u   /* pile guest privée du fil d'effets : MEM2 au-delà de l'arène du jeu (90002000..933E0000) */
#define QN 8

typedef struct { ppc_ctx regs; uint32_t chan[3], ctx; } AuxJob;
static AuxJob jobs[QN];
static volatile LONG submitted, completed;
static HANDLE worker, ev_job;
static __thread int in_worker;
static unsigned long long n_async, n_sync, n_wait;

static DWORD WINAPI aux_main(LPVOID p) {
    (void)p;
    in_worker = 1;
    for (;;) {
        WaitForSingleObject(ev_job, INFINITE);
        while (completed != submitted) {
            AuxJob* j = &jobs[(unsigned)completed % QN];
            ppc_ctx* w = &j->regs;
            w->r[1] = WSTACK_TOP - 0x40;
            wr32(WSTACK_TOP - 0x20, j->chan[0]); wr32(WSTACK_TOP - 0x1C, j->chan[1]); wr32(WSTACK_TOP - 0x18, j->chan[2]);
            w->r[3] = WSTACK_TOP - 0x20; w->r[4] = j->ctx;
            fn_802928E4(w);
            MemoryBarrier();
            InterlockedIncrement(&completed);
        }
    }
    return 0;
}

int aux_offload(ppc_ctx* c) {
    static int mode = -1;
    if (in_worker) return 0;
    if (mode < 0) { const char* e = getenv("PBR_AUXASYNC"); mode = e ? atoi(e) != 0 : !g_det; }   /* PBR_AUXASYNC=1 force le fil meme en mode deterministe (essais d'equivalence) */
    if (!mode) return 0;
    if (!worker) {
        ev_job = CreateEventA(NULL, FALSE, FALSE, NULL);
        worker = CreateThread(NULL, 0, aux_main, NULL, 0, NULL);
        if (worker) SetThreadPriority(worker, THREAD_PRIORITY_ABOVE_NORMAL);
        else { mode = 0; return 0; }
        hle_log("[ax] effets auxiliaires (reverberation) executes par un fil dedie\n");
    }
    LONG sub = submitted;
    if (sub - completed >= QN) { n_sync++; return 0; }   /* file pleine : exécution sur place */
    AuxJob* j = &jobs[(unsigned)sub % QN];
    memcpy(&j->regs, c, sizeof *c);
    j->chan[0] = rd32(c->r[3]); j->chan[1] = rd32(c->r[3] + 4); j->chan[2] = rd32(c->r[3] + 8); j->ctx = c->r[4];
    MemoryBarrier();
    InterlockedIncrement(&submitted);
    SetEvent(ev_job);
    n_async++;
    return 1;
}

/* Attend la fin des traitements en cours (avant de relire les sorties auxiliaires). */
void aux_wait(void) {
    if (completed == submitted) return;
    n_wait++;
    DWORD t0 = GetTickCount();
    while (completed != submitted && GetTickCount() - t0 < 50) SwitchToThread();
}

void aux_stats(unsigned long long* a, unsigned long long* s, unsigned long long* w) { *a = n_async; *s = n_sync; *w = n_wait; }
