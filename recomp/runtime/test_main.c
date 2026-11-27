/* Tests de comportement des fonctions recompilées (sans HLE) : libc de MetroWerks du jeu. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"
#include "fns.h"

int ppc_rt_init(void);
static ppc_ctx cpu;
static int failures, checks;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { failures++; printf("ECHEC: %s\n", msg); } } while (0)

static void reset(void) { memset(&cpu, 0, sizeof cpu); cpu.r[1] = 0x817F0000u; }

int main(void) {
    if (ppc_rt_init()) { puts("init memoire impossible"); return 2; }

    /* memcpy 0x80004000(dst r3, src r4, n r5) */
    reset();
    for (int i = 0; i < 64; i++) wr8(0x80100000u + i, (uint32_t)(i * 3 + 1));
    cpu.r[3] = 0x80200000u; cpu.r[4] = 0x80100000u; cpu.r[5] = 64;
    fn_80004000(&cpu);
    CHECK(memcmp(PPC_MEM(0x80200000u), PPC_MEM(0x80100000u), 64) == 0, "memcpy avant");
    /* recouvrement : copie vers l'avant dans la même zone (memmove-like selon l'implémentation du jeu) */
    reset();
    cpu.r[3] = 0x80100004u; cpu.r[4] = 0x80100000u; cpu.r[5] = 32;
    uint8_t expect[64]; memcpy(expect, PPC_MEM(0x80100000u), 64); memmove(expect + 4, expect, 32);
    fn_80004000(&cpu);
    CHECK(memcmp(PPC_MEM(0x80100000u), expect, 64) == 0, "memcpy recouvrement");

    /* memset 0x80004104(dst r3, val r4, n r5) */
    reset();
    cpu.r[3] = 0x80300000u; cpu.r[4] = 0xAB; cpu.r[5] = 100;
    fn_80004104(&cpu);
    int ok = 1; for (int i = 0; i < 100; i++) ok &= rd8(0x80300000u + i) == 0xAB;
    CHECK(ok && rd8(0x80300000u + 100) == 0, "memset");

    printf("%d verifications, %d echecs\n", checks, failures);
    return failures ? 1 : 0;
}
