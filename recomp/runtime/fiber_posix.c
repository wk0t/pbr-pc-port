/* Fibres cooperatives portables pour Linux, macOS et Android (repose sur fiber_asm.S). */
#ifndef _WIN32
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "pal.h"

extern void pbr_ctx_swap(void** from_sp, void* to_sp);
extern void pbr_ctx_trampoline(void);

struct pbr_fiber {
    void*  sp;
    void*  stack_base;
    size_t stack_map_size;
    int    is_main;
};

static struct pbr_fiber g_main_fiber;

pbr_fiber_t* pbr_fiber_init_main(void) {
    memset(&g_main_fiber, 0, sizeof g_main_fiber);
    g_main_fiber.is_main = 1;
    return &g_main_fiber;
}

pbr_fiber_t* pbr_fiber_create(size_t stack_bytes, void (*entry)(void*), void* arg) {
    long ps = sysconf(_SC_PAGESIZE);
    size_t page = (ps > 0) ? (size_t)ps : 4096u;
    if (stack_bytes < 256u * 1024u) stack_bytes = 256u * 1024u;
    size_t map_sz = ((stack_bytes + page - 1u) & ~(page - 1u)) + page;   /* +1 page de garde */
    void* mem = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return NULL;
    mprotect(mem, page, PROT_NONE);   /* page de garde en bas de pile */

    pbr_fiber_t* f = (pbr_fiber_t*)calloc(1, sizeof *f);
    if (!f) { munmap(mem, map_sz); return NULL; }
    f->stack_base = mem;
    f->stack_map_size = map_sz;

    uintptr_t top = ((uintptr_t)mem + map_sz) & ~(uintptr_t)15u;
#if defined(__x86_64__)
    /* Ordre depile par pbr_ctx_swap : r15, r14, r13 (arg), r12 (entry), rbx, rbp, ret (trampoline). */
    uint64_t* sp = (uint64_t*)top;
    *--sp = 0;                                   /* alignement */
    *--sp = (uint64_t)(uintptr_t)pbr_ctx_trampoline; /* ret -> trampoline */
    *--sp = 0;                                   /* rbp */
    *--sp = 0;                                   /* rbx */
    *--sp = (uint64_t)(uintptr_t)entry;          /* r12 */
    *--sp = (uint64_t)(uintptr_t)arg;            /* r13 */
    *--sp = 0;                                   /* r14 */
    *--sp = 0;                                   /* r15 */
    f->sp = (void*)sp;
#elif defined(__aarch64__)
    /* Cadre de 160 octets : x19=entry, x20=arg, x30(lr)=trampoline. */
    uint64_t* sp = (uint64_t*)(top - 160u);
    memset(sp, 0, 160u);
    sp[0]  = (uint64_t)(uintptr_t)entry;               /* x19 */
    sp[1]  = (uint64_t)(uintptr_t)arg;                 /* x20 */
    sp[11] = (uint64_t)(uintptr_t)pbr_ctx_trampoline;  /* x30 (LR) */
    f->sp = (void*)sp;
#else
#error "Architecture POSIX non prise en charge par fiber_posix.c (x86_64 et aarch64 requis)"
#endif
    return f;
}

void pbr_fiber_switch(pbr_fiber_t* from, pbr_fiber_t* to) {
    if (!from || !to || from == to) return;
    pbr_ctx_swap(&from->sp, to->sp);
}

void pbr_fiber_destroy(pbr_fiber_t* f) {
    if (!f || f->is_main) return;
    if (f->stack_base && f->stack_map_size) munmap(f->stack_base, f->stack_map_size);
    free(f);
}
#endif /* !_WIN32 */
