/* Changement de contexte cooperatif portable pour les fibres OS Wii (Linux, macOS, Android).
 * void pbr_ctx_swap(void** from_sp, void* to_sp)
 * Sauvegarde les registres callee-saved sur la pile courante, ecrit RSP/SP dans *from_sp,
 * charge to_sp et restaure les registres de la fibre cible. */
#ifndef _WIN32

#ifdef __APPLE__
#define CSYM(x) _##x
#else
#define CSYM(x) x
#endif

.text

#if defined(__x86_64__)
.globl CSYM(pbr_ctx_swap)
.p2align 4
CSYM(pbr_ctx_swap):
    /* rdi = &from->sp, rsi = to->sp */
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq  %rsp, (%rdi)
    movq  %rsi, %rsp
    popq  %r15
    popq  %r14
    popq  %r13
    popq  %r12
    popq  %rbx
    popq  %rbp
    ret

.globl CSYM(pbr_ctx_trampoline)
.p2align 4
CSYM(pbr_ctx_trampoline):
    /* r12 = entry fn, r13 = arg (charges par popq lors du premier swap).
     * Alignement pile 16 octets avant call. */
    movq  %r13, %rdi
    andq  $-16, %rsp
    call  *%r12
    /* Ne devrait jamais revenir */
1:  ud2
    jmp   1b

#elif defined(__aarch64__)
.globl CSYM(pbr_ctx_swap)
.p2align 4
CSYM(pbr_ctx_swap):
    /* x0 = &from->sp, x1 = to->sp */
    sub   sp, sp, #160
    stp   x19, x20, [sp, #0]
    stp   x21, x22, [sp, #16]
    stp   x23, x24, [sp, #32]
    stp   x25, x26, [sp, #48]
    stp   x27, x28, [sp, #64]
    stp   x29, x30, [sp, #80]
    stp   d8,  d9,  [sp, #96]
    stp   d10, d11, [sp, #112]
    stp   d12, d13, [sp, #128]
    stp   d14, d15, [sp, #144]
    mov   x2, sp
    str   x2, [x0]
    mov   sp, x1
    ldp   x19, x20, [sp, #0]
    ldp   x21, x22, [sp, #16]
    ldp   x23, x24, [sp, #32]
    ldp   x25, x26, [sp, #48]
    ldp   x27, x28, [sp, #64]
    ldp   x29, x30, [sp, #80]
    ldp   d8,  d9,  [sp, #96]
    ldp   d10, d11, [sp, #112]
    ldp   d12, d13, [sp, #128]
    ldp   d14, d15, [sp, #144]
    add   sp, sp, #160
    ret

.globl CSYM(pbr_ctx_trampoline)
.p2align 4
CSYM(pbr_ctx_trampoline):
    /* x19 = entry fn, x20 = arg */
    mov   x0, x20
    blr   x19
1:  brk   #0
    b     1b
#endif

#if defined(__linux__) && defined(__ELF__)
.section .note.GNU-stack,"",%progbits
#endif
#endif /* !_WIN32 */
