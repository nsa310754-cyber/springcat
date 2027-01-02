# SPR32 — SPR64 の 32bit 版

SPR32 は [SPR64](SPR64.md) の 32bit 版です。レジスタは 32bit、ELF は ELFCLASS32 で、印は
e_machine = `0x5351` ("SQ") です。**呼び出し規約とデータの形は 32bit の ARM の Android (armeabi-v7a、
AAPCS の softfp) と同じ** にしてあり、端末の **32bit の bionic** の関数をそのまま呼びます。

- 作る: `mkexe -t spr32 hello.c` → `hello.Self32`
- 動かす: `./hello.Self32` または `mkexe run hello.Self32` (同梱の sprvm32 が 1 命令ずつ読んで動かす)
- **32bit のプログラムを動かせる端末だけ** で動きます (/system/bin/linker がある端末)。64bit 専用の端末
  (最近の Pixel など) では動かないので、SPR64 を使ってください

## ファイル

| ファイル | 中身 |
|---|---|
| `spr32-gen.c` | TCC のコード生成 (arm-gen.c と同じ考え方で、命令だけ SPR32 にしたもの) |
| `spr32-link.c` | 再配置と PLT (リンク) |
| `spr32-rt.c` | 補助の関数 (long long の割り算・シフト、整数と浮動小数点の変換、`__aeabi_memcpy` など)。libtcc1.a に入る |
| `sprvm32.c` | SPR32 のプログラムを動かすもの (32bit の ARM の Android 用、ARM 命令でビルド) |
| `patch-tcc.py` | `patch-tcc.py ソース spr32` で TCC に組み込む (TCC の中では ARM の EABI・VFP として扱う) |

入口 (`sprcrt1.c`) と `__atomic_*` (`spr-atomic.h`) は SPR64 と同じものです。

## データの形

ILP32 (int・long・ポインタ 32bit)、`long long` 64bit、リトルエンディアン、`char` は符号なし、
`long double` は `double` と同じ 64bit。構造体の並び・引数の渡し方 (r0–r3 とスタック、`double` と
`long long` は偶数番から)・浮動小数点の受け渡し (softfp: 整数のレジスタで渡す) は armeabi-v7a と同じです。

## レジスタ

| 番号 | 用途 |
|---|---|
| r0–r3 | 引数・戻り値 |
| r4–r10 | 保存される |
| r11 | フレームポインタ |
| r12 | 一時 (ip。PLT が使う) |
| r14 | 戻り先 (lr) |
| r18 | AT (アセンブラ用の一時) |
| r31 | sp |
| v0–v15 | 浮動小数点 (64bit。v8–v15 は保存される) |

状態の印 NZCV があり、意味は ARM と同じです。条件の番号も ARM と同じ (EQ=0 … LE=13、AL=14)。

## 命令

命令の形 (R 形・I 形・B 形) は SPR64 と同じです。主なもの:

| op | 名前 | 意味 |
|---|---|---|
| 02 / 03 | B / BL | pc += imm24×4 (BL は r14 に戻り先) |
| 04 | CB | 条件の印で分かれる |
| 05 / 06 / 07 | BR / BLR / RET | レジスタの場所へ飛ぶ・呼ぶ・戻る |
| 08 | BCC | d = 条件、imm14 語だけ飛ぶ |
| 10 | ALU | f: 0 ADD 1 SUB 2 MUL 3 SDIV 4 UDIV 5 AND 6 OR 7 XOR 8 SHL 9 SHR 10 SAR 11 NEG 12 NOT 13 MULHU 14 ADDS 15 ADC 16 SUBS 17 SBC |
| 11 | ADDI | d = n + imm14 |
| 13 | SHI | 定数でシフト (f の下 5bit = 量、bit6–7 = 種類) |
| 14 | EXT | 符号・ゼロ拡張 |
| 15 / 16 | LI / LIW | 定数を入れる (LIW は次の 1 語) |
| 1b | CSET | 条件が成り立てば 1 |
| 1c | FCMP | 浮動小数点の比較 (結果は ARM の VFP と同じ NZCV) |
| 20–24 | LDB LDBS LDH LDHS LDW | 読む |
| 28–2a | STB STH STW | 書く |
| 2c / 2d / 30 / 31 | FLDS FLDD FSTS FSTD | 浮動小数点の読み書き |
| 40–44 | FALU FMOV FCVT SCVTF FCVTZ | 浮動小数点の計算・変換 |
| 46 / 47 | VMOVW / VINSW | 浮動小数点のレジスタの半分 (32bit) と整数のレジスタの間で写す |
| 50 / 51 | ADR / LDPC | pc からの場所・pc からの場所にある語を読む |

## ELF

- e_machine = 0x5351、ELFCLASS32、PIE、PT_INTERP = `/system/bin/sprvm32` (印。実際は使わない)
- 再配置は REL 形式で、番号は ARM のものを借りています: `R_ARM_ABS32`・`REL32`・`GLOB_DAT`・`JUMP_SLOT`・
  `RELATIVE`。リンクの途中では CALL・JUMP24・PC24・PLT32 (B・BL の imm24)、GOT_PREL (LDPC の語) を使います
- PLT の 1 つ分: `LDPC r12, GOT の場所` / `BR r12` / `NOP`

## sprvm32 の動き

SPR64 の sprvm と同じです (読み込み・再配置・bionic の関数の呼び出し・SIGSEGV で SPR32 の関数へ戻る・
setjmp などは中のもの)。違うのは、sprvm32 自身が 32bit の ARM のプログラムで、端末の 32bit の bionic
(/system/lib) を読むことです。64bit の端末では、/root・/opt 用の補助も 32bit 版 (libbrpath32.so) を読ませます。

## できないこと

SPR64 と同じです (C++・インラインアセンブラ・一部の組み込み関数)。加えて、32bit のプログラムを
動かせない端末では動きません。
