/*
 * SPR32 のリンク (再配置) for TCC (Bionic Runner)
 *
 * 再配置の種類の番号は 32bit の ARM のものを借りて、意味を SPR32 の命令に合わせている
 * (TCC の中の ARM 用の処理をそのまま使えるように)。ARM と同じく、足す値は書く場所に入っている (REL)。
 *   R_ARM_ABS32 / REL32 / RELATIVE / GLOB_DAT / JUMP_SLOT / COPY … そのまま
 *   R_ARM_CALL / PC24 / JUMP24 / PLT32 … B / BL の 24bit (命令の数) の飛び先
 *   R_ARM_GOT_PREL                       … LDPC の 2 語目: GOT の場所 - その語の場所
 * 番号と意味は native/spr/SPR32.md。
 * Copying and distribution of this file, with or without modification, are permitted in any
 * medium without royalty provided the copyright notice and this notice are preserved.
 */
#ifdef TARGET_DEFS_ONLY

/* ELF の e_machine。SPR32 の印 */
#define EM_SPR32 0x5351
#define EM_TCC_TARGET EM_SPR32

#define R_DATA_32   R_ARM_ABS32
#define R_DATA_PTR  R_ARM_ABS32
#define R_JMP_SLOT  R_ARM_JUMP_SLOT
#define R_GLOB_DAT  R_ARM_GLOB_DAT
#define R_COPY      R_ARM_COPY
#define R_RELATIVE  R_ARM_RELATIVE

#define R_NUM       R_ARM_NUM

#define ELF_START_ADDR 0x00010000
#define ELF_PAGE_SIZE  0x10000

#define PCRELATIVE_DLLPLT 1
#define RELOCATE_DLLPLT 1

enum float_abi {
    ARM_SOFTFP_FLOAT,
    ARM_HARD_FLOAT,
};

#else /* !TARGET_DEFS_ONLY */

#include "tcc.h"

#ifdef NEED_RELOC_TYPE
int code_reloc (int reloc_type)
{
    switch (reloc_type) {
	case R_ARM_ABS32:
	case R_ARM_REL32:
	case R_ARM_GOT_PREL:
	case R_ARM_COPY:
	case R_ARM_GLOB_DAT:
	case R_ARM_NONE:
	case R_ARM_TARGET1:
            return 0;

        case R_ARM_PC24:
        case R_ARM_CALL:
	case R_ARM_JUMP24:
	case R_ARM_PLT32:
	case R_ARM_JUMP_SLOT:
            return 1;
    }
    return -1;
}

int gotplt_entry_type (int reloc_type)
{
    switch (reloc_type) {
	case R_ARM_NONE:
	case R_ARM_COPY:
	case R_ARM_GLOB_DAT:
	case R_ARM_JUMP_SLOT:
	case R_ARM_REL32:
            return NO_GOTPLT_ENTRY;

        case R_ARM_PC24:
        case R_ARM_CALL:
	case R_ARM_JUMP24:
	case R_ARM_PLT32:
	case R_ARM_ABS32:
	case R_ARM_TARGET1:
            return AUTO_GOTPLT_ENTRY;

	case R_ARM_GOT_PREL:
            return ALWAYS_GOTPLT_ENTRY;
    }
    return -1;
}

#ifdef NEED_BUILD_GOT
/* PLT の 1 つ分 (16 バイト): LDPC r12, [GOT の場所] (2 語) / BR r12 / NOP */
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
        uint32_t plt = s1->plt->sh_addr;
        uint32_t got = s1->got->sh_addr;
        write32le(p, 0);        /* TRAP */
        write32le(p + 4, 0);
        write32le(p + 8, 0);
        write32le(p + 12, 0);
        p += 16;
        while (p < p_end) {
            uint32_t pc = plt + (p - s1->plt->data);
            uint32_t addr = got + read32le(p);
            write32le(p, (uint32_t)0x51 << 24 | 12 << 19);    /* LDPC r12 */
            write32le(p + 4, addr - (pc + 4));
            write32le(p + 8, (uint32_t)0x05 << 24 | 12 << 14); /* BR r12 */
            write32le(p + 12, (uint32_t)0x01 << 24);           /* NOP */
            p += 16;
        }
    }

    if (s1->plt->reloc) {
        ElfW_Rel *rel;
        p = s1->got->data;
        for_each_elem(s1->plt->reloc, 0, rel, ElfW_Rel) {
            write32le(p + rel->r_offset, s1->plt->sh_addr);
        }
    }
}
#endif
#endif

void relocate(TCCState *s1, ElfW_Rel *rel, int type, unsigned char *ptr, addr_t addr, addr_t val)
{
    int sym_index = ELFW(R_SYM)(rel->r_info), esym_index;

    switch(type) {
        case R_ARM_PC24:
        case R_ARM_CALL:
        case R_ARM_JUMP24:
        case R_ARM_PLT32: {
            int32_t diff = (int32_t)(val - addr);
            if (diff < -(1 << 25) || diff >= (1 << 25) || (diff & 3))
                tcc_error("SPR32 の B/BL の飛び先が遠すぎます (val=%x, addr=%x)",
                          (unsigned)val, (unsigned)addr);
            write32le(ptr, (read32le(ptr) & 0xff000000) | ((uint32_t)(diff >> 2) & 0xffffff));
            return;
        }
        case R_ARM_ABS32:
        case R_ARM_TARGET1:
            if (s1->output_type & TCC_OUTPUT_DYN) {
                esym_index = get_sym_attr(s1, sym_index, 0)->dyn_index;
                qrel->r_offset = rel->r_offset;
                if (esym_index) {
                    qrel->r_info = ELFW(R_INFO)(esym_index, R_ARM_ABS32);
                    qrel++;
                    return;
                } else {
                    qrel->r_info = ELFW(R_INFO)(0, R_ARM_RELATIVE);
                    qrel++;
                }
            }
            *(int *)ptr += val;
            return;
        case R_ARM_REL32:
            *(int *)ptr += val - addr;
            return;
	case R_ARM_GOT_PREL:
            *(int *)ptr += s1->got->sh_addr +
			   get_sym_attr(s1, sym_index, 0)->got_offset -
			   addr;
            return;
        case R_ARM_COPY:
            return;
        case R_ARM_GLOB_DAT:
        case R_ARM_JUMP_SLOT:
            *(addr_t *)ptr = val;
            return;
        case R_ARM_NONE:
        case R_ARM_RELATIVE:
            return;
        default:
            fprintf(stderr,"FIXME: handle reloc type %d at %x [%p] to %x\n",
                type, (unsigned)addr, ptr, (unsigned)val);
            return;
    }
}

#endif /* !TARGET_DEFS_ONLY */
