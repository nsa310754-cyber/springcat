#!/usr/bin/env python3
"""TCC (tinycc 6a24b762) に SPR64 の出力を足す。使い方: patch-tcc.py <tinycc のフォルダ>

SPR64 は呼び出し規約・データの形が arm64 と同じなので、TCC の中では TCC_TARGET_ARM64 として扱い
(va_list の形・long double・char の符号など)、コード生成とリンクだけを spr64-gen.c・spr64-link.c に
差し替える。加えて:
  - 端末の上で作ったものをその場で動かす (tcc -run) は使わない (TCC_IS_NATIVE を外す)
  - 見つからない関数・変数は、エラーにせず「動かすとき (sprvm) に bionic から探す」ものとして残す
"""
import os
import shutil
import sys

src = sys.argv[1]
here = os.path.dirname(os.path.abspath(__file__))
for f in ('spr64-gen.c', 'spr64-link.c'):
    shutil.copy(os.path.join(here, f), os.path.join(src, f))


def edit(name, old, new, count=1):
    p = os.path.join(src, name)
    s = open(p).read()
    if s.count(old) != count:
        sys.exit('%s: 置き換える場所が %d か所 (期待 %d): %r' % (name, s.count(old), count, old[:60]))
    open(p, 'w').write(s.replace(old, new))


SPR_INC = ('#elif defined TCC_TARGET_SPR64\n# include "spr64-gen.c"\n# include "spr64-link.c"\n'
           '# include "arm-asm.c"\n#elif defined TCC_TARGET_ARM64\n# include "arm64-gen.c"')
edit('tcc.h', '#elif defined TCC_TARGET_ARM64\n# include "arm64-gen.c"', SPR_INC)
edit('libtcc.c', '#elif defined(TCC_TARGET_ARM64)\n#include "arm64-gen.c"',
     '#elif defined(TCC_TARGET_SPR64)\n#include "spr64-gen.c"\n#include "spr64-link.c"\n'
     '#include "arm-asm.c"\n#elif defined(TCC_TARGET_ARM64)\n#include "arm64-gen.c"')
edit('tcc.h', '# elif defined __aarch64__ && defined TCC_TARGET_ARM64\n#  define TCC_IS_NATIVE',
     '# elif defined __aarch64__ && defined TCC_TARGET_ARM64 && !defined TCC_TARGET_SPR64\n'
     '#  define TCC_IS_NATIVE')
edit('tcc.c', '#elif defined TCC_TARGET_ARM64\n        "AArch64"',
     '#elif defined TCC_TARGET_SPR64\n        "SPR64"\n#elif defined TCC_TARGET_ARM64\n        "AArch64"')
# 見つからない記号: SPR64 では、動かすときに sprvm が端末の bionic から探す
edit('tccelf.c', '''                if (ELFW(ST_BIND)(sym->st_info) == STB_WEAK ||
                    !strcmp(name, "_fp_hw")) {
                } else {
                    tcc_error_noabort("undefined symbol '%s'", name);
                }''', '''                if (ELFW(ST_BIND)(sym->st_info) == STB_WEAK ||
                    !strcmp(name, "_fp_hw")) {
                } else {
#ifdef TCC_TARGET_SPR64
                    int dynindex = put_elf_sym(s1->dynsym, 0, 0,
                                     ELFW(ST_INFO)(STB_GLOBAL, STT_FUNC), 0, 0, name);
                    int index = sym - (ElfW(Sym) *) symtab_section->data;
                    get_sym_attr(s1, index, 1)->dyn_index = dynindex;
#else
                    tcc_error_noabort("undefined symbol '%s'", name);
#endif
                }''')
print('SPR64 を足しました:', src)
