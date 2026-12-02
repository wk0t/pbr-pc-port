/* Interface commune des fonctions HLE (remplaçant le SDK Wii par du code natif). */
#ifndef PBR_HLE_H
#define PBR_HLE_H
#include <stdint.h>
#include <stdio.h>
#include "ppc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HLE(name) void hle_##name(ppc_ctx* c)
#define ARG(n) (c->r[3 + (n)])
#define RET(v) (c->r[3] = (uint32_t)(v))

/* Adresses basses (données OS posées par le chargeur Wii). */
#define LOWMEM_CURRENT_THREAD 0x800000E4u

/* --- planificateur coopératif (hle_os.c) --- */
typedef struct hthread hthread;
hthread* sched_current(void);
ppc_ctx* sched_current_ctx(void);
uint64_t host_now_us(void);
void sched_wait_key(uint32_t key);              /* bloque le thread courant sur la clé */
void sched_wait_key_until(uint32_t key, uint64_t due_us); /* idem avec délai ; 0 = sans délai */
void sched_wake_key(uint32_t key);              /* réveille tous les threads en attente */
void sched_post(uint64_t due_us, void (*fn)(void*), void* arg);
void sched_unpost(void (*fn)(void*), void* arg);
void sched_yield_if_needed(void);
void sched_interrupt_point(void);
int sched_in_thread(void);
void sched_run(uint32_t main_entry, uint32_t main_thread_addr, uint32_t stack_top);
void sched_quit(void);
extern int sched_quit_flag;

/* Appelle une fonction du jeu depuis le « contexte d'interruption » de l'hôte. */
void irq_call(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2);

/* --- plateforme (fenêtre, entrées) : platform.c --- */
void platform_poll(void);
void platform_present(void);
unsigned platform_presented_count(void);

/* --- configuration --- */
extern const char* g_files_root;

void ppc_stub(ppc_ctx* c, const char* name);
void hle_log(const char* fmt, ...);
void hle_log_flush(void);
/* Entrées/sorties Unicode (UTF-8 -> Win32 Wide, repli CP_ACP) : évite tout échec sur les dossiers accentués ou non-latins. */
FILE* pbr_fopen(const char* path, const char* mode);
int pbr_mkdir(const char* path);
int pbr_file_info(const char* path, int* is_dir, uint32_t* size_low);
int pbr_remove_file(const char* path);
int pbr_remove_dir(const char* path);
/* Drapeau d'environnement lu une seule fois (getenv de la CRT est lent : ~33 % du fil CPU quand il était appelé dans les boucles chaudes). */
#define PBR_ENVF(name) __extension__({ static int envf_ = -1; if (envf_ < 0) envf_ = getenv(name) != NULL; envf_; })

#ifdef __cplusplus
}
#endif
#endif
