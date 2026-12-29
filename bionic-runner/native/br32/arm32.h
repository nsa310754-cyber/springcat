/*
 * br32: 32bit の ARM (armeabi-v7a) の部品 (.so) を、64bit の ARM (arm64-v8a) で動かすための翻訳の仕組み。
 * このファイルは、32bit の ARM の命令 (A32 と Thumb-2) を読み解いた結果の形 (insn) と、読み解く関数。
 * 読み解いた結果は、翻訳 (xlate.c) と、翻訳できなかったところを動かす仮想 CPU (interp.c) の両方が使う。
 */
#ifndef BR32_ARM32_H
#define BR32_ARM32_H

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int32_t s32;
typedef int64_t s64;

/* 命令の種類 */
enum {
    OP_UNDEF = 0,   /* 読み解けない (未定義・未対応) */
    /* データ処理 (オペランド 2 は op2) */
    OP_AND, OP_EOR, OP_SUB, OP_RSB, OP_ADD, OP_ADC, OP_SBC, OP_RSC,
    OP_TST, OP_TEQ, OP_CMP, OP_CMN, OP_ORR, OP_MOV, OP_BIC, OP_MVN, OP_ORN,
    /* 掛け算・割り算 */
    OP_MUL, OP_MLA, OP_MLS, OP_UMULL, OP_UMLAL, OP_SMULL, OP_SMLAL, OP_UMAAL,
    OP_SDIV, OP_UDIV,
    OP_SMULXY,      /* smulbb など: x = imm&1 (rn の上), y = imm>>1&1 (rm の上) */
    OP_SMLAXY,      /* smlabb など */
    OP_SMULWY, OP_SMLAWY,
    OP_SMMUL, OP_SMMLA, OP_SMMLS, /* imm=1 なら丸める (R) */
    OP_SMUAD, OP_SMUSD, OP_SMLAD, OP_SMLSD, /* imm=1 なら rm の上下を入れ替える (X) */
    OP_SMLALXY, OP_SMLALD, OP_SMLSLD,
    OP_USAD8, OP_USADA8,
    /* ビットの操作 */
    OP_CLZ, OP_RBIT, OP_REV, OP_REV16, OP_REVSH,
    OP_SXTB, OP_SXTH, OP_UXTB, OP_UXTH, OP_SXTB16, OP_UXTB16, /* rn != 15 なら足す (xtab)。imm = 回転 */
    OP_UBFX, OP_SBFX, OP_BFI, OP_BFC,   /* imm = lsb, imm2 = 幅 */
    OP_MOVW, OP_MOVT,
    OP_SSAT, OP_USAT, OP_SSAT16, OP_USAT16, /* imm2 = 飽和のビット数 */
    OP_QADD, OP_QSUB, OP_QDADD, OP_QDSUB,
    OP_PARALLEL,    /* uadd8 など: imm = 種類 (prefix<<3 | op) */
    OP_SEL, OP_PKH, /* pkhbt (imm2=0)・pkhtb (imm2=1)、シフトは op2 */
    /* 読み書き */
    OP_LDR, OP_STR,     /* size = 1・2・4、sign、addr */
    OP_LDRD, OP_STRD,   /* rd, rd2 */
    OP_LDM, OP_STM,     /* rn, list, mode (IA=0,IB=1,DA=2,DB=3), wback */
    OP_LDREX, OP_STREX, /* size 1・2・4・8 (8 なら rd2)、strex の結果は rs */
    OP_CLREX, OP_BARRIER, OP_NOP, OP_PLD,
    OP_SWP,             /* size 1・4: rd = [rn]、[rn] = rm */
    /* 分岐 */
    OP_B,               /* 飛び先 target */
    OP_BL,              /* 飛び先 target、tmode = 飛び先が Thumb か */
    OP_BX, OP_BLX_REG,  /* rm */
    OP_CBZ, OP_CBNZ,    /* rn, target */
    OP_TBB, OP_TBH,     /* rn, rm */
    OP_IT,              /* imm = firstcond<<4 | mask */
    /* そのほか */
    OP_MRS, OP_MSR,     /* APSR だけ。msr は imm2 = 書くマスク (bit3: nzcvq, bit2: ge)、op2 */
    OP_MRC,             /* rd = p15 の TPIDRURO など。imm = (opc1<<12)|(crn<<8)|(crm<<4)|opc2 */
    OP_MCR,
    OP_SVC, OP_BKPT, OP_UDF,
    /* VFP (浮動小数点) */
    OP_VLDR, OP_VSTR,       /* vd (dbl なら D、でなければ S の番号)、rn、imm (符号付き) */
    OP_VLDM, OP_VSTM,       /* vd, imm = 個数, rn, mode, wback */
    OP_VMOV_RS, OP_VMOV_SR, /* vmov rd, sN / vmov sN, rd */
    OP_VMOV_RRD, OP_VMOV_DRR, /* vmov rd, rd2, dM / vmov dM, rd, rd2 */
    OP_VMOV_RRSS, OP_VMOV_SSRR, /* vmov rd, rd2, sM, sM+1 / 逆 */
    OP_VMOV_SCALAR_TO_R, OP_VMOV_R_TO_SCALAR, /* .32 だけ: imm = 何番目 */
    OP_VMRS, OP_VMSR,       /* rd (15 なら APSR_nzcv) */
    OP_VFP,                 /* 浮動小数点の計算: vop の種類 */
    OP_NEON,                /* NEON (読み解いた中身は neon) */
    OP_COUNT
};

/* VFP の計算の種類 */
enum {
    V_MLA, V_MLS, V_NMLS, V_NMLA, V_MUL, V_NMUL, V_ADD, V_SUB, V_DIV,
    V_FMA, V_FMS, V_FNMA, V_FNMS,
    V_MOVI, V_MOV, V_ABS, V_NEG, V_SQRT,
    V_CMP, V_CMPE, V_CMPZ, V_CMPEZ,
    V_CVT_DS,      /* 単精度 ↔ 倍精度 (dbl は「元」が倍精度か) */
    V_CVT_FI,      /* 整数 → 浮動小数点 (imm=1 なら符号付き) */
    V_CVT_IF,      /* 浮動小数点 → 整数 (imm bit0 = 符号付き、bit1 = 0 方向へ丸める) */
    V_CVT_FX,      /* 固定小数点との変換 (imm = 小数のビット数、imm2 = 種類) */
    V_CVT_HS       /* 半精度 (imm bit0 = to half, bit1 = top) */
};

/* シフトの種類 */
enum { SH_LSL = 0, SH_LSR = 1, SH_ASR = 2, SH_ROR = 3, SH_RRX = 4 };

/* オペランド 2 の形 */
enum { O_IMM = 0, O_REG = 1, O_REGREG = 2 };

typedef struct {
    u8 kind;    /* O_IMM・O_REG (imm でシフト)・O_REGREG (rs でシフト) */
    u8 rm, rs, shtype, shamt;
    s8 carry;   /* O_IMM のとき、C フラグに入れる値 (-1 なら変えない) */
    u32 imm;
} op2_t;

/* 読み書きの番地の作り方 */
typedef struct {
    u8 rn;
    u8 reg;     /* 1 なら rm (シフト付き)、0 なら imm */
    u8 rm, shtype, shamt;
    u8 pre, up, wback;
    u32 imm;
} addr_t;

/* NEON の命令 */
typedef struct {
    u16 kind;       /* 種類 (neon.c の N_...) */
    u8 q;           /* 1 なら Q (128bit) */
    u8 size;        /* 要素の大きさ 0=8,1=16,2=32,3=64 */
    u8 u;           /* 符号なし */
    u8 d, n, m;     /* D レジスタの番号 (Q なら偶数) */
    u8 flt;         /* 浮動小数点 */
    u8 imm8;
    u32 imm;        /* 即値 (vmov など)・シフトの量 */
    /* 読み書き */
    u8 rn, rm, regs, index, align, ltype;
} neon_t;

typedef struct insn {
    u32 addr;       /* 命令の番地 (リンク時の番地) */
    u8 len;         /* 2 か 4 */
    u8 thumb;
    u8 cond;        /* 0〜14 (14 = いつも)。IT の中の命令にも入れる */
    u16 op;
    u8 s;           /* フラグを変える */
    u8 rd, rd2, rn, rm, rs, ra;
    u8 size, sign;
    u8 mode, wback;
    u16 list;
    u8 tmode;       /* 分岐の先が Thumb か */
    u8 dbl;         /* VFP: 倍精度 */
    u8 vop;         /* VFP の計算の種類 */
    u8 vd, vn, vm;  /* VFP のレジスタ (dbl なら D の番号、でなければ S の番号) */
    u8 in_it;       /* IT の中 (Thumb の 16bit 命令はフラグを変えない) */
    u8 imm2;
    u32 imm;
    u32 target;     /* 分岐の先 (Thumb なら下の 1bit は付けない) */
    op2_t o;
    addr_t a;
    neon_t nn;
} insn_t;

/* ARM (A32) の命令を読み解く。w は命令の 4 バイト、addr は番地 */
void dec_arm(u32 w, u32 addr, insn_t *in);
/* Thumb の命令を読み解く。h1, h2 は 2 バイトずつ (16bit 命令なら h2 は使わない) */
void dec_thumb(u16 h1, u16 h2, u32 addr, insn_t *in);
/* Thumb の命令が 32bit か */
static inline int thumb32(u16 h1) { return (h1 >> 11) >= 0x1d; }
/* 命令の名前 (記録用) */
const char *op_name(int op);
/* NEON の命令を読み解く (ARM の形の 32bit で。Thumb のものは並べ替えてから) */
void dec_neon(u32 w, insn_t *in);
void dec_vfp(u32 w, insn_t *in);

#endif
