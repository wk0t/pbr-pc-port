/* Audio : bibliothèque AX du jeu exécutée telle quelle ; seuls le DSP et l'AI (matériel) sont remplacés.
 *  - AI : DMA de sortie remplacé par une minuterie de trame (3 ms = 96 échantillons à 32 kHz) qui appelle le callback AI du jeu.
 *  - DSP : « tâche » AX émulée côté hôte : à la réception de l'adresse de la liste de commandes, les blocs de paramètres de
 *    voix (PB, 0x140 octets, tableau en mémoire principale) sont lus et mélangés en logiciel (voir ax_mixer.c). */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

void ax_mixer_frame(ppc_ctx* c, uint32_t pb_base, uint32_t list);   /* ax_mixer.c : un bloc de 96 échantillons */
unsigned ax_ticks;
extern unsigned ax_mix_frames;
extern uint32_t ax_last_pb, ax_last_r13;
unsigned ax_fill_frames;   /* trames de rattrapage melangees faute d'appel du DSP par le jeu pendant un tick AI */

/* ---- AI ---- */
static uint32_t ai_cb;
static int ai_running;
static uint64_t ai_due;
#define AI_FRAME_US 3000
static void ai_tick(void* p) {
    (void)p;
    ax_ticks++;
    {   /* Le DSP reel travaille de facon autonome au rythme de l'AI : si le jeu n'a lance aucune trame depuis le tick precedent (fil CPU retenu), le melange continue sur le dernier tableau de voix, sinon la sortie manque d'echantillons (claquements). */
        static unsigned mix_at_prev;
        if (ax_ticks > 100 && ax_last_pb && ax_mix_frames == mix_at_prev && !PBR_ENVF("PBR_NOAXFILL")) {
            static ppc_ctx fill_ctx; fill_ctx.r[13] = ax_last_r13;
            ax_mixer_frame(&fill_ctx, ax_last_pb, 0); ax_fill_frames++;
            ax_mix_frames--;   /* ne compte pas comme trame du jeu */
        }
        mix_at_prev = ax_mix_frames;
    }
    if (ax_ticks <= 3) hle_log("[ai] tick %u cb=%08X\n", ax_ticks, ai_cb);
    if (ai_cb) irq_call(ai_cb, 0, 0, 0);
    ai_due += AI_FRAME_US;
    uint64_t now = host_now_us();
    if (ai_due + 100000 < now) ai_due = now;       /* rattrapage borné */
    sched_post(ai_due, ai_tick, NULL);
}
HLE(AIRegisterDMACallback) { uint32_t old = ai_cb; ai_cb = ARG(0); RET(old); }
HLE(AIInitDMA) { (void)c; }
HLE(AIStartDMA) {
    (void)c;
    if (ai_running) return;
    ai_running = 1; ai_due = host_now_us() + AI_FRAME_US;
    sched_post(ai_due, ai_tick, NULL);
}
HLE(AIGetDMABytesLeft) { RET(0); }

/* ---- DSP (fonctions sans nom dans symbols.txt, remplacées par adresse : voir hle.txt) ---- */
static uint32_t dsp_task;
static int resume_pending;
static void dsp_resume(void* p) {
    (void)p; resume_pending = 0;
    if (dsp_task) {
        static int n; if (n++ < 6) hle_log("[dsp] reprise : tache %08X cb=%08X\n", dsp_task, rd32(dsp_task + 0x2C));
        irq_call(rd32(dsp_task + 0x2C), dsp_task, 0, 0);
    }
}
/* Le DSP « rend la main » : callback de reprise du jeu (il lance la trame suivante si l'AI l'a déjà demandée). */
static void dsp_post_resume(uint64_t delay_us) { if (resume_pending) return; resume_pending = 1; sched_post(host_now_us() + delay_us, dsp_resume, NULL); }
HLE(DSPCheckInit) { RET(1); }
HLE(DSPInit) { (void)c; }
/* DSPAddTask(DSPTask*) : le DSP démarre la tâche (callback d'initialisation) puis la reprend (callback de reprise). */
HLE(DSPAddTask) {
    uint32_t t = ARG(0);
    dsp_task = t;
    wr32(t + 0, 1);
    irq_call(rd32(t + 0x28), t, 0, 0);
    dsp_post_resume(1000);
    RET(1);
}
HLE(DSPAssertTask) { dsp_post_resume(200); RET(1); }
HLE(DSPCheckMailToDSP) { RET(0); }
/* DSPSendMailToDSP(mail) : 0xBABE0080 annonce une trame, la suivante est l'adresse de la liste de commandes. */
HLE(DSPSendMailToDSP) {
    static int expect_cl, nmail;
    uint32_t mail = ARG(0);
    if (nmail++ < 12) hle_log("[dsp] mail %08X (attend CL=%d)\n", mail, expect_cl);
    if (!expect_cl) { if ((mail & 0xFFFF0000u) == 0xBABE0000u) expect_cl = 1; return; }
    expect_cl = 0;
    ax_mixer_frame(c, rd32(c->r[13] - 0x53E8u), mail);
    dsp_post_resume(200);
}

/* AXSetMaxDspCycles(cycles) : NW4R l'appelle avec 0 ; le test de la bibliothèque (« limite <= cycles utilisés » -> voix abandonnée)
 * abandonnerait alors toute voix. L'horloge du bus lue par l'initialisation d'AX valant 0 (voir hle_sys.c), la limite par défaut
 * n'est pas calculée : on la fixe au budget d'une trame du DSP (96 échantillons x 3797 cycles). */
HLE(AXSetMaxDspCycles) { wr32(c->r[13] - 0x53D0u, ARG(0) ? ARG(0) : 364317u); }

