/* Sortie audio : file d'échantillons stéréo 16 bits à 32 kHz (production : trames AX de 96 échantillons) lue par un thread hôte qui
 * rééchantillonne vers 48 kHz (interpolation linéaire) et alimente waveOut (WinMM) par blocs de 20 ms.
 * --mute (ou --hidden) désactive la sortie : les essais scriptés tournent plus vite que le temps réel. */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "menu.h"

#define RING_FRAMES 32768u            /* puissance de 2 : ~1 s à 32 kHz */
#define OUT_RATE 48000
#define BLOCK_FRAMES 960              /* 20 ms */
#define NBLOCKS 6

int g_audio_mute;
int g_audio_volume = 100;   /* menu : 0..100 % */
int g_audio_silent;         /* menu : son coupé ou jeu en pause (les trames sont abandonnées) */
static int16_t ring[RING_FRAMES * 2];
static volatile LONG ring_w, ring_r;  /* indices en trames (croissants) */
static HWAVEOUT hwo;
static WAVEHDR hdr[NBLOCKS];
static int16_t blocks[NBLOCKS][BLOCK_FRAMES * 2];
static HANDLE thread;
static volatile int running;
static volatile LONG st_underruns, st_dropped;   /* statistiques de diagnostic */

#define MAX_FILL 9600u                /* 240 ms : au-delà, les trames entrantes sont abandonnées (le jeu est en avance sur l'horloge audio) */

static inline int16_t soft_limit(float s) {
    if (g_set.limiter) {
        if (s > 28000.0f) s = 28000.0f + 4767.0f * (s - 28000.0f) / (4767.0f + (s - 28000.0f));
        else if (s < -28000.0f) s = -28000.0f + 4767.0f * (s + 28000.0f) / (4767.0f - (s + 28000.0f));
    }
    if (s > 32767.0f) s = 32767.0f;
    else if (s < -32768.0f) s = -32768.0f;
    return (int16_t)s;
}

void audio_out_push(const int16_t* stereo, int frames) {
    if (g_audio_mute) return;
    int vol = (g_audio_silent || g_paused || g_bg_paused || g_bg_muted) ? 0 : g_audio_volume;   /* la file continue de se remplir en silence */
    LONG w = ring_w, r = ring_r;
    if ((uint32_t)(w - r) + (uint32_t)frames > MAX_FILL) { InterlockedIncrement(&st_dropped); return; }
    int sw = g_set.stereowidth;
    int do_sw = (sw != 100 && vol > 0);
    float sw_k = (float)sw * 0.01f;
    float vol_k = (float)vol * 0.01f;
    for (int i = 0; i < frames; i++) {
        uint32_t k = ((uint32_t)w + (uint32_t)i) & (RING_FRAMES - 1);
        if (vol == 0) { ring[2 * k] = 0; ring[2 * k + 1] = 0; continue; }
        float l = (float)stereo[2 * i] * vol_k;
        float rr = (float)stereo[2 * i + 1] * vol_k;
        if (do_sw) {
            float mid = 0.5f * (l + rr);
            float side = 0.5f * (l - rr) * sw_k;
            l = mid + side;
            rr = mid - side;
        }
        if (do_sw || g_set.limiter) {
            ring[2 * k] = soft_limit(l);
            ring[2 * k + 1] = soft_limit(rr);
        } else {
            ring[2 * k] = (int16_t)l;
            ring[2 * k + 1] = (int16_t)rr;
        }
    }
    MemoryBarrier();
    ring_w = w + frames;
}

/* Remplit un bloc de sortie à 48 kHz depuis la file à 32 kHz. */
static void fill_block(int16_t* out) {
    static double phase;              /* position fractionnaire entre deux trames sources */
    static int primed, resume;
    static double hold_l, hold_r;     /* dernier échantillon émis : en cas de sous-alimentation, il décroît au lieu d'une coupure sèche (pas de claquement) */
    /* Latence cible configurable (g_set.audiobuf : 0=90 ms, 1=45 ms faible latence, 2=140 ms sûr). */
    uint32_t prime_fill = g_set.audiobuf == 1 ? 1440u : g_set.audiobuf == 2 ? 4480u : 2880u;
    uint32_t resume_fill = g_set.audiobuf == 1 ? 1120u : g_set.audiobuf == 2 ? 3520u : 2240u;
    double target = (double)prime_fill;
    double err = ((double)(uint32_t)(ring_w - ring_r) - target) / target;
    if (err > 1.0) err = 1.0; else if (err < -1.0) err = -1.0;
    const double step = 32000.0 / OUT_RATE * (1.0 + 0.03 * err);
    if (!primed) {
        if ((uint32_t)(ring_w - ring_r) < (resume ? resume_fill : prime_fill)) {
            for (int i = 0; i < BLOCK_FRAMES; i++) { hold_l *= 0.995; hold_r *= 0.995; out[2 * i] = (int16_t)hold_l; out[2 * i + 1] = (int16_t)hold_r; }
            return;
        }
        primed = 1; resume = 0; phase = 0;
    }
    for (int i = 0; i < BLOCK_FRAMES; i++) {
        LONG w = ring_w, r = ring_r;
        if ((LONG)(w - r) < 2) {   /* sous-alimentation : le dernier échantillon décroît (pas de claquement) puis la lecture reprend après RESUME_FILL */
            for (int j = i; j < BLOCK_FRAMES; j++) { hold_l *= 0.995; hold_r *= 0.995; out[2 * j] = (int16_t)hold_l; out[2 * j + 1] = (int16_t)hold_r; }
            primed = 0; resume = 1; InterlockedIncrement(&st_underruns); return;
        }
        uint32_t k0 = (uint32_t)r & (RING_FRAMES - 1), k1 = (uint32_t)(r + 1) & (RING_FRAMES - 1);
        double l = ring[2 * k0] + (ring[2 * k1] - ring[2 * k0]) * phase, rr = ring[2 * k0 + 1] + (ring[2 * k1 + 1] - ring[2 * k0 + 1]) * phase;
        out[2 * i] = (int16_t)l; out[2 * i + 1] = (int16_t)rr; hold_l = l; hold_r = rr;
        phase += step;
        while (phase >= 1.0) { phase -= 1.0; ring_r = ring_r + 1; }
    }
}

/* PBR_AUDIO_NULL=1 : périphérique nul au rythme réel (48 kHz), pour mesurer les sous-alimentations sans fenêtre ni haut-parleurs. */
static DWORD WINAPI audio_null_thread(LPVOID p) {
    (void)p;
    DWORD last_log = GetTickCount(), next = GetTickCount();
    while (running) {
        if (GetTickCount() - last_log > 5000) {
            last_log = GetTickCount();
            hle_log("[audio] file=%u trames, sous-alimentations=%ld, trames abandonnees=%ld\n", (unsigned)(ring_w - ring_r), (long)st_underruns, (long)st_dropped);
        }
        fill_block(blocks[0]);
        next += 20; DWORD now = GetTickCount(); if (next > now) Sleep(next - now); else next = now;
    }
    return 0;
}

static DWORD WINAPI audio_thread(LPVOID p) {
    (void)p;
    DWORD last_log = GetTickCount();
    while (running) {
        int did = 0;
        if (GetTickCount() - last_log > 5000) {
            last_log = GetTickCount();
            hle_log("[audio] file=%u trames, sous-alimentations=%ld, trames abandonnees=%ld\n", (unsigned)(ring_w - ring_r), (long)st_underruns, (long)st_dropped);
        }
        for (int b = 0; b < NBLOCKS; b++) {
            if (hdr[b].dwFlags & WHDR_INQUEUE) continue;
            fill_block(blocks[b]);
            hdr[b].lpData = (LPSTR)blocks[b]; hdr[b].dwBufferLength = sizeof blocks[b]; hdr[b].dwFlags &= ~WHDR_DONE;
            if (!(hdr[b].dwFlags & WHDR_PREPARED)) waveOutPrepareHeader(hwo, &hdr[b], sizeof hdr[b]);
            waveOutWrite(hwo, &hdr[b], sizeof hdr[b]);
            did = 1;
        }
        if (!did) Sleep(4);
    }
    return 0;
}

int audio_out_init(void) {
    if (getenv("PBR_AUDIO_NULL")) { g_audio_mute = 0; running = 1; CreateThread(NULL, 0, audio_null_thread, NULL, 0, NULL); hle_log("[audio] peripherique nul (mesure)\n"); return 0; }
    if (g_audio_mute) return 0;
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 2, OUT_RATE, OUT_RATE * 4, 4, 16, 0 };
    if (waveOutOpen(&hwo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { hle_log("[audio] aucun peripherique de sortie\n"); g_audio_mute = 1; return -1; }
    running = 1;
    thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    if (thread) SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
    hle_log("[audio] sortie waveOut 48 kHz stereo\n");
    return 0;
}
#endif /* _WIN32 */
