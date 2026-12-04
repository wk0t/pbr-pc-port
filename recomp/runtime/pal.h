/* Couche d'abstraction plateforme legere (Windows natif, Linux, macOS, Android).
 * Sur Windows (_WIN32), conserve les primitives Win32 directes sans surcharge. */
#ifndef PBR_PAL_H
#define PBR_PAL_H

#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static inline uint64_t pbr_rdtsc(void) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    return __builtin_ia32_rdtsc();
#else
    LARGE_INTEGER t; QueryPerformanceCounter(&t); return (uint64_t)t.QuadPart;
#endif
}
static inline void pbr_sleep_ms(unsigned ms) { Sleep(ms); }
static inline void pbr_yield(void) { SwitchToThread(); }
static inline void pbr_cpu_pause(void) { YieldProcessor(); }

#else /* POSIX : Linux, macOS, Android */
#include <unistd.h>
#include <sched.h>
#include <time.h>

static inline uint64_t pbr_rdtsc(void) {
#if defined(__x86_64__) || defined(__i386__)
    return __builtin_ia32_rdtsc();
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}
static inline void pbr_sleep_ms(unsigned ms) { usleep((useconds_t)ms * 1000u); }
static inline void pbr_yield(void) { sched_yield(); }
static inline void pbr_cpu_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#elif defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#else
    __asm__ __volatile__("" ::: "memory");
#endif
}

/* Fibres cooperatives portables (x86_64 SysV + aarch64 AAPCS64, sans ucontext deprecie). */
typedef struct pbr_fiber pbr_fiber_t;
pbr_fiber_t* pbr_fiber_init_main(void);
pbr_fiber_t* pbr_fiber_create(size_t stack_bytes, void (*entry)(void*), void* arg);
void pbr_fiber_switch(pbr_fiber_t* from, pbr_fiber_t* to);
void pbr_fiber_destroy(pbr_fiber_t* f);

/* Codes de touches virtuels compatibles Windows/SDL2 pour menu.c et hle_input.c. */
#ifndef VK_LBUTTON
#define VK_LBUTTON  0x01
#define VK_RBUTTON  0x02
#define VK_MBUTTON  0x04
#define VK_BACK     0x08
#define VK_TAB      0x09
#define VK_RETURN   0x0D
#define VK_SHIFT    0x10
#define VK_CONTROL  0x11
#define VK_MENU     0x12
#define VK_ESCAPE   0x1B
#define VK_SPACE    0x20
#define VK_LEFT     0x25
#define VK_UP       0x26
#define VK_RIGHT    0x27
#define VK_DOWN     0x28
#define VK_F1       0x70
#define VK_F2       0x71
#define VK_F3       0x72
#define VK_F11      0x7A
#define VK_F12      0x7B
#endif

/* Pont manettes & tactile SDL2 (implemente dans platform_sdl.c). */
int platform_sdl_get_pad(int ch, uint32_t* buttons, float* lx, float* ly, float* rx, float* ry);
void platform_sdl_rumble(int ch, int on, int strength_pct);
#endif

#endif /* PBR_PAL_H */
