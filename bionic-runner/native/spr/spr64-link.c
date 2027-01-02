/*
 * SPR64 のリンク (再配置) for TCC (Bionic Runner)
 *
 * 再配置の種類の番号は AArch64 のものを借りて、意味を SPR64 の命令に合わせている
 * (TCC の中の arm64 用の処理をそのまま使えるように)。番号と意味は native/spr/SPR64.md:
 *   R_AARCH64_ABS64 / ABS32 / RELATIVE / GLOB_DAT / JUMP_SLOT / COPY … そのまま
 *   R_AARCH64_CALL26 / JUMP26 … B / BL の 24bit (命令の数) の飛び先
 *   R_AARCH64_ADR_GOT_PAGE    … LDPC の 2 語目 (32bit): GOT の場所 - その語の場所
 *   R_AARCH64_PREL32          … 32bit: 飛び先 - その語の場所 (ADR の 2 語目にも使う)
 * Copying and distribution of this file, with or without modification, are permitted in any
 * medium without royalty provided the copyright notice and this notice are preserved.
 */
#ifdef TARGET_DEFS_ONLY

/* ELF の e_machine。SPR64 の印 ("SP") */
#define EM_SPR64 0x5350
#define EM_TCC_TARGET EM_SPR64

#define R_DATA_32  R_AARCH64_ABS32
#define R_DATA_PTR R_AARCH64_ABS64
#define R_JMP_SLOT R_AARCH64_JUMP_SLOT
#define R_GLOB_DAT R_AARCH64_GLOB_DAT
#define R_COPY     R_AARCH64_COPY
#define R_RELATIVE R_AARCH64_RELATIVE

#define R_NUM      R_AARCH64_NUM

#define ELF_START_ADDR 0x00400000
#define ELF_PAGE_SIZE 0x10000

#define PCRELATIVE_DLLPLT 1
#define RELOCATE_DLLPLT 1

#else /* !TARGET_DEFS_ONLY */

#include "tcc.h"

#ifdef NEED_RELOC_TYPE
int code_reloc (int reloc_type)
{
    switch (reloc_type) {
        case R_AARCH64_ABS32:
        case R_AARCH64_ABS64:
        case R_AARCH64_PREL32:
        case R_AARCH64_ADR_GOT_PAGE:
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_COPY:
            return 0;

        case R_AARCH64_JUMP26:
        case R_AARCH64_CALL26:
        case R_AARCH64_JUMP_SLOT:
            return 1;
    }
    return -1;
}

int gotplt_entry_type (int reloc_type)
{
    switch (reloc_type) {
        case R_AARCH64_PREL32:
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_JUMP_SLOT:
        case R_AARCH64_COPY:
            return NO_GOTPLT_ENTRY;

        case R_AARCH64_ABS32:
        case R_AARCH64_ABS64:
        case R_AARCH64_JUMP26:
        case R_AARCH64_CALL26:
            return AUTO_GOTPLT_ENTRY;

        case R_AARCH64_ADR_GOT_PAGE:
            return ALWAYS_GOTPLT_ENTRY;
    }
    return -1;
}

#ifdef NEED_BUILD_GOT
/* PLT の 1 つ分 (16 バイト): LDPC r17, [GOT の場所] (2 語) / BR r17 / NOP */
ST_FUNC unsigned create_plt_entry(TCCState *s1, unsigned got_offset, struct sym_attr *attr)
{
    Section *plt = s1->plt;
    uint8_t *p;
    unsigned plt_offset;

    if (plt->data_offset == 0)
        section_ptr_add(plt, 16);   /* 先頭 (遅延の解決は使わないので、止める命令だけ) */
    plt_offset = plt->data_offset;

    p = section_ptr_add(plt, 16);
    write32le(p, got_offset);
    write32le(p + 4, (uint64_t) got_offset >> 32);
    return plt_offset;
}

ST_FUNC void relocate_plt(TCCState *s1)
{
    uint8_t *p, *p_end;

    if (!s1->plt)
      return;

    p = s1->plt->data;
    p_end = p + s1->plt->data_offset;

    if (p < p_end) {
        uint64_t plt = s1->plt->sh_addr;
        uint64_t got = s1->got->sh_addr;
        write32le(p, 0);        /* TRAP */
        write32le(p + 4, 0);
        write32le(p + 8, 0);
        write32le(p + 12, 0);
        p += 16;
        while (p < p_end) {
            uint64_t pc = plt + (p - s1->plt->data);
            uint64_t addr = got + read64le(p);
            int64_t off = (int64_t)(addr - (pc + 4));
            if (off != (int32_t)off)
                tcc_error("Failed relocating PLT");
            write32le(p, (uint32_t)0x51 << 24 | 17 << 19);   /* LDPC r17 */
            write32le(p + 4, (uint32_t)off);
            write32le(p + 8, (uint32_t)0x05 << 24 | 17 << 14); /* BR r17 */
            write32le(p + 12, (uint32_t)0x01 << 24);           /* NOP */
            p += 16;
        }
    }

    if (s1->plt->reloc) {
        ElfW_Rel *rel;
        p = s1->got->data;
        for_each_elem(s1->plt->reloc, 0, rel, ElfW_Rel) {
            write64le(p + rel->r_offset, s1->plt->sh_addr);
        }
    }
}
#endif
#endif

void relocate(TCCState *s1, ElfW_Rel *rel, int type, unsigned char *ptr, addr_t addr, addr_t val)
{
    int sym_index = ELFW(R_SYM)(rel->r_info), esym_index;

    switch(type) {
        case R_AARCH64_ABS64:
            if ((s1->output_type & TCC_OUTPUT_DYN)) {
                esym_index = get_sym_attr(s1, sym_index, 0)->dyn_index;
                qrel->r_offset = rel->r_offset;
                if (esym_index) {
                    qrel->r_info = ELFW(R_INFO)(esym_index, R_AARCH64_ABS64);
                    qrel->r_addend = rel->r_addend;
                    qrel++;
                    break;
                } else {
                    qrel->r_info = ELFW(R_INFO)(0, R_AARCH64_RELATIVE);
                    qrel->r_addend = read64le(ptr) + val;
                    qrel++;
                }
            }
            add64le(ptr, val);
            return;
        case R_AARCH64_ABS32:
            if (s1->output_type & TCC_OUTPUT_DYN) {
                qrel->r_offset = rel->r_offset;
                qrel->r_info = ELFW(R_INFO)(0, R_AARCH64_RELATIVE);
                qrel->r_addend = (int)read32le(ptr) + val;
                qrel++;
            }
            add32le(ptr, val);
            return;
        case R_AARCH64_PREL32:
            if (s1->output_type == TCC_OUTPUT_DLL) {
                esym_index = get_sym_attr(s1, sym_index, 0)->dyn_index;
                if (esym_index) {
                    qrel->r_offset = rel->r_offset;
                    qrel->r_info = ELFW(R_INFO)(esym_index, R_AARCH64_PREL32);
                    qrel->r_addend = (int)read32le(ptr) + rel->r_addend;
                    qrel++;
                    break;
                }
            }
            write32le(ptr, val - addr);
            return;
        case R_AARCH64_JUMP26:
        case R_AARCH64_CALL26: {
            int64_t diff = (int64_t)(val - (addr)) ;
            if (diff < -((int64_t)1 << 25) || diff >= ((int64_t)1 << 25) || (diff & 3))
                tcc_error("SPR64 の B/BL の飛び先が遠すぎます (val=%lx, addr=%lx)",
                          (long)val, (long)addr);
            write32le(ptr, (uint32_t)(type == R_AARCH64_CALL26 ? 0x03 : 0x02) << 24 |
                           ((uint32_t)(diff >> 2) & 0xffffff));
            return;
        }
        case R_AARCH64_ADR_GOT_PAGE: {
            uint64_t got = s1->got->sh_addr + get_sym_attr(s1, sym_index, 0)->got_offset;
            int64_t off = (int64_t)(got - addr);
            if (off != (int32_t)off)
                tcc_error("SPR64 の GOT が遠すぎます");
            write32le(ptr, (uint32_t)off);
            return;
        }
        case R_AARCH64_COPY:
            return;
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_JUMP_SLOT:
            write64le(ptr, val - rel->r_addend);
            return;
        case R_AARCH64_RELATIVE:
            return;
        default:
            fprintf(stderr, "FIXME: handle reloc type %x at %x [%p] to %x\n",
                    type, (unsigned)addr, ptr, (unsigned)val);
            return;
    }
}

#endif /* !TARGET_DEFS_ONLY */
