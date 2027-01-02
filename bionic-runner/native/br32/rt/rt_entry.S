/*
 * br32: Java (ART) から翻訳した部品の JNI の関数へ入る入口。
 *   生成した .so の Java_... は  x16 = 関数の情報 (br32_func_t) にして br32_jni_entry へ飛ぶ。
 *   RegisterNatives で登録したものは、下の踏み台 (x16 = 番号) から br32_jni_entry_rt へ。
 * レジスタの x0〜x7・d0〜d7 と、スタックの引数の場所を C (br32_jni_call) に渡し、戻り値も C が書く。
 */
    .text
    .p2align 4
    .hidden br32_jni_call_local

/* 並び: x[8] (0), d[8] (64), 呼んだ側の sp (128), 種類 (136)、全部で 144 + 16 (x29/x30) */
.macro JNI_COMMON kind
    stp x29, x30, [sp, #-160]!
    mov x29, sp
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    stp d0, d1, [sp, #80]
    stp d2, d3, [sp, #96]
    stp d4, d5, [sp, #112]
    stp d6, d7, [sp, #128]
    add x9, sp, #160
    str x9, [sp, #144]
    mov x0, x16
    add x1, sp, #16
    mov w2, #\kind
    bl br32_jni_call_local
    ldr x0, [sp, #16]
    ldr d0, [sp, #80]
    ldp x29, x30, [sp], #160
    ret
.endm

    .globl br32_jni_entry
    .type br32_jni_entry, %function
br32_jni_entry:
    JNI_COMMON 0
    .size br32_jni_entry, .-br32_jni_entry

    .globl br32_jni_entry_rt
    .type br32_jni_entry_rt, %function
br32_jni_entry_rt:
.Lentry_rt:
    JNI_COMMON 1
    .size br32_jni_entry_rt, .-br32_jni_entry_rt

/* 踏み台: 4096 個。どれも  w16 = 番号、共通の場所へ */
    .globl br32_tramp
    .type br32_tramp, %function
    .p2align 4
br32_tramp:
    .set i, 0
    .rept 4096
    movz w16, #i
    b .Lentry_rt     /* PLT を通ると x16 が変わるので、ここの名前へ直接 */
    .set i, i + 1
    .endr
    .size br32_tramp, .-br32_tramp
