#!/usr/bin/env python3
"""
ELF の DT_FLAGS_1 から DF_1_PIE (0x08000000) の印だけを外す。
Android 7・8 のローダはこの印を知らず、実行のたびに
"WARNING: linker: ...: unsupported flags DT_FLAGS_1=0x8000001" と出すため。
(Android 9 以降は印が無くても ET_DYN の実行ファイルとして同じに動く)
使い方: clear-pie-flag.py ファイル...
"""
import struct
import sys

DT_FLAGS_1 = 0x6ffffffb
DF_1_PIE = 0x08000000


def fix(path):
    b = bytearray(open(path, 'rb').read())
    if b[:4] != b'\x7fELF':
        raise SystemExit(path + ': ELF ではありません')
    is64 = b[4] == 2
    if is64:
        phoff, = struct.unpack_from('<Q', b, 32)
        phent, phnum = struct.unpack_from('<HH', b, 54)
    else:
        phoff, = struct.unpack_from('<I', b, 28)
        phent, phnum = struct.unpack_from('<HH', b, 42)
    for i in range(phnum):
        o = phoff + i * phent
        if struct.unpack_from('<I', b, o)[0] != 2:  # PT_DYNAMIC
            continue
        if is64:
            off, = struct.unpack_from('<Q', b, o + 8)
            size, = struct.unpack_from('<Q', b, o + 32)
            ent, fmt = 16, '<qQ'
        else:
            off, = struct.unpack_from('<I', b, o + 4)
            size, = struct.unpack_from('<I', b, o + 16)
            ent, fmt = 8, '<iI'
        for k in range(off, off + size, ent):
            tag, val = struct.unpack_from(fmt, b, k)
            if tag == 0:
                break
            if tag & 0xffffffff == DT_FLAGS_1 and val & DF_1_PIE:
                struct.pack_into(fmt, b, k, tag, val & ~DF_1_PIE)
                open(path, 'wb').write(b)
                return True
    return False


for p in sys.argv[1:]:
    print(p, '外しました' if fix(p) else '(そのまま)')
