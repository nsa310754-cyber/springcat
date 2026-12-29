/*
 * br32: 翻訳したコードとホスト (C) のあいだの入口・出口 (AArch64)。
 * 番地 (CPU_...) は cpu.h と同じにすること。
 */
#define CPU_NZCV 64
#define CPU_HOSTSP 376
#define CPU_HTAB 400
#define CPU_HMASK 408
#define CPU_HSHIFT 412
#define CPU_SAVE_X30 416
#define CPU_SAVE_X20 424

    .text
    .p2align 4

/* ゲストのレジスタを cpu_t へ (x0〜x14、NZCV、x20) */
.macro SAVE_GUEST
    stp w0, w1, [x19, #0]
    stp w2, w3, [x19, #8]
    stp w4, w5, [x19, #16]
    stp w6, w7, [x19, #24]
    stp w8, w9, [x19, #32]
    stp w10, w11, [x19, #40]
    stp w12, w13, [x19, #48]
    str w14, [x19, #56]
    mrs x15, nzcv
    str w15, [x19, #CPU_NZCV]
    str x20, [x19, #CPU_SAVE_X20]
.endm

.macro LOAD_GUEST
    ldp w0, w1, [x19, #0]
    ldp w2, w3, [x19, #8]
    ldp w4, w5, [x19, #16]
    ldp w6, w7, [x19, #24]
    ldp w8, w9, [x19, #32]
    ldp w10, w11, [x19, #40]
    ldp w12, w13, [x19, #48]
    ldr w14, [x19, #56]
    ldr w15, [x19, #CPU_NZCV]
    msr nzcv, x15
    ldr x20, [x19, #CPU_SAVE_X20]
.endm

/* void br32_enter(cpu_t *c, void *host) : 翻訳したコードへ入る。出口 (br32_leave) で戻る */
    .globl br32_enter
    .type br32_enter, %function
br32_enter:
    stp x29, x30, [sp, #-112]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    ldr x9, [x0, #CPU_HOSTSP]
    str x9, [sp, #96]           /* 前の host_sp (入れ子のため) */
    mov x9, sp
    str x9, [x0, #CPU_HOSTSP]
    mov x19, x0
    mov x17, x1
    LOAD_GUEST
    br x17
    .size br32_enter, .-br32_enter

/* 出口: ゲストのレジスタは保存してあること */
    .type br32_leave, %function
br32_leave:
    ldr x9, [x19, #CPU_HOSTSP]
    mov sp, x9
    ldr x9, [sp, #96]
    str x9, [x19, #CPU_HOSTSP]
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x23, x24, [sp, #48]
    ldp x25, x26, [sp, #64]
    ldp x27, x28, [sp, #80]
    ldp x29, x30, [sp], #112
    ret
    .size br32_leave, .-br32_leave

/* 飛び先を探す: w16 = ゲストの番地 | T。表にあればそこへ、無ければ C (br32_miss) */
    .globl br32_dispatch
    .type br32_dispatch, %function
br32_dispatch:
    ldr x17, [x19, #CPU_HTAB]
    movz w21, #0x79B1
    movk w21, #0x9E37, lsl #16
    mul w21, w16, w21
    ldr w22, [x19, #CPU_HSHIFT]
    lsr w21, w21, w22
    ldr w23, [x19, #CPU_HMASK]
1:
    add x22, x17, x21, lsl #4
    ldr w24, [x22]
    sub w25, w24, w16
    cbz w25, 2f
    cbz w24, 3f
    add w21, w21, #1
    and w21, w21, w23
    b 1b
2:
    ldr w20, [x22, #4]
    ldr x17, [x22, #8]
    br x17
3:
    SAVE_GUEST
    mov x0, x19
    mov w1, w16
    bl br32_miss
    cmp x0, #1
    b.eq br32_leave
    mov x17, x0
    LOAD_GUEST
    br x17
    .size br32_dispatch, .-br32_dispatch

/* 翻訳できなかった命令: w16 = ゲストの番地 | T、w26 = IT の中か。bl で呼ばれる */
    .globl br32_fallback
    .type br32_fallback, %function
br32_fallback:
    SAVE_GUEST
    str x30, [x19, #CPU_SAVE_X30]
    mov x0, x19
    mov w1, w16
    mov w2, w26
    bl br32_fb
    cmp x0, #1
    b.eq br32_leave
    mov x17, x0
    LOAD_GUEST
    ldr x30, [x19, #CPU_SAVE_X30]
    cbz x17, 1f
    br x17
1:
    ret
    .size br32_fallback, .-br32_fallback

    .section .note.GNU-stack,"",%progbits
