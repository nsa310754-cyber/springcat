/*
 * arm32check: 32bit の ARM のプログラムを、この端末 (CPU と kernel) が動かせるかを確かめる、いちばん小さいプログラム。
 * 何も読み込まず、終了コード 42 で終わるだけ (libc も使わない)。
 * アプリは lib/arm64-v8a/libarm32check.so として持ち、実行して 42 が返れば「CPU と kernel は 32bit に対応」。
 * 32bit の命令が無い CPU や、32bit に対応していない kernel では、実行できない (Exec format error)。
 * ビルド: native/build-arm32check.sh
 */
    .text
    .arm
    .global _start
_start:
    mov r0, #42
    mov r7, #1      @ exit
    svc #0
