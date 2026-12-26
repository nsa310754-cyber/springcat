/*
 * machorun 用の libc++ をビルドするときだけ使う: mbstate_t を Mac と同じ大きさ (128 バイト) にする。
 * (std::streampos・std::basic_filebuf などの中に入るので、大きさが違うと Mac のプログラムと合わない)
 * bionic の関数は最初の 8 バイトしか使わないので、大きくしても困らない。
 */
#pragma once
#include <sys/cdefs.h>
/* 名前も Mac と同じ __mbstate_t (C++ の関数の名前に入るため) */
typedef union __mbstate_t {
  unsigned char __seq[4];
  char __mbstate8[128];
  long long _mbstateL;
} __mbstate_t;
typedef __mbstate_t mbstate_t;
