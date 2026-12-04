/* Sortie audio portable (Linux, macOS, Android) via SDL2 Audio.
 * Meme anneau 32 kHz -> 48 kHz + largeur stereo + limiteur doux que audio_out.c (Windows). */
#ifndef _WIN32
#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hle.h"
#include "menu.h"

#define RING_FRAMES 32768u
#define OUT_RATE 48000
#define MAX_FILL 9600u

int g_audio_mute;
int g_audio_volume = 100;
int g_audio_silent;

static int16_t ring[RING_FRAMES * 2];
static volatile uint32_t ring_w, ring_r;
static SDL_AudioDeviceID dev_id;
static double src_pos;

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
    if (g_audio_mute || !dev_id) return;
    int vol = (g_audio_silent || g_paused || g_bg_paused || g_bg_muted) ? 0 : g_audio_volume;
    uint32_t w = __atomic_load_n(&ring_w, __ATOMIC_RELAXED);
    uint32_t r = __atomic_load_n(&ring_r, __ATOMIC_ACQUIRE);
    uint32_t max_fill = g_set.audiobuf == 0 ? 4800u : (g_set.audiobuf == 2 ? 12800u : MAX_FILL);
    if (w - r + (uint32_t)frames > max_fill) return;
    float w_stereo = (float)g_set.stereowidth * 0.01f;
    for (int i = 0; i < frames; i++) {
        uint32_t idx = (w + (uint32_t)i) & (RING_FRAMES - 1u);
        float l = (float)stereo[i * 2] * (float)vol * 0.01f;
        float ri = (float)stereo[i * 2 + 1] * (float)vol * 0.01f;
        if (g_set.stereowidth != 100) {
            float m = 0.5f * (l + ri), s = 0.5f * (l - ri) * w_stereo;
            l = m + s; ri = m - s;
        }
        ring[idx * 2] = soft_limit(l);
        ring[idx * 2 + 1] = soft_limit(ri);
    }
    __atomic_store_n(&ring_w, w + (uint32_t)frames, __ATOMIC_RELEASE);
}

static void SDLCALL audio_cb(void* userdata, Uint8* stream, int len) {
    (void)userdata;
    int16_t* out = (int16_t*)stream;
    int nframes = len / 4;
    uint32_t w = __atomic_load_n(&ring_w, __ATOMIC_ACQUIRE);
    uint32_t r = __atomic_load_n(&ring_r, __ATOMIC_RELAXED);
    uint32_t avail = w - r;
    if (avail < 2) {
        memset(stream, 0, (size_t)len);
        return;
    }
    double step = 32000.0 / (double)OUT_RATE;
    double target = g_set.audiobuf == 0 ? 1440.0 : (g_set.audiobuf == 2 ? 4480.0 : 2880.0);
    double err = (double)avail - target;
    step *= 1.0 + (err > 1600.0 ? 0.015 : err < -1600.0 ? -0.015 : err * (0.015 / 1600.0));

    for (int i = 0; i < nframes; i++) {
        uint32_t i0 = (uint32_t)src_pos;
        if (i0 + 1 >= avail) {
            out[i * 2] = 0; out[i * 2 + 1] = 0;
            continue;
        }
        float frac = (float)(src_pos - (double)i0);
        uint32_t p0 = (r + i0) & (RING_FRAMES - 1u);
        uint32_t p1 = (r + i0 + 1u) & (RING_FRAMES - 1u);
        out[i * 2]     = (int16_t)(ring[p0 * 2]     + (ring[p1 * 2]     - ring[p0 * 2])     * frac);
        out[i * 2 + 1] = (int16_t)(ring[p0 * 2 + 1] + (ring[p1 * 2 + 1] - ring[p0 * 2 + 1]) * frac);
        src_pos += step;
    }
    uint32_t adv = (uint32_t)src_pos;
    if (adv > avail - 1u) adv = avail - 1u;
    src_pos -= (double)adv;
    __atomic_store_n(&ring_r, r + adv, __ATOMIC_RELEASE);
}

int audio_out_init(void) {
    if (g_audio_mute || dev_id) return 0;
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof want);
    want.freq = OUT_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = g_set.audiobuf == 0 ? 512 : 1024;
    want.callback = audio_cb;
    dev_id = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev_id) {
        hle_log("[audio] SDL_OpenAudioDevice echoue : %s\n", SDL_GetError());
        return -1;
    }
    SDL_PauseAudioDevice(dev_id, 0);
    hle_log("[audio] sortie SDL2 active (%d Hz stereo)\n", have.freq);
    return 0;
}
#endif /* !_WIN32 */
