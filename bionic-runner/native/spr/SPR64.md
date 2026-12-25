# SPR64 — Bionic Runner 独自の CPU

SPR64 は Bionic Runner のために作った、架空の 64bit CPU です。命令の形 (エンコード) も ELF の印
(e_machine = `0x5350`、"SP") も独自のものです。ただし **呼び出し規約とデータの形は Android の arm64
(AAPCS64) と同じ** にしてあります。そのため SPR64 のプログラムは、端末の bionic (Android の libc) の関数を
そのまま呼べます。逆に、glibc の Linux では動きません (「完全 bionic」)。

- 作る: `mkexe -t spr64 hello.c` → `hello.Self` (TCC に SPR64 のコード生成を足したもの。C だけ)
- 動かす: `./hello.Self` または `mkexe run hello.Self` (同梱の sprvm が 1 命令ずつ読んで動かす)

## ファイル

| ファイル | 中身 |
|---|---|
| `spr64-gen.c` | TCC のコード生成 (arm64-gen.c と同じ考え方で、命令だけ SPR64 にしたもの) |
| `spr64-link.c` | 再配置と PLT (リンク) |
| `patch-tcc.py` | 上の 2 つを TCC のソースに組み込む |
| `sprcrt1.c` | プログラムの入口 `_start` (`exit(main(argc, argv, envp))`) |
| `sprvm.c` | SPR64 のプログラムを動かすもの (64bit の ARM の Android 用) |
| `spr-atomic.h` | `__atomic_*` (stdatomic.h の中身) を sprvm・sprvm32 の側で用意するもの |

32bit 版の **SPR32** もあります (説明は [SPR32.md](SPR32.md))。

ビルドは `native/build-tcc.sh` (libtccspr64.so・libsprvm.so・補助の libtcc1.a・sprcrt1.o を作る)。

## データの形

LP64 (int 32bit、long・ポインタ 64bit)、リトルエンディアン、`char` は符号なし、`long double` は 128bit
(4 倍精度。計算は libtcc1 のソフトウェア)。構造体の並び・引数の渡し方・可変長引数 (`va_list`) は
arm64 と同じです。

## レジスタ

| 番号 | 用途 |
|---|---|
| r0–r7 | 引数・戻り値 (x0–x7 と同じ) |
| r8 | 大きな構造体を返す場所 |
| r9–r15 | 一時 |
| r16, r17 | 一時 (r17 は PLT が使う) |
| r18 | AT (アセンブラ用の一時。コード生成は割り当てない) |
| r19–r28 | 保存される (呼ばれた側が戻す) |
| r29 | フレームポインタ |
| r30 | 戻り先 (lr) |
| r31 | sp |
| v0–v31 | 浮動小数点 (128bit。v0–v7 は引数・戻り値、v8–v15 の下位 64bit は保存される) |

## 命令の形 (32bit、リトルエンディアン)

```
R 形: op[31:24] d[23:19] n[18:14] m[13:9] f[8:0]
I 形: op[31:24] d[23:19] n[18:14] imm[13:0]   (imm は符号付き)
B 形: op[31:24] imm[23:0]                      (imm は符号付き、4 バイト単位)
```

一部の命令は、後ろに 32bit の値が 1〜2 語続きます (LIW・LIZ・LI64・ADR・LDPC)。

## 命令

| op | 名前 | 意味 |
|---|---|---|
| 00 | TRAP | 止まる |
| 01 | NOP | 何もしない |
| 02 | B | pc += imm24×4 |
| 03 | BL | r30 = 次の命令、pc += imm24×4 |
| 04 | CB | 条件が合えば pc += imm14×4。n = 0:rd=0 1:rd≠0 2:(32bit)=0 3:(32bit)≠0 4:(32bit 符号付き)≤0 |
| 05 | BR | pc = rn |
| 06 | BLR | r30 = 次の命令、pc = rn |
| 07 | RET | pc = r30 |
| 10 | ALU | rd = rn ○ rm。f = 0 ADD 1 SUB 2 MUL 3 SDIV 4 UDIV 5 AND 6 OR 7 XOR 8 SHL 9 SHR 10 SAR 11 NEG 12 NOT。f の bit5 = 32bit (結果の上位は 0) |
| 11 | ADDI | rd = rn + imm14 |
| 12 | ADDIW | rd = (32bit)(rn + imm14) |
| 13 | SHI | 定数ぶんのシフト。f の bit0–5 = 量、bit6–7 = 0 SHL 1 SHR 2 SAR、bit8 = 32bit |
| 14 | EXT | 拡張。f = 0 sxtb 1 sxth 2 sxtw 3 uxtb 4 uxth 5 uxtw 6 sxtb(32bit) 7 sxth(32bit) |
| 15 | LI | rd = imm14 |
| 16 | LIW | rd = 次の語 (符号拡張) |
| 17 | LIZ | rd = 次の語 (ゼロ拡張) |
| 18 | LI64 | rd = 次の 2 語 (下位が先) |
| 19 | SETCC | rd = (rn ? rm) なら 1。f の bit0–3 = 条件 (arm64 と同じ番号: EQ 0 NE 1 HS 2 LO 3 HI 8 LS 9 GE 10 LT 11 GT 12 LE 13)、bit4 = 32bit、bit5 = 0 と比べる |
| 1A | FSETCC | 浮動小数点の比較。bit4 = double、bit5 = 0 と比べる。NaN のときは NE だけ真 |
| 20–26 | LDB LDBS LDH LDHS LDW LDWS LDD | rd = [rn + imm14] (S は符号拡張) |
| 28–2B | STB STH STW STD | [rn + imm14] = rd |
| 2C–2E | FLDS FLDD FLDQ | vd = [rn + imm14] (32/64/128bit) |
| 30–32 | FSTS FSTD FSTQ | [rn + imm14] = vd |
| 40 | FALU | vd = vn ○ vm。f の bit0–2 = ADD SUB MUL DIV NEG、bit3 = double |
| 41 | FMOV | vd = vn (128bit) |
| 42 | FCVT | f = 0: float→double、1: double→float |
| 43 | SCVTF | 整数→浮動小数点。bit0 = 符号なし、bit1 = 64bit の整数、bit2 = double へ |
| 44 | FCVTZ | 浮動小数点→整数 (0 の方へ切り捨て、範囲外は飽和、NaN は 0)。bit0 = 符号なし、bit1 = 64bit へ、bit2 = double から |
| 45 | VMOVX | rd = vn の 64bit の f 番目 |
| 50 | ADR | rd = (次の語の場所) + 次の語 (符号付き) |
| 51 | LDPC | rd = 8 バイト [(次の語の場所) + 次の語] (GOT を読む) |

0 で割ると結果は 0 (arm64 と同じ)。

## ELF

- e_machine = 0x5350、ELFCLASS64、PIE (ET_DYN)、PT_INTERP = `/system/bin/sprvm64` (印。実際は使わない)
- 再配置の番号は AArch64 のものを借りています: `R_AARCH64_ABS64` (257)・`GLOB_DAT` (1025)・`JUMP_SLOT` (1026)・
  `RELATIVE` (1027)。リンクの途中では CALL26/JUMP26 (B・BL の imm24)、ADR_GOT_PAGE (LDPC の語 = GOT − 語の場所)、
  PREL32 (値 − 場所) を使います
- PLT の 1 つ分 (16 バイト): `LDPC r17, GOT の場所` / `BR r17` / `NOP`

## sprvm の動き

1. ELF を読み込み、再配置をする。足りない関数は端末の bionic から `dlsym` で探し、本物の場所を GOT に入れる
   (libm・libz・liblog・libandroid は先に開いておく)
2. SPR64 の命令は「実行できない」メモリに置く。命令は 1 つずつ読んで実行する
3. 飛び先が SPR64 の命令の外なら、bionic の関数。レジスタ (x0–x8・q0–q7) とスタックの頭 256 バイトを
   そのまま渡して本物を呼ぶ
4. bionic が SPR64 の関数を呼ぶと (qsort の比べる関数・pthread_create・atexit・signal など)、実行できない
   メモリなので止まる (SIGSEGV)。それを受けて SPR64 の関数として動かし、結果を返す
5. setjmp・longjmp・sigsetjmp・siglongjmp・vfork は sprvm の中のものを使う (atexit・pthread_atfork も)
6. `__atomic_load_4` などの `__atomic_*` (stdatomic.h が使う) は sprvm の中のもの (spr-atomic.h) を使う。
   TCC の libtcc1 にある版は arm64 の命令を直に書いているため、SPR64 の libtcc1.a には入れていない
7. `DT_INIT_ARRAY` を動かしてから `_start` を呼ぶ。`DT_FINI_ARRAY` は終わるとき

## できないこと

- C++ (TCC が C だけのため)
- インラインアセンブラ (`asm`)、`__builtin_return_address` など一部の組み込み関数
- 信号の処理や qsort の比べる関数などから longjmp で外へ抜けると、動きはするが、sprvm の中の途中の処理
  (bionic の関数の呼び出し) が片付かずに残る (何度も繰り返すと sprvm のスタックを使い切ることがある)
- 速さは、命令を 1 つずつ読むので、直接動かすより数十倍遅い
