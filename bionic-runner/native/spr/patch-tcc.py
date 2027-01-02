#!/usr/bin/env python3
"""TCC (tinycc 6a24b762) に SPR64 か SPR32 の出力を足す。

使い方: patch-tcc.py <tinycc のフォルダ> [spr64|spr32]   (既定は spr64)

SPR64 は呼び出し規約・データの形が arm64 と同じなので、TCC の中では TCC_TARGET_ARM64 として扱い
(va_list の形・long double・char の符号など)、コード生成とリンクだけを spr64-gen.c・spr64-link.c に
差し替える。SPR32 は 32bit の ARM (armeabi-v7a) と同じなので、TCC_TARGET_ARM (EABI・VFP) として扱い、
spr32-gen.c・spr32-link.c に差し替える。どちらも加えて:
  - 端末の上で作ったものをその場で動かす (tcc -run) は使わない (TCC_IS_NATIVE を外す)
  - 見つからない関数・変数は、エラーにせず「動かすとき (sprvm) に bionic から探す」ものとして残す
"""
import os
import shutil
import sys

src = sys.argv[1]
target = sys.argv[2] if len(sys.argv) > 2 else 'spr64'
if target not in ('spr64', 'spr32'):
    sys.exit('形式は spr64 か spr32 です: ' + target)
here = os.path.dirname(os.path.abspath(__file__))
for f in (target + '-gen.c', target + '-link.c'):
    shutil.copy(os.path.join(here, f), os.path.join(src, f))


def edit(name, old, new, count=1):
    p = os.path.join(src, name)
    s = open(p).read()
    if s.count(old) != count:
        sys.exit('%s: 置き換える場所が %d か所 (期待 %d): %r' % (name, s.count(old), count, old[:60]))
    open(p, 'w').write(s.replace(old, new))


if target == 'spr64':
    edit('tcc.h', '#elif defined TCC_TARGET_ARM64\n# include "arm64-gen.c"',
         '#elif defined TCC_TARGET_SPR64\n# include "spr64-gen.c"\n# include "spr64-link.c"\n'
         '# include "arm-asm.c"\n#elif defined TCC_TARGET_ARM64\n# include "arm64-gen.c"')
    edit('libtcc.c', '#elif defined(TCC_TARGET_ARM64)\n#include "arm64-gen.c"',
         '#elif defined(TCC_TARGET_SPR64)\n#include "spr64-gen.c"\n#include "spr64-link.c"\n'
         '#include "arm-asm.c"\n#elif defined(TCC_TARGET_ARM64)\n#include "arm64-gen.c"')
    edit('tcc.h', '# elif defined __aarch64__ && defined TCC_TARGET_ARM64\n#  define TCC_IS_NATIVE',
         '# elif defined __aarch64__ && defined TCC_TARGET_ARM64 && !defined TCC_TARGET_SPR64\n'
         '#  define TCC_IS_NATIVE')
    edit('tcc.c', '#elif defined TCC_TARGET_ARM64\n        "AArch64"',
         '#elif defined TCC_TARGET_SPR64\n        "SPR64"\n#elif defined TCC_TARGET_ARM64\n        "AArch64"')
else:
    edit('tcc.h', '#elif defined TCC_TARGET_ARM\n# include "arm-gen.c"\n# include "arm-link.c"',
         '#elif defined TCC_TARGET_SPR32\n# include "spr32-gen.c"\n# include "spr32-link.c"\n'
         '# include "arm-asm.c"\n#elif defined TCC_TARGET_ARM\n# include "arm-gen.c"\n# include "arm-link.c"')
    edit('libtcc.c', '#elif defined(TCC_TARGET_ARM)\n#include "arm-gen.c"\n#include "arm-link.c"',
         '#elif defined(TCC_TARGET_SPR32)\n#include "spr32-gen.c"\n#include "spr32-link.c"\n'
         '#include "arm-asm.c"\n#elif defined(TCC_TARGET_ARM)\n#include "arm-gen.c"\n#include "arm-link.c"')
    edit('tcc.h', '# elif defined __arm__ && defined TCC_TARGET_ARM\n#  define TCC_IS_NATIVE',
         '# elif defined __arm__ && defined TCC_TARGET_ARM && !defined TCC_TARGET_SPR32\n'
         '#  define TCC_IS_NATIVE')
    edit('tcc.c', '#elif defined TCC_TARGET_ARM\n        "ARM"',
         '#elif defined TCC_TARGET_SPR32\n        "SPR32"\n#elif defined TCC_TARGET_ARM\n        "ARM"')
    # long long の割り算・余りは、ARM の EABI 用の関数 (__aeabi_ldivmod。4 つのレジスタで返す) ではなく
    # 普通の C の関数 (__divdi3 など、libtcc1) で求める
    edit('tcctok.h', '#if defined TCC_TARGET_ARM\n# ifdef TCC_ARM_EABI\n',
         '#if defined TCC_TARGET_ARM\n# ifdef TCC_ARM_EABI\n#  ifdef TCC_TARGET_SPR32\n'
         '     DEF(TOK___divdi3, "__divdi3")\n     DEF(TOK___moddi3, "__moddi3")\n'
         '     DEF(TOK___udivdi3, "__udivdi3")\n     DEF(TOK___umoddi3, "__umoddi3")\n#  endif\n')
    edit('tccgen.c', '#ifdef TCC_ARM_EABI\n        reg_iret = TREG_R2;',
         '#if defined TCC_ARM_EABI && !defined TCC_TARGET_SPR32\n        reg_iret = TREG_R2;')

    # long double (= double) の定数: TCC を動かす機械の long double が 8 バイトでないとき
    # (PC の 80bit・arm64 の 128bit)、中身をそのまま写すと壊れるので、double に直して書く
    edit('tccgen.c', """                else if (sizeof(double) == LDOUBLE_SIZE)
                    memcpy(ptr, &vtop->c.ld, LDOUBLE_SIZE);""", """                else if (sizeof(double) == LDOUBLE_SIZE) {
                    double d_ = (double)vtop->c.ld;
                    memcpy(ptr, &d_, LDOUBLE_SIZE);
                }""")

# 見つからない記号: SPR では、動かすときに sprvm が端末の bionic から探す
edit('tccelf.c', '''                if (ELFW(ST_BIND)(sym->st_info) == STB_WEAK ||
                    !strcmp(name, "_fp_hw")) {
                } else {
                    tcc_error_noabort("undefined symbol '%s'", name);
                }''', '''                if (ELFW(ST_BIND)(sym->st_info) == STB_WEAK ||
                    !strcmp(name, "_fp_hw")) {
                } else {
#if defined TCC_TARGET_SPR64 || defined TCC_TARGET_SPR32
                    int dynindex = put_elf_sym(s1->dynsym, 0, 0,
                                     ELFW(ST_INFO)(STB_GLOBAL, STT_FUNC), 0, 0, name);
                    int index = sym - (ElfW(Sym) *) symtab_section->data;
                    get_sym_attr(s1, index, 1)->dyn_index = dynindex;
#else
                    tcc_error_noabort("undefined symbol '%s'", name);
#endif
                }''')
print(target.upper(), 'を足しました:', src)
