/* Mélangeur AX logiciel : remplace le DSP. À chaque trame de 3 ms (96 échantillons à 32 kHz), les blocs de paramètres de voix (PB,
 * 0x140 octets, tableau en mémoire principale tenu à jour par la bibliothèque AX du jeu) sont lus, les voix actives décodées
 * (ADPCM DSP, PCM16, PCM8), rééchantillonnées, mises à l'échelle et additionnées sur les bus principaux gauche/droite.
 * Les champs « possédés par le DSP » (adresse courante, état ADPCM, enveloppe de volume, interpolateur, drapeau de marche) sont
 * mis à jour dans le PB, comme le ferait le DSP, pour que la bibliothèque et NW4R les relisent.
 *
 * Disposition du PB (déduite de __AXServiceVPB, qui copie les champs selon les bits de synchronisation, et vérifiée sur les données
 * de Title.brstm : 32 kHz, 2 voies, ADPCM) :
 *   0x08 type SRC, 0x0A jeu de coefficients, 0x0C contrôle du mélangeur (32 bits ; bit 0 = bus gauche, bit 1 = bus droit, vérifié
 *   en mode mono : 3 avec volumes 0x4000 ; en stéréo : 1 et 2 avec 0x8000), 0x10 en marche, 0x12 flux
 *   0x14 mélangeur : gauche, delta gauche, droite, delta droite (rampes par échantillon), puis bus auxiliaires (non rendus ici)
 *   0x40 mises à jour différées (5 mots) ; 0x6A volume d'enveloppe (courant), 0x6C son delta signé (par échantillon)
 *   0x6E drapeau de boucle, 0x70 format (0 ADPCM, 10 PCM16, 25 PCM8), 0x72 adresse de boucle, 0x76 adresse de fin, 0x7A adresse courante
 *   0x7E coefficients ADPCM (16 x s16), 0x9E gain, 0xA0 pred_scale, 0xA2 yn1, 0xA4 yn2
 *   0xA6 rapport SRC (16.16 : 0xA6 haut, 0xA8 bas), 0xAA fraction, 0xAC..0xB2 derniers échantillons
 *   0xB4 pred_scale de boucle, 0xB6 yn1 de boucle, 0xB8 yn2 de boucle
 * Adresses : ADPCM en demi-octets, PCM16 en échantillons de 16 bits, PCM8 en octets, relatives à 0x80000000.
 * La liste de commandes du DSP (adresse reçue par courrier) est analysée : PROCESS (voix -> bus principal et bus auxiliaires A/B/C), MIX_AUX
 * (dépôt de l'entrée auxiliaire en mémoire pour le callback d'effet exécuté par le CPU, p. ex. la réverbération AXFX du jeu, puis retour de
 * la sortie traitée avec le volume de retour), OUTPUT (volume maître). Le canal surround n'est pas rendu (sortie stéréo).
 * Non rendus : filtres passe-bas/biquad, retard ITD, haut-parleur de la télécommande, compresseur du DSP, mises à jour différées (PBUpdates). */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

void audio_out_push(const int16_t* stereo, int frames);   /* audio_out.c */

#define PB_SIZE 0x140u
#define NUM_VOICES 96
#define FRAME_SAMPLES 96

static inline __attribute__((always_inline)) int s16(uint32_t v) { return (int)(int16_t)(v & 0xFFFFu); }

static int32_t auxbuf[3][2][FRAME_SAMPLES];   /* bus auxiliaires A, B, C : gauche, droite (le canal surround n'est pas entendu en sortie stereo) */

static void mix_voice(uint32_t pb, int32_t* mixl, int32_t* mixr) {
    uint32_t ctrl = rd32(pb + 0x0C);
    uint32_t src_type = rd16(pb + 0x08);
    uint32_t ratio = (rd16(pb + 0xA6) << 16) | rd16(pb + 0xA8);
    if (src_type == 0 && ratio == 0) ratio = 0x10000u;
    uint32_t frac = rd16(pb + 0xAA);
    int s0 = s16(rd16(pb + 0xAC)), s1 = s16(rd16(pb + 0xAE));
    int ve = (int)rd16(pb + 0x6A), ved = s16(rd16(pb + 0x6C));
    int vl = (int)rd16(pb + 0x14), vld = s16(rd16(pb + 0x16)), vr = (int)rd16(pb + 0x18), vrd = s16(rd16(pb + 0x1A));
    int vs = (ctrl & 4u) ? (int)rd16(pb + 0x34) : 0, vsd = (ctrl & 4u) ? s16(rd16(pb + 0x36)) : 0;
    /* Champs de décodage hissés en registres locaux pour toute la trame (96 échantillons) : évite ~1 300 accès mémoire big-endian par voix. */
    uint32_t fmt = rd16(pb + 0x70), loop = rd16(pb + 0x6E);
    uint32_t cur = rd32(pb + 0x7A), end = rd32(pb + 0x76), lp = rd32(pb + 0x72);
    uint32_t ps = rd16(pb + 0xA0), lp_ps = rd16(pb + 0xB4);
    int yn1 = s16(rd16(pb + 0xA2)), yn2 = s16(rd16(pb + 0xA4));
    int lp_yn1 = s16(rd16(pb + 0xB6)), lp_yn2 = s16(rd16(pb + 0xB8));
    int coef[16];
    if (fmt == 0) {
        const uint8_t* cp = PPC_MEM(pb + 0x7E);
        for (int i = 0; i < 16; i++) { uint16_t u; memcpy(&u, cp + 2 * i, 2); coef[i] = (int)(int16_t)__builtin_bswap16(u); }
    }
    const uint8_t* mem0 = PPC_MEM(0x80000000u);
    int active = 1, stopped = 0;
    /* envois auxiliaires : A 0x1C..0x22, B 0x24..0x2A, C 0x2C..0x32 (volume gauche, delta, volume droit, delta) ; bits de controle 16+5k (L), 17+5k (R) */
    int av[3][2], ad[3][2], aon[3][2], any_aux = 0;
    for (int k = 0; k < 3; k++) {
        aon[k][0] = (int)((ctrl >> (16 + 5 * k)) & 1u); aon[k][1] = (int)((ctrl >> (17 + 5 * k)) & 1u);
        if (aon[k][0] | aon[k][1]) {
            any_aux = 1;
            av[k][0] = (int)rd16(pb + 0x1C + 8 * (uint32_t)k); ad[k][0] = s16(rd16(pb + 0x1E + 8 * (uint32_t)k));
            av[k][1] = (int)rd16(pb + 0x20 + 8 * (uint32_t)k); ad[k][1] = s16(rd16(pb + 0x22 + 8 * (uint32_t)k));
        } else {
            av[k][0] = av[k][1] = ad[k][0] = ad[k][1] = 0;
        }
    }
    for (int n = 0; n < FRAME_SAMPLES; n++) {
        /* rééchantillonnage linéaire : ratio 16.16 = échantillons source consommés par échantillon de sortie */
        int out = s0 + (int)(((int64_t)(s1 - s0) * (int64_t)(frac & 0xFFFFu)) >> 16);
        frac += ratio;
        while (frac >= 0x10000u) {
            frac -= 0x10000u;
            s0 = s1;
            if (active) {
                int smp = 0;
                if (__builtin_expect(fmt == 0, 1)) {
                    if ((cur & 15u) < 2u) {
                        ps = mem0[(cur & ~15u) >> 1];
                        cur = (cur & ~15u) + 2u;
                    }
                    uint32_t byte = mem0[cur >> 1];
                    int nib = (cur & 1u) ? (int)(byte & 15u) : (int)(byte >> 4);
                    if (nib >= 8) nib -= 16;
                    int idx = (int)((ps >> 4) & 7u), scale = 1 << (ps & 15u);
                    int v = ((nib * scale) << 11) + 0x400 + coef[idx * 2] * yn1 + coef[idx * 2 + 1] * yn2;
                    v >>= 11;
                    if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
                    smp = v;
                    yn2 = yn1; yn1 = v;
                    if (cur >= end) {
                        /* Sur le vrai DSP AX Wii, l'adresse courante rebascule TOUJOURS sur lp (ZeroBuffer pour NW4R)
                         * à la fin d'une voix non bouclée : AxVoice::IsPlayFinished() détecte la fin uniquement en
                         * vérifiant que cur se trouve dans ZeroBuffer. Sans cela, les phrases du commentateur restaient
                         * bloquées sur le 1er segment et bloquaient toute la file des commentaires de combat. */
                        ps = lp_ps; yn1 = lp_yn1; yn2 = lp_yn2; cur = lp;
                        if (!loop) { active = 0; stopped = 1; }
                    } else cur++;
                } else if (fmt == 10) {
                    uint16_t u; memcpy(&u, mem0 + cur * 2u, 2);
                    smp = (int)(int16_t)__builtin_bswap16(u);
                    if (cur >= end) { cur = lp; if (!loop) { active = 0; stopped = 1; } }
                    else cur++;
                } else if (fmt == 25) {
                    smp = (int)(int8_t)mem0[cur] * 256;
                    if (cur >= end) { cur = lp; if (!loop) { active = 0; stopped = 1; } }
                    else cur++;
                } else {
                    active = 0; stopped = 1; smp = 0;
                }
                s1 = smp;
            } else s1 = 0;
        }
        int o = (out * ve) >> 15;
        if (ctrl & 1u) mixl[n] += (o * vl) >> 15;
        if (ctrl & 2u) mixr[n] += (o * vr) >> 15;
        if (ctrl & 4u) {
            int ms = (int)(((int64_t)((o * vs) >> 15) * 23170) >> 15);
            mixl[n] += ms; mixr[n] += ms;
        }
        if (any_aux) {
            for (int k = 0; k < 3; k++) for (int ch = 0; ch < 2; ch++) if (aon[k][ch]) {
                auxbuf[k][ch][n] += (o * av[k][ch]) >> 15;
                if (ad[k][ch]) { av[k][ch] += ad[k][ch]; if (av[k][ch] < 0) av[k][ch] = 0; else if (av[k][ch] > 0xFFFF) av[k][ch] = 0xFFFF; }
            }
        }
        ve += ved; if (ve < 0) ve = 0; else if (ve > 0x7FFF) ve = 0x7FFF;
        if (vld) { vl += vld; if (vl < 0) vl = 0; else if (vl > 0xFFFF) vl = 0xFFFF; }
        if (vrd) { vr += vrd; if (vr < 0) vr = 0; else if (vr > 0xFFFF) vr = 0xFFFF; }
        if (vsd) { vs += vsd; if (vs < 0) vs = 0; else if (vs > 0xFFFF) vs = 0xFFFF; }
    }
    wr32(pb + 0x7A, cur);
    if (fmt == 0) {
        wr16(pb + 0xA0, ps);
        wr16(pb + 0xA2, (uint32_t)(yn1 & 0xFFFF));
        wr16(pb + 0xA4, (uint32_t)(yn2 & 0xFFFF));
    }
    if (stopped) wr16(pb + 0x10, 0);
    wr16(pb + 0xAA, frac); wr16(pb + 0xAC, (uint32_t)(s0 & 0xFFFF)); wr16(pb + 0xAE, (uint32_t)(s1 & 0xFFFF));
    wr16(pb + 0x6A, (uint32_t)ve);
    if (vld) wr16(pb + 0x14, (uint32_t)vl);
    if (vrd) wr16(pb + 0x18, (uint32_t)vr);
    if (vsd) wr16(pb + 0x34, (uint32_t)vs);
    if (any_aux) {
        for (int k = 0; k < 3; k++) for (int ch = 0; ch < 2; ch++) if (aon[k][ch] && ad[k][ch]) wr16(pb + 0x1C + 8 * (uint32_t)k + 4 * (uint32_t)ch, (uint32_t)av[k][ch]);
    }
}

/* Retour d'un bus auxiliaire (commande MIX_AUX du DSP) : l'entree accumulee cette trame est deposee en memoire pour le CPU (le callback d'effet,
 * par exemple la reverberation AXFX, la traite sur place), puis la sortie traitee lors d'une trame precedente est ajoutee a la sortie principale
 * avec le volume de retour (0x8000 = 1,0). Tampons de 3 canaux de 96 mots de 32 bits : gauche, droite, surround. */
void aux_wait(void);   /* ax_aux.c */
static void aux_return(int k, uint32_t vol, uint32_t in, uint32_t out, int32_t* mixl, int32_t* mixr) {
    aux_wait();   /* la sortie a relire peut etre encore en cours de traitement par le fil d'effets */
    uint8_t* pin = PPC_MEM(in);
    const uint8_t* pout = PPC_MEM(out);
    for (int ch = 0; ch < 2; ch++) {
        uint8_t* dst = pin + (size_t)ch * 0x180u;
        for (int n = 0; n < FRAME_SAMPLES; n++) {
            uint32_t v = __builtin_bswap32((uint32_t)auxbuf[k][ch][n]);
            memcpy(dst + 4u * (size_t)n, &v, 4);
        }
    }
    memset(pin + 0x300u, 0, FRAME_SAMPLES * 4u);
    for (int n = 0; n < FRAME_SAMPLES; n++) {
        uint32_t ul, ur;
        memcpy(&ul, pout + 4u * (size_t)n, 4);
        memcpy(&ur, pout + 0x180u + 4u * (size_t)n, 4);
        mixl[n] += (int32_t)(((int64_t)(int32_t)__builtin_bswap32(ul) * (int64_t)vol) >> 15);
        mixr[n] += (int32_t)(((int64_t)(int32_t)__builtin_bswap32(ur) * (int64_t)vol) >> 15);
    }
}

int g_reverb = 1;   /* effets auxiliaires du jeu (reverberation) : 0 = callbacks desactives (moins de CPU) */
static uint32_t saved_cb[3]; static int zeroed_cb[3];
/* Les callbacks d'effets auxiliaires sont des pointeurs du jeu (AXRegisterAuxA/B/CCallback : r13 - 0x54A8 - 4 k) : desactives en les remettant a zero, restaures ensuite. */
static void reverb_gate(uint32_t r13) {
    for (int k = 0; k < 3; k++) {
        uint32_t a = r13 - 0x54A8u - 4u * (uint32_t)k, cur = rd32(a);
        if (g_reverb) { if (!cur && zeroed_cb[k]) { wr32(a, saved_cb[k]); zeroed_cb[k] = 0; } else if (cur) zeroed_cb[k] = 0; }
        else if (cur) { saved_cb[k] = cur; wr32(a, 0); zeroed_cb[k] = 1; }
    }
}
unsigned ax_mix_frames;
uint32_t ax_last_pb, ax_last_r13;   /* dernier tableau de PB et base r13 : permettent de melanger une trame de rattrapage (hle_audio.c) */
static int run_voices(uint32_t pb_base, int32_t* mixl, int32_t* mixr) {
    int nrun = 0;
    static int frame_dbg;
    frame_dbg++;
    for (int v = 0; v < NUM_VOICES; v++) {
        uint32_t pb = pb_base + (uint32_t)v * PB_SIZE;
        if (rd16(pb + 0x10) == 0) continue;
        nrun++;
        if (PBR_ENVF("PBR_AXDUMP")) {   /* diagnostic : en-tete du PB a la premiere trame de chaque voix */
            static uint8_t seen[NUM_VOICES];
            if (!seen[v] || frame_dbg % 400 == 0) { seen[v] = 1; hle_log("[ax] trame %d voix %d : ctrl=%08X mix=%04X %04X %04X %04X aux=%04X %04X %04X %04X ve=%04X/%04X src=%04X%04X fmt=%u cur=%08X\n", frame_dbg, v, rd32(pb + 0x0C), rd16(pb + 0x14), rd16(pb + 0x16), rd16(pb + 0x18), rd16(pb + 0x1A), rd16(pb + 0x1C), rd16(pb + 0x20), rd16(pb + 0x24), rd16(pb + 0x28), rd16(pb + 0x6A), rd16(pb + 0x6C), rd16(pb + 0xA6), rd16(pb + 0xA8), rd16(pb + 0x70), rd32(pb + 0x7A)); }
        }
        mix_voice(pb, mixl, mixr);
    }
    return nrun;
}

/* Un bloc de 96 echantillons. list : liste de commandes du DSP (adresse recue par courrier) ; 0 = trame de rattrapage sans liste (voix seules). */
void ax_mixer_frame(ppc_ctx* c, uint32_t pb_base, uint32_t list) {
    static int frame;
    ax_mix_frames++;
    if (pb_base) { ax_last_pb = pb_base; ax_last_r13 = c->r[13]; }
    frame++;
    {   /* diagnostic : intervalles anormalement longs entre deux trames AX (le fil CPU a été retenu) */
        static uint64_t last_us; static int ng; uint64_t now = host_now_us();
        if (last_us && now - last_us > 50000 && ng++ < 60) hle_log("[ax] intervalle de %llu ms avant la trame %d\n", (unsigned long long)((now - last_us) / 1000), frame);
        last_us = now;
    }
    /* Limite de cycles DSP par trame : valeur par défaut calculée à partir de l'horloge du bus (0 ici, voir hle_sys.c) ; sans elle, la
     * bibliothèque abandonne toute voix démarrée. Budget d'une trame de 3 ms (96 échantillons x 3797 cycles). */
    if (rd32(c->r[13] - 0x53D0u) == 0) wr32(c->r[13] - 0x53D0u, 364317u);
    reverb_gate(c->r[13]);
    if (!pb_base && !list) return;
    static int32_t mixl[FRAME_SAMPLES], mixr[FRAME_SAMPLES];
    memset(mixl, 0, sizeof mixl); memset(mixr, 0, sizeof mixr); memset(auxbuf, 0, sizeof auxbuf);
    int nrun = 0, parsed = 0;
    uint32_t master = 0x8000u;
    if (list) {   /* commandes : 0 SETUP(4) 1-3 ADD/SUB_TO_LR(4) 4 PROCESS(4) 5-7 MIX_AUX(2+4+4) 8-9 UPL_AUX_DPL2(26) 10 COMPRESSOR(8) 11 OUTPUT(10) 12 OUTPUT_DPL2(10) 13 WM_OUTPUT(16) 14 END */
        uint32_t p = list; int ok = 1, saw_process = 0;
        for (int guard = 0; guard < 64 && ok; guard++) {
            uint32_t op = rd16(p); p += 2;
            switch (op) {
            case 0: case 1: case 2: case 3: p += 4; break;
            case 4: nrun = run_voices(rd32(p), mixl, mixr); saw_process = 1; p += 4; break;
            case 5: case 6: case 7: if (saw_process) aux_return((int)op - 5, rd16(p), rd32(p + 2), rd32(p + 6), mixl, mixr); p += 10; break;
            case 8: case 9: p += 26; break;
            case 10: p += 8; break;
            case 11: master = rd16(p); p += 10; break;
            case 12: master = rd16(p); p += 10; break;
            case 13: p += 16; break;
            case 14: parsed = saw_process; ok = 0; break;
            default: ok = 0; break;
            }
        }
        { static int logged; if (!logged) { logged = 1; hle_log("[ax] liste de commandes %08X : %s, volume maitre %04X\n", list, parsed ? "analysee" : "inconnue (repli sur le tableau de voix)", master); } }
    }
    if (!parsed) { memset(mixl, 0, sizeof mixl); memset(mixr, 0, sizeof mixr); memset(auxbuf, 0, sizeof auxbuf); master = 0x8000u; nrun = run_voices(pb_base, mixl, mixr); }
    static int16_t outbuf[FRAME_SAMPLES * 2];
    for (int n = 0; n < FRAME_SAMPLES; n++) {
        int64_t l = ((int64_t)mixl[n] * master) >> 15, r = ((int64_t)mixr[n] * master) >> 15;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        outbuf[2 * n] = (int16_t)l; outbuf[2 * n + 1] = (int16_t)r;
    }
    audio_out_push(outbuf, FRAME_SAMPLES);
    {   /* PBR_AXPCM=fichier : écrit le mélange brut (stéréo 16 bits, 32 kHz) pour contrôle hors ligne */
        static FILE* f; static int init;
        if (!init) { init = 1; const char* p = getenv("PBR_AXPCM"); if (p) f = fopen(p, "wb"); }
        if (f) { fwrite(outbuf, sizeof outbuf, 1, f); if ((frame & 255) == 0) fflush(f); }
    }
    static int last_run = -1;
    if (nrun != last_run) { hle_log("[ax] trame %d : voix actives %d\n", frame, nrun); last_run = nrun; }
}
