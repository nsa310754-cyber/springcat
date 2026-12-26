/* machorun の部分どうしのつなぎ */
#ifndef MACHORUN_H
#define MACHORUN_H
#include <stddef.h>
#include <stdint.h>

/* C++ (machorun_cxx.c) */
void *cxx_lookup(const char *name, int *found);
int cxx_register_unwind(uintptr_t base, const uint8_t *ui, uint64_t ui_size, const uint8_t *eh, uint64_t eh_size);
void cxx_setup_tlv(const uint8_t *tmpl, size_t size, uint8_t *descs, size_t dsize);

/* POSIX の残り (machorun_posix.c) */
void *posix_lookup(const char *name, int *found);
const char *machorun_progname(void);
int machorun_oflags(int mac_flags);

/* Mac の部品の一部 (machorun_fw.c): Security・CommonCrypto・CoreGraphics・CoreFoundation・zlib */
void *fw_lookup(const char *name, int *found);

#endif
