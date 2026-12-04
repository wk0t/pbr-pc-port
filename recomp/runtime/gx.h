/* Processeur de commandes GP (GX) : décode le flux écrit dans le write-gather pipe 0xCC008000. */
#ifndef PBR_GX_H
#define PBR_GX_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t vcd_lo, vcd_hi;
    uint32_t vat_a[8], vat_b[8], vat_c[8];
    uint32_t arr_base[16], arr_stride[16];
    uint32_t mat_a, mat_b;
    uint32_t bp[256];
    uint32_t bp_ver;   /* incrémenté quand une valeur BP change (cache d'état des dessins, gx_render.c) */
    uint32_t xf[0x1100];
    uint32_t bp_cnt[256];   /* nombre d'ecritures par registre BP (audit : PBR_GXAUDIT=1) */
    uint32_t xf_ver;   /* incrémenté à chaque écriture XF >= 0x600 (lumières, registres) : le contexte de sommet n'est recalculé que si elle change */
    uint64_t cmds, draws, verts, dl_calls, bp_writes, xf_writes, cp_writes, copies, unknown;
    uint64_t prim_count[8];
} gx_state_t;

extern gx_state_t gx;

void gx_wgpipe(uint64_t value, int size);   /* écriture dans 0xCC008000 (big-endian) */
void gx_wgpipe_bytes(const void* data, size_t len);   /* écriture en bloc déjà big-endian dans 0xCC008000 */
void gx_init_state(void);
void gp_feed(const uint8_t* bytes, size_t n);   /* interprète des octets du flux GP (fil courant) */

/* Fil GP (gp_thread.c) : interprétation du flux et rendu OpenGL sur un fil dédié, comme le GPU réel travaille en parallèle du CPU. */
int gp_active(void);
int gp_on_thread(void);
void gp_start(void);
void gp_push(uint64_t value, int size);
void gp_flush(void);                                         /* publie les octets regroupés côté fil CPU */
int gp_behind(void);                                         /* le fil GP a plus de 2 images de retard */
int gp_in_flight(void);                                      /* nombre d'images soumises au fil GP non encore présentées */
void gp_present(void);                                       /* présentation de l'image (à l'ordre du flux) */
void gp_call_sync(void (*fn)(void*), void* arg);             /* exécute fn sur le fil GP après les octets déjà écrits, et attend */
void gp_request_flush(uintptr_t host_addr);                  /* depuis le fil CPU : relecture d'une copie EFB gardée */
int gp_screen_sig(uint8_t* sig);
int gxr_screen_sig(uint8_t* sig);
void platform_present(void);
void platform_gl_attach(void);
void platform_gl_detach(void);
void sched_enable_mt(void);
void sched_wake_idle(void);
void gx_poll_irqs(void);
void gxr_flush_host(uintptr_t host_addr);
void gx_stats_log(void);
void gxr_perf_log(void);

/* Moteur de rendu (gx_render.c) */
int gxr_init(void);
void gxr_set_quality(int scale, int aniso);
void gxr_set_msaa(int samples);
void gxr_request_quality(int scale, int aniso);
void gxr_request_msaa(int samples);
void gxr_perf_log(void);
void gxr_draw(int prim, int vat, int count, const uint8_t* data);
void gxr_bp(uint32_t reg, uint32_t val);
int gxr_frame_ready(void);
void gxr_blit_to_screen(int w, int h);
void gxr_blit_interp(int w, int h, float alpha);
int gxr_can_interp(void);
uint64_t gxr_last_xfb_us(void);
uint64_t gxr_xfb_dt_us(void);
float gxr_last_draw_ms(void);
unsigned gxr_last_frame_draws(void);
void platform_present_interp(float alpha);

/* Plateforme (platform.c) */
int platform_init(void);
void platform_window_size(int* w, int* h);
int platform_pointer(float* nx, float* ny);
extern uint8_t platform_keys[256];
extern int g_shot_frame, g_exit_after_shot, g_show_window;
extern const char* g_shot_path;
extern int g_shot_every;
extern const char* g_shot_dir;

#ifdef __cplusplus
}
#endif
#endif
