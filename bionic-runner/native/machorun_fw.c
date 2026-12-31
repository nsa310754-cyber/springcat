/*
 * machorun の「Mac の部品の一部」: 中身は Apple のものではなく、同じ働きをここで書いたもの。
 *
 * - Security.framework: 乱数 (SecRandomCopyBytes)。キーチェーン (SecItem…) は「使えません」の答えを返す
 * - CommonCrypto (libSystem の中): MD5・SHA-1・SHA-224/256/384/512・HMAC・乱数
 * - CoreGraphics: 画面の大きさを聞く関数、図形の計算 (CGRect・CGAffineTransform)、
 *   メモリの中の絵 (CGBitmapContext) への描画 (四角・線・円・弧・曲線・塗り・画像の貼り付け・なめらかな縁)、CGPath
 *   画面に窓を出すものは無い
 * - CoreText (machorun_ct.inc・machorun_font.inc): 端末のフォントで文字を描く・並べる・折り返す
 * - ImageIO (machorun_imageio.inc): PNG・JPEG・GIF・BMP・TIFF を読む・書く
 * - CoreFoundation (machorun_cf.inc): CFString・CFNumber・CFArray・CFDictionary・CFData・CFURL・CFAttributedString
 * - zlib (libz.1.dylib): Android の libz に、そのままつなぐ (中身の作りが同じ)
 */
#define _GNU_SOURCE
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "machorun.h"

#include "machorun_cf.inc"

NAME(cs_srgb, "kCGColorSpaceSRGB")
NAME(cs_generic_rgb, "kCGColorSpaceGenericRGB")
NAME(cs_linear_srgb, "kCGColorSpaceLinearSRGB")
NAME(cs_p3, "kCGColorSpaceDisplayP3")
NAME(cs_generic_gray, "kCGColorSpaceGenericGray")
NAME(cs_gray_gamma, "kCGColorSpaceGenericGrayGamma2_2")
NAME(cs_linear_gray, "kCGColorSpaceLinearGray")

/* ------------------------------------------------------------------ CommonCrypto: ハッシュ */

static uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }
static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }
static uint64_t ror64(uint64_t x, int n) { return x >> n | x << (64 - n); }
static uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t) be32(p) << 32 | be32(p + 4); }
static uint32_t le32(const uint8_t *p) { return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0]; }

/* Mac の CC_…_CTX と同じ大きさ以下になるように並べる */
struct md5 { uint32_t h[4]; uint64_t n; uint8_t buf[64]; };            /* 88 ≤ 92 */
struct sha1 { uint32_t h[5]; uint32_t pad; uint64_t n; uint8_t buf[64]; }; /* 96 ≤ 96 */
struct sha256 { uint32_t h[8]; uint64_t n; uint8_t buf[64]; };         /* 104 ≤ 104 */
struct sha512 { uint64_t h[8]; uint64_t n, pad; uint8_t buf[128]; };   /* 208 ≤ 208 */

static void md5_blk(void *s, const uint8_t *p) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int R[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint32_t *h = ((struct md5 *) s)->h, w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) w[i] = le32(p + i * 4);
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        uint32_t t = d;
        d = c;
        c = b;
        b = b + rol(a + f + K[i] + w[g], R[(i / 16) * 4 + (i & 3)]);
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}

static void sha1_blk(void *s, const uint8_t *p) {
    uint32_t *h = ((struct sha1 *) s)->h, w[80];
    for (int i = 0; i < 16; i++) w[i] = be32(p + i * 4);
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
        else { f = b ^ c ^ d; k = 0xca62c1d6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static void sha256_blk(void *s, const uint8_t *p) {
    uint32_t *h = ((struct sha256 *) s)->h, w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = be32(p + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, h, 32);
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25);
        uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22);
        uint32_t mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        memmove(v + 1, v, 7 * 4);
        v[4] += t1;
        v[0] = t1 + S0 + mj;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

static void sha512_blk(void *s, const uint8_t *p) {
    uint64_t *h = ((struct sha512 *) s)->h, w[80], v[8];
    for (int i = 0; i < 16; i++) w[i] = be64(p + i * 8);
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, h, 64);
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ror64(v[4], 14) ^ ror64(v[4], 18) ^ ror64(v[4], 41);
        uint64_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint64_t t1 = v[7] + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ror64(v[0], 28) ^ ror64(v[0], 34) ^ ror64(v[0], 39);
        uint64_t mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        memmove(v + 1, v, 7 * 8);
        v[4] += t1;
        v[0] = t1 + S0 + mj;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

/* どのハッシュにも使う、継ぎ足しと仕上げ */
static void h_update(void *st, uint8_t *buf, uint64_t *n, size_t bs, void (*blk)(void *, const uint8_t *),
                     const uint8_t *p, size_t len) {
    size_t have = (size_t) (*n % bs);
    *n += len;
    if (have) {
        size_t take = bs - have < len ? bs - have : len;
        memcpy(buf + have, p, take);
        p += take;
        len -= take;
        if (have + take < bs) return;
        blk(st, buf);
    }
    while (len >= bs) {
        blk(st, p);
        p += bs;
        len -= bs;
    }
    if (len) memcpy(buf, p, len);
}
static void h_final(void *st, uint8_t *buf, uint64_t *n, size_t bs, void (*blk)(void *, const uint8_t *), int le) {
    uint64_t bits = *n * 8;
    size_t lb = bs == 128 ? 16 : 8;
    uint8_t pad[144] = {0x80};
    size_t have = (size_t) (*n % bs);
    size_t padlen = (have < bs - lb) ? bs - lb - have : 2 * bs - lb - have;
    uint8_t len[16] = {0};
    for (int i = 0; i < 8; i++) {
        if (le) len[i] = (uint8_t) (bits >> (8 * i));
        else len[lb - 1 - i] = (uint8_t) (bits >> (8 * i));
    }
    uint64_t keep = *n;
    h_update(st, buf, n, bs, blk, pad, padlen);
    h_update(st, buf, n, bs, blk, len, lb);
    (void) keep;
}

static int sh_MD5_Init(struct md5 *c) {
    memset(c, 0, sizeof(*c));
    c->h[0] = 0x67452301; c->h[1] = 0xefcdab89; c->h[2] = 0x98badcfe; c->h[3] = 0x10325476;
    return 1;
}
static int sh_MD5_Update(struct md5 *c, const void *p, uint32_t n) { h_update(c, c->buf, &c->n, 64, md5_blk, p, n); return 1; }
static int sh_MD5_Final(uint8_t *md, struct md5 *c) {
    h_final(c, c->buf, &c->n, 64, md5_blk, 1);
    for (int i = 0; i < 16; i++) md[i] = (uint8_t) (c->h[i / 4] >> (8 * (i % 4)));
    return 1;
}
static uint8_t *sh_MD5(const void *p, uint32_t n, uint8_t *md) {
    struct md5 c; sh_MD5_Init(&c); sh_MD5_Update(&c, p, n); sh_MD5_Final(md, &c); return md;
}

static int sh_SHA1_Init(struct sha1 *c) {
    memset(c, 0, sizeof(*c));
    c->h[0] = 0x67452301; c->h[1] = 0xefcdab89; c->h[2] = 0x98badcfe; c->h[3] = 0x10325476; c->h[4] = 0xc3d2e1f0;
    return 1;
}
static int sh_SHA1_Update(struct sha1 *c, const void *p, uint32_t n) { h_update(c, c->buf, &c->n, 64, sha1_blk, p, n); return 1; }
static int sh_SHA1_Final(uint8_t *md, struct sha1 *c) {
    h_final(c, c->buf, &c->n, 64, sha1_blk, 0);
    for (int i = 0; i < 20; i++) md[i] = (uint8_t) (c->h[i / 4] >> (24 - 8 * (i % 4)));
    return 1;
}
static uint8_t *sh_SHA1(const void *p, uint32_t n, uint8_t *md) {
    struct sha1 c; sh_SHA1_Init(&c); sh_SHA1_Update(&c, p, n); sh_SHA1_Final(md, &c); return md;
}

static int sha256_init(struct sha256 *c, int is224) {
    static const uint32_t a[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    static const uint32_t b[8] = {0xc1059ed8, 0x367cd507, 0x3070dd17, 0xf70e5939, 0xffc00b31, 0x68581511, 0x64f98fa7, 0xbefa4fa4};
    memset(c, 0, sizeof(*c));
    memcpy(c->h, is224 ? b : a, 32);
    return 1;
}
static int sh_SHA256_Init(struct sha256 *c) { return sha256_init(c, 0); }
static int sh_SHA224_Init(struct sha256 *c) { return sha256_init(c, 1); }
static int sh_SHA256_Update(struct sha256 *c, const void *p, uint32_t n) { h_update(c, c->buf, &c->n, 64, sha256_blk, p, n); return 1; }
static int sha256_final(uint8_t *md, struct sha256 *c, int words) {
    h_final(c, c->buf, &c->n, 64, sha256_blk, 0);
    for (int i = 0; i < words * 4; i++) md[i] = (uint8_t) (c->h[i / 4] >> (24 - 8 * (i % 4)));
    return 1;
}
static int sh_SHA256_Final(uint8_t *md, struct sha256 *c) { return sha256_final(md, c, 8); }
static int sh_SHA224_Final(uint8_t *md, struct sha256 *c) { return sha256_final(md, c, 7); }
static uint8_t *sh_SHA256(const void *p, uint32_t n, uint8_t *md) {
    struct sha256 c; sh_SHA256_Init(&c); sh_SHA256_Update(&c, p, n); sh_SHA256_Final(md, &c); return md;
}
static uint8_t *sh_SHA224(const void *p, uint32_t n, uint8_t *md) {
    struct sha256 c; sh_SHA224_Init(&c); sh_SHA256_Update(&c, p, n); sh_SHA224_Final(md, &c); return md;
}

static int sha512_init(struct sha512 *c, int is384) {
    static const uint64_t a[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                  0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    static const uint64_t b[8] = {0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
                                  0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
    memset(c, 0, sizeof(*c));
    memcpy(c->h, is384 ? b : a, 64);
    return 1;
}
static int sh_SHA512_Init(struct sha512 *c) { return sha512_init(c, 0); }
static int sh_SHA384_Init(struct sha512 *c) { return sha512_init(c, 1); }
static int sh_SHA512_Update(struct sha512 *c, const void *p, uint64_t n) { h_update(c, c->buf, &c->n, 128, sha512_blk, p, (size_t) n); return 1; }
static int sha512_final(uint8_t *md, struct sha512 *c, int words) {
    h_final(c, c->buf, &c->n, 128, sha512_blk, 0);
    for (int i = 0; i < words * 8; i++) md[i] = (uint8_t) (c->h[i / 8] >> (56 - 8 * (i % 8)));
    return 1;
}
static int sh_SHA512_Final(uint8_t *md, struct sha512 *c) { return sha512_final(md, c, 8); }
static int sh_SHA384_Final(uint8_t *md, struct sha512 *c) { return sha512_final(md, c, 6); }
static uint8_t *sh_SHA512(const void *p, uint32_t n, uint8_t *md) {
    struct sha512 c; sh_SHA512_Init(&c); sh_SHA512_Update(&c, p, n); sh_SHA512_Final(md, &c); return md;
}
static uint8_t *sh_SHA384(const void *p, uint32_t n, uint8_t *md) {
    struct sha512 c; sh_SHA384_Init(&c); sh_SHA512_Update(&c, p, n); sh_SHA384_Final(md, &c); return md;
}

/* HMAC (CCHmac)。Mac の CCHmacContext は 384 バイト */
union hctx { struct md5 m; struct sha1 s1; struct sha256 s2; struct sha512 s5; };
struct hmac { int alg; int bs, ds; union hctx in; uint8_t okey[128]; };
_Static_assert(sizeof(struct hmac) <= 384, "CCHmacContext の大きさ");

static void hx_init(int alg, union hctx *c) {
    switch (alg) {
        case 0: sh_SHA1_Init(&c->s1); break;
        case 1: sh_MD5_Init(&c->m); break;
        case 2: sh_SHA256_Init(&c->s2); break;
        case 3: sh_SHA384_Init(&c->s5); break;
        case 4: sh_SHA512_Init(&c->s5); break;
        default: sh_SHA224_Init(&c->s2); break;
    }
}
static void hx_update(int alg, union hctx *c, const void *p, size_t n) {
    switch (alg) {
        case 0: h_update(c, c->s1.buf, &c->s1.n, 64, sha1_blk, p, n); break;
        case 1: h_update(c, c->m.buf, &c->m.n, 64, md5_blk, p, n); break;
        case 3: case 4: h_update(c, c->s5.buf, &c->s5.n, 128, sha512_blk, p, n); break;
        default: h_update(c, c->s2.buf, &c->s2.n, 64, sha256_blk, p, n); break;
    }
}
static void hx_final(int alg, union hctx *c, uint8_t *md) {
    switch (alg) {
        case 0: sh_SHA1_Final(md, &c->s1); break;
        case 1: sh_MD5_Final(md, &c->m); break;
        case 2: sh_SHA256_Final(md, &c->s2); break;
        case 3: sh_SHA384_Final(md, &c->s5); break;
        case 4: sh_SHA512_Final(md, &c->s5); break;
        default: sh_SHA224_Final(md, &c->s2); break;
    }
}
static void sh_CCHmacInit(struct hmac *h, uint32_t alg, const void *key, size_t klen) {
    static const int bs[6] = {64, 64, 64, 128, 128, 64}, ds[6] = {20, 16, 32, 48, 64, 28};
    if (alg > 5) alg = 2;
    h->alg = (int) alg;
    h->bs = bs[alg];
    h->ds = ds[alg];
    uint8_t k[128] = {0}, ik[128];
    if (klen > (size_t) h->bs) {
        union hctx t;
        hx_init(h->alg, &t);
        hx_update(h->alg, &t, key, klen);
        hx_final(h->alg, &t, k);
    } else if (klen) {
        memcpy(k, key, klen);
    }
    for (int i = 0; i < h->bs; i++) {
        ik[i] = k[i] ^ 0x36;
        h->okey[i] = k[i] ^ 0x5c;
    }
    hx_init(h->alg, &h->in);
    hx_update(h->alg, &h->in, ik, (size_t) h->bs);
}
static void sh_CCHmacUpdate(struct hmac *h, const void *p, size_t n) { hx_update(h->alg, &h->in, p, n); }
static void sh_CCHmacFinal(struct hmac *h, void *out) {
    uint8_t d[64];
    hx_final(h->alg, &h->in, d);
    union hctx o;
    hx_init(h->alg, &o);
    hx_update(h->alg, &o, h->okey, (size_t) h->bs);
    hx_update(h->alg, &o, d, (size_t) h->ds);
    hx_final(h->alg, &o, out);
}
static void sh_CCHmac(uint32_t alg, const void *key, size_t klen, const void *p, size_t n, void *out) {
    struct hmac h;
    sh_CCHmacInit(&h, alg, key, klen);
    sh_CCHmacUpdate(&h, p, n);
    sh_CCHmacFinal(&h, out);
}

static int sh_CCRandomGenerateBytes(void *b, size_t n) { arc4random_buf(b, n); return 0; }

/* ------------------------------------------------------------------ Security */

static void *kSecRandomDefault_v = NULL;
static int sh_SecRandomCopyBytes(void *rnd, size_t n, void *b) { (void) rnd; arc4random_buf(b, n); return 0; }
static void *sh_SecCopyErrorMessageString(int st, void *r) { (void) st; (void) r; return NULL; }
/* キーチェーンは無い: errSecNotAvailable */
static int sh_SecItem2(const void *a, void *b) { (void) a; (void) b; return -25291; }
static int sh_SecItem1(const void *a) { (void) a; return -25291; }

/* ------------------------------------------------------------------ CoreGraphics: 形の計算 */

typedef struct { double x, y; } CGPoint;
typedef struct { double w, h; } CGSize;
typedef struct { CGPoint o; CGSize s; } CGRect;
typedef struct { double a, b, c, d, tx, ty; } CGAT;

static CGAT at_identity = {1, 0, 0, 1, 0, 0};
static CGRect rect_zero = {{0, 0}, {0, 0}};
static CGRect rect_null = {{INFINITY, INFINITY}, {0, 0}};
static CGRect rect_inf = {{-DBL_MAX / 2, -DBL_MAX / 2}, {DBL_MAX, DBL_MAX}};
static CGPoint point_zero = {0, 0};
static CGSize size_zero = {0, 0};

static CGRect std_rect(CGRect r) {
    if (r.s.w < 0) { r.o.x += r.s.w; r.s.w = -r.s.w; }
    if (r.s.h < 0) { r.o.y += r.s.h; r.s.h = -r.s.h; }
    return r;
}
static int is_null(CGRect r) { return isinf(r.o.x) || isinf(r.o.y); }
static CGRect sh_CGRectStandardize(CGRect r) { return std_rect(r); }
static double sh_CGRectGetMinX(CGRect r) { return std_rect(r).o.x; }
static double sh_CGRectGetMinY(CGRect r) { return std_rect(r).o.y; }
static double sh_CGRectGetMaxX(CGRect r) { r = std_rect(r); return r.o.x + r.s.w; }
static double sh_CGRectGetMaxY(CGRect r) { r = std_rect(r); return r.o.y + r.s.h; }
static double sh_CGRectGetMidX(CGRect r) { r = std_rect(r); return r.o.x + r.s.w / 2; }
static double sh_CGRectGetMidY(CGRect r) { r = std_rect(r); return r.o.y + r.s.h / 2; }
static double sh_CGRectGetWidth(CGRect r) { return fabs(r.s.w); }
static double sh_CGRectGetHeight(CGRect r) { return fabs(r.s.h); }
static int sh_CGRectIsNull(CGRect r) { return is_null(r); }
static int sh_CGRectIsEmpty(CGRect r) { return is_null(r) || r.s.w == 0 || r.s.h == 0; }
static int sh_CGRectIsInfinite(CGRect r) { return r.s.w >= DBL_MAX && r.s.h >= DBL_MAX; }
static int sh_CGRectEqualToRect(CGRect a, CGRect b) {
    a = std_rect(a); b = std_rect(b);
    return a.o.x == b.o.x && a.o.y == b.o.y && a.s.w == b.s.w && a.s.h == b.s.h;
}
static int sh_CGPointEqualToPoint(CGPoint a, CGPoint b) { return a.x == b.x && a.y == b.y; }
static int sh_CGSizeEqualToSize(CGSize a, CGSize b) { return a.w == b.w && a.h == b.h; }
static CGRect sh_CGRectIntersection(CGRect a, CGRect b) {
    if (is_null(a) || is_null(b)) return rect_null;
    a = std_rect(a); b = std_rect(b);
    double x0 = fmax(a.o.x, b.o.x), y0 = fmax(a.o.y, b.o.y);
    double x1 = fmin(a.o.x + a.s.w, b.o.x + b.s.w), y1 = fmin(a.o.y + a.s.h, b.o.y + b.s.h);
    if (x1 < x0 || y1 < y0) return rect_null;
    CGRect r = {{x0, y0}, {x1 - x0, y1 - y0}};
    return r;
}
static int sh_CGRectIntersectsRect(CGRect a, CGRect b) {
    CGRect r = sh_CGRectIntersection(a, b);
    return !is_null(r) && r.s.w > 0 && r.s.h > 0;
}
static CGRect sh_CGRectUnion(CGRect a, CGRect b) {
    if (is_null(a)) return std_rect(b);
    if (is_null(b)) return std_rect(a);
    a = std_rect(a); b = std_rect(b);
    double x0 = fmin(a.o.x, b.o.x), y0 = fmin(a.o.y, b.o.y);
    double x1 = fmax(a.o.x + a.s.w, b.o.x + b.s.w), y1 = fmax(a.o.y + a.s.h, b.o.y + b.s.h);
    CGRect r = {{x0, y0}, {x1 - x0, y1 - y0}};
    return r;
}
static int sh_CGRectContainsPoint(CGRect r, CGPoint p) {
    r = std_rect(r);
    return !is_null(r) && p.x >= r.o.x && p.x < r.o.x + r.s.w && p.y >= r.o.y && p.y < r.o.y + r.s.h;
}
static int sh_CGRectContainsRect(CGRect a, CGRect b) { return sh_CGRectEqualToRect(sh_CGRectUnion(a, b), a); }
static CGRect sh_CGRectInset(CGRect r, double dx, double dy) {
    r = std_rect(r);
    r.o.x += dx; r.o.y += dy; r.s.w -= 2 * dx; r.s.h -= 2 * dy;
    return (r.s.w < 0 || r.s.h < 0) ? rect_null : r;
}
static CGRect sh_CGRectOffset(CGRect r, double dx, double dy) { r.o.x += dx; r.o.y += dy; return r; }
static CGRect sh_CGRectIntegral(CGRect r) {
    if (is_null(r)) return r;
    r = std_rect(r);
    double x0 = floor(r.o.x), y0 = floor(r.o.y), x1 = ceil(r.o.x + r.s.w), y1 = ceil(r.o.y + r.s.h);
    CGRect o = {{x0, y0}, {x1 - x0, y1 - y0}};
    return o;
}

static CGAT sh_ATMake(double a, double b, double c, double d, double tx, double ty) { CGAT t = {a, b, c, d, tx, ty}; return t; }
static CGAT sh_ATMakeTranslation(double x, double y) { CGAT t = {1, 0, 0, 1, x, y}; return t; }
static CGAT sh_ATMakeScale(double x, double y) { CGAT t = {x, 0, 0, y, 0, 0}; return t; }
static CGAT sh_ATMakeRotation(double r) { CGAT t = {cos(r), sin(r), -sin(r), cos(r), 0, 0}; return t; }
static CGAT at_concat(CGAT t1, CGAT t2) {
    CGAT r = {t1.a * t2.a + t1.b * t2.c, t1.a * t2.b + t1.b * t2.d, t1.c * t2.a + t1.d * t2.c, t1.c * t2.b + t1.d * t2.d,
              t1.tx * t2.a + t1.ty * t2.c + t2.tx, t1.tx * t2.b + t1.ty * t2.d + t2.ty};
    return r;
}
static CGAT sh_ATConcat(CGAT a, CGAT b) { return at_concat(a, b); }
static CGAT sh_ATTranslate(CGAT t, double x, double y) { return at_concat(sh_ATMakeTranslation(x, y), t); }
static CGAT sh_ATScale(CGAT t, double x, double y) { return at_concat(sh_ATMakeScale(x, y), t); }
static CGAT sh_ATRotate(CGAT t, double r) { return at_concat(sh_ATMakeRotation(r), t); }
static CGAT sh_ATInvert(CGAT t) {
    double det = t.a * t.d - t.b * t.c;
    if (det == 0) return t;
    CGAT r = {t.d / det, -t.b / det, -t.c / det, t.a / det, (t.c * t.ty - t.d * t.tx) / det, (t.b * t.tx - t.a * t.ty) / det};
    return r;
}
static int sh_ATIsIdentity(CGAT t) { return t.a == 1 && t.b == 0 && t.c == 0 && t.d == 1 && t.tx == 0 && t.ty == 0; }
static int sh_ATEqual(CGAT a, CGAT b) { return !memcmp(&a, &b, sizeof(a)); }
static CGPoint at_pt(CGAT t, double x, double y) { CGPoint p = {t.a * x + t.c * y + t.tx, t.b * x + t.d * y + t.ty}; return p; }
static CGPoint sh_PointApply(CGPoint p, CGAT t) { return at_pt(t, p.x, p.y); }
static CGSize sh_SizeApply(CGSize s, CGAT t) { CGSize r = {t.a * s.w + t.c * s.h, t.b * s.w + t.d * s.h}; return r; }
static CGRect sh_RectApply(CGRect r, CGAT t) {
    if (is_null(r)) return r;
    r = std_rect(r);
    CGPoint p[4] = {at_pt(t, r.o.x, r.o.y), at_pt(t, r.o.x + r.s.w, r.o.y), at_pt(t, r.o.x, r.o.y + r.s.h),
                    at_pt(t, r.o.x + r.s.w, r.o.y + r.s.h)};
    double x0 = p[0].x, x1 = p[0].x, y0 = p[0].y, y1 = p[0].y;
    for (int i = 1; i < 4; i++) {
        x0 = fmin(x0, p[i].x); x1 = fmax(x1, p[i].x); y0 = fmin(y0, p[i].y); y1 = fmax(y1, p[i].y);
    }
    CGRect o = {{x0, y0}, {x1 - x0, y1 - y0}};
    return o;
}

/* ------------------------------------------------------------------ CoreGraphics: 画面 (1 つだけ) */

static void screen_size(double *w, double *h) {
    *w = 1920;
    *h = 1080;
    const char *s = getenv("MACHORUN_SCREEN");
    int a, b;
    if (s && sscanf(s, "%dx%d", &a, &b) == 2 && a > 0 && b > 0) { *w = a; *h = b; }
}
static uint32_t sh_CGMainDisplayID(void) { return 1; }
static size_t sh_CGDisplayPixelsWide(uint32_t d) { (void) d; double w, h; screen_size(&w, &h); return (size_t) w; }
static size_t sh_CGDisplayPixelsHigh(uint32_t d) { (void) d; double w, h; screen_size(&w, &h); return (size_t) h; }
static CGRect sh_CGDisplayBounds(uint32_t d) {
    (void) d;
    double w, h;
    screen_size(&w, &h);
    CGRect r = {{0, 0}, {w, h}};
    return r;
}
static CGSize sh_CGDisplayScreenSize(uint32_t d) {
    (void) d;
    double w, h;
    screen_size(&w, &h);
    CGSize s = {w * 25.4 / 160, h * 25.4 / 160};
    return s;
}
static int sh_CGGetDisplayList(uint32_t max, uint32_t *ids, uint32_t *n) {
    if (ids && max > 0) ids[0] = 1;
    if (n) *n = ids ? (max > 0) : 1;
    return 0;
}
static int sh_CGDisplayIsMain(uint32_t d) { return d == 1; }
static int sh_CGDisplayIsActive(uint32_t d) { return d == 1; }

/* ------------------------------------------------------------------ CoreGraphics: 色 */

struct cgcs { struct cfhdr h; int n; };
struct cgcolor { struct cfhdr h; struct cgcs *cs; double c[5]; int n; };

static struct cgcs *cs_new(int n) { struct cgcs *s = cf_newt(sizeof(*s), NULL, T_CS); if (s) s->n = n; return s; }
static void *sh_CGColorSpaceCreateDeviceRGB(void) { return cs_new(3); }
static void *sh_CGColorSpaceCreateDeviceGray(void) { return cs_new(1); }
static void *sh_CGColorSpaceCreateWithName(const void *nm) {
    if (strstr(str_c(nm), "Gray")) return cs_new(1);
    return cs_new(3);
}
static size_t sh_CGColorSpaceGetNumberOfComponents(const struct cgcs *s) { return is_cf(s) ? (size_t) s->n : 3; }
static int sh_CGColorSpaceGetModel(const struct cgcs *s) { return is_cf(s) && s->n == 1 ? 0 : 1; }

static void color_fin(void *p) { sh_CFRelease(((struct cgcolor *) p)->cs); }
static struct cgcolor *color_new(int n, const double *c) {
    struct cgcolor *k = cf_newt(sizeof(*k), color_fin, T_COLOR);
    if (!k) return NULL;
    k->cs = cs_new(n);
    k->n = n + 1;
    memcpy(k->c, c, sizeof(double) * (size_t) (n + 1));
    return k;
}
static void *sh_CGColorCreate(const struct cgcs *s, const double *c) { return color_new(is_cf(s) ? s->n : 3, c); }
static void *sh_CGColorCreateGenericRGB(double r, double g, double b, double a) { double c[4] = {r, g, b, a}; return color_new(3, c); }
static void *sh_CGColorCreateGenericGray(double g, double a) { double c[2] = {g, a}; return color_new(1, c); }
static const double *sh_CGColorGetComponents(const struct cgcolor *k) { return is_cf(k) ? k->c : NULL; }
static size_t sh_CGColorGetNumberOfComponents(const struct cgcolor *k) { return is_cf(k) ? (size_t) k->n : 0; }
static double sh_CGColorGetAlpha(const struct cgcolor *k) { return is_cf(k) ? k->c[k->n - 1] : 1; }
static void *sh_CGColorGetColorSpace(const struct cgcolor *k) { return is_cf(k) ? k->cs : NULL; }
static void *sh_CGColorCreateCopyWithAlpha(const struct cgcolor *k, double a) {
    if (!is_cf(k)) return NULL;
    struct cgcolor *r = color_new(k->n - 1, k->c);
    if (r) r->c[r->n - 1] = a;
    return r;
}

/* ------------------------------------------------------------------ CoreGraphics: 絵 (ビットマップ) */

struct pix {
    uint8_t *data;
    size_t w, h, bpr;
    int bpp;     /* 1 (灰色) か 4 */
    int off[4];  /* r・g・b・a のバイトの位置 (a が -1 なら透明度なし) */
};

/* bitmapInfo から並びを決める。使えない形なら 0 */
static int pix_layout(struct pix *p, int ncomp, size_t bpc, size_t bpp, uint32_t info) {
    if (bpc != 8) return 0;
    uint32_t alpha = info & 0x1f, order = info & 0x7000;
    if (ncomp == 1) {
        if (bpp != 8 || (alpha != 0 && alpha != 7)) return 0;
        p->bpp = 1;
        p->off[0] = p->off[1] = p->off[2] = 0;
        p->off[3] = -1;
        return 1;
    }
    if (bpp != 32) return 0;
    p->bpp = 4;
    int first = alpha == 2 || alpha == 4 || alpha == 6;
    int o[4];
    if (first) { o[3] = 0; o[0] = 1; o[1] = 2; o[2] = 3; }
    else { o[0] = 0; o[1] = 1; o[2] = 2; o[3] = 3; }
    if (order == 0x2000) for (int i = 0; i < 4; i++) o[i] = 3 - o[i];
    if (alpha == 0 || alpha == 5 || alpha == 6) {
        /* 透明度なし (飛ばすバイトは 0xff にしておく) */
        p->off[0] = o[0]; p->off[1] = o[1]; p->off[2] = o[2]; p->off[3] = -1 - o[3];
    } else {
        memcpy(p->off, o, sizeof(o));
    }
    return 1;
}

/* (x, 行) の点に、色 c (r・g・b・a。0〜1) を重ねる。透明度ありは「前もって掛けた」形 */
static void pix_blend(struct pix *p, size_t x, size_t row, const double *c) {
    uint8_t *q = p->data + row * p->bpr + x * (size_t) p->bpp;
    double a = c[3];
    if (a <= 0) return;
    if (p->bpp == 1) {
        double v = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        q[0] = (uint8_t) lrint(v * 255 * a + q[0] * (1 - a));
        return;
    }
    if (p->off[3] >= 0) {
        for (int i = 0; i < 3; i++) q[p->off[i]] = (uint8_t) lrint(c[i] * a * 255 + q[p->off[i]] * (1 - a));
        q[p->off[3]] = (uint8_t) lrint(a * 255 + q[p->off[3]] * (1 - a));
    } else {
        for (int i = 0; i < 3; i++) q[p->off[i]] = (uint8_t) lrint(c[i] * 255 * a + q[p->off[i]] * (1 - a));
        q[-1 - p->off[3]] = 0xff;
    }
}
/* 点の色を読む (r・g・b・a、前もって掛けた形を戻す) */
static void pix_read(const struct pix *p, size_t x, size_t row, double *c) {
    const uint8_t *q = p->data + row * p->bpr + x * (size_t) p->bpp;
    if (p->bpp == 1) {
        c[0] = c[1] = c[2] = q[0] / 255.0;
        c[3] = 1;
        return;
    }
    double a = p->off[3] >= 0 ? q[p->off[3]] / 255.0 : 1;
    for (int i = 0; i < 3; i++) c[i] = a > 0 ? (q[p->off[i]] / 255.0) / (p->off[3] >= 0 ? a : 1) : 0;
    c[3] = a;
}

struct cgimage { struct cfhdr h; struct pix p; struct cgcs *cs; uint32_t info; void *provider; };
struct cgprov { struct cfhdr h; uint8_t *data; size_t len; void *info; void (*rel)(void *, const void *, size_t); int own; };

static void prov_fin(void *o) {
    struct cgprov *p = o;
    if (p->rel) p->rel(p->info, p->data, p->len);
    if (p->own) free(p->data);
}
static void *sh_CGDataProviderCreateWithData(void *info, const void *data, size_t len,
                                             void (*rel)(void *, const void *, size_t)) {
    struct cgprov *p = cf_newt(sizeof(*p), prov_fin, T_PROV);
    if (!p) return NULL;
    p->data = (uint8_t *) data; p->len = len; p->info = info; p->rel = rel;
    return p;
}
static void *sh_CGDataProviderCreateWithCFData(const struct cfdata *d) {
    if (!is_cf(d)) return NULL;
    struct cgprov *p = cf_newt(sizeof(*p), prov_fin, T_PROV);
    if (!p) return NULL;
    p->data = malloc(d->len > 0 ? (size_t) d->len : 1);
    memcpy(p->data, d->bytes, (size_t) d->len);
    p->len = (size_t) d->len;
    p->own = 1;
    return p;
}
static void *sh_CGDataProviderCopyData(const struct cgprov *p) { return is_cf(p) ? cfdata_make(p->data, (long) p->len) : NULL; }

static void image_fin(void *o) {
    struct cgimage *i = o;
    free(i->p.data);
    sh_CFRelease(i->cs);
    sh_CFRelease(i->provider);
}
static struct cgimage *image_from(const struct pix *src, struct cgcs *cs, uint32_t info) {
    struct cgimage *i = cf_newt(sizeof(*i), image_fin, T_IMAGE);
    if (!i) return NULL;
    i->p = *src;
    i->p.data = malloc(src->bpr * src->h + 1);
    memcpy(i->p.data, src->data, src->bpr * src->h);
    i->cs = cs ? (struct cgcs *) sh_CFRetain(cs) : NULL;
    i->info = info;
    return i;
}
static void *sh_CGImageCreate(size_t w, size_t h, size_t bpc, size_t bpp, size_t bpr, const struct cgcs *cs,
                              uint32_t info, const struct cgprov *prov, const double *decode, int interp, int intent) {
    (void) decode; (void) interp; (void) intent;
    struct pix p = {0};
    if (!is_cf(prov) || !pix_layout(&p, is_cf(cs) ? cs->n : 3, bpc, bpp, info)) return NULL;
    p.w = w; p.h = h; p.bpr = bpr;
    if (bpr * h > prov->len) return NULL;
    p.data = prov->data;
    return image_from(&p, (struct cgcs *) cs, info);
}
static size_t sh_CGImageGetWidth(const struct cgimage *i) { return is_cf(i) ? i->p.w : 0; }
static size_t sh_CGImageGetHeight(const struct cgimage *i) { return is_cf(i) ? i->p.h : 0; }
static size_t sh_CGImageGetBytesPerRow(const struct cgimage *i) { return is_cf(i) ? i->p.bpr : 0; }
static size_t sh_CGImageGetBitsPerComponent(const struct cgimage *i) { (void) i; return 8; }
static size_t sh_CGImageGetBitsPerPixel(const struct cgimage *i) { return is_cf(i) ? (size_t) i->p.bpp * 8 : 0; }
static uint32_t sh_CGImageGetBitmapInfo(const struct cgimage *i) { return is_cf(i) ? i->info : 0; }
static uint32_t sh_CGImageGetAlphaInfo(const struct cgimage *i) { return is_cf(i) ? (i->info & 0x1f) : 0; }
static void *sh_CGImageGetColorSpace(const struct cgimage *i) { return is_cf(i) ? i->cs : NULL; }
static void *sh_CGImageGetDataProvider(struct cgimage *i) {
    if (!is_cf(i)) return NULL;
    if (!i->provider) i->provider = sh_CGDataProviderCreateWithData(NULL, i->p.data, i->p.bpr * i->p.h, NULL);
    return i->provider;
}
static void *sh_CGImageCreateWithImageInRect(const struct cgimage *i, CGRect r) {
    if (!is_cf(i)) return NULL;
    r = sh_CGRectIntegral(sh_CGRectIntersection(r, (CGRect) {{0, 0}, {(double) i->p.w, (double) i->p.h}}));
    if (is_null(r) || r.s.w <= 0 || r.s.h <= 0) return NULL;
    struct pix p = i->p;
    p.w = (size_t) r.s.w;
    p.h = (size_t) r.s.h;
    p.data = i->p.data + (size_t) r.o.y * i->p.bpr + (size_t) r.o.x * (size_t) i->p.bpp;
    struct cgimage *o = image_from(&p, i->cs, i->info);
    /* 切り出しは行の長さを詰める */
    if (o) {
        size_t nb = p.w * (size_t) p.bpp;
        uint8_t *d = malloc(nb * p.h + 1);
        for (size_t y = 0; y < p.h; y++) memcpy(d + y * nb, p.data + y * i->p.bpr, nb);
        free(o->p.data);
        o->p.data = d;
        o->p.bpr = nb;
    }
    return o;
}

/* ------------------------------------------------------------------ CoreGraphics: 描く (CGContext) */

struct gst {
    CGAT ctm; double fill[4], stroke[4], lw, alpha; double clip[4];
    CGAT tm; int tmode; double fsize; void *font; int aa; /* 文字の行列 (位置も)・描き方・大きさ・CGFont・なめらか */
};
struct sub { int start, n, closed; };
struct cgctx {
    struct cfhdr h;
    struct pix p;
    int own;
    struct cgcs *cs;
    uint32_t info;
    struct gst g, stk[32];
    int sp;
    double *pt;
    int npt, cpt;
    struct sub *sb;
    int nsb, csb;
    double cx, cy;
    int cur;
};

static void ctx_fin(void *o) {
    struct cgctx *c = o;
    if (c->own) free(c->p.data);
    free(c->pt);
    free(c->sb);
    sh_CFRelease(c->cs);
}
static void *sh_CGBitmapContextCreate(void *data, size_t w, size_t h, size_t bpc, size_t bpr, const struct cgcs *cs,
                                      uint32_t info) {
    struct pix p = {0};
    int n = is_cf(cs) ? cs->n : 3;
    if (w == 0 || h == 0 || w > 32768 || h > 32768) return NULL;
    if (!pix_layout(&p, n, bpc, n == 1 ? 8 : 32, info)) {
        fprintf(stderr, "machorun: CGBitmapContextCreate: この形の絵には対応していません (8bit の RGBA・灰色だけ)\n");
        return NULL;
    }
    struct cgctx *c = cf_newt(sizeof(*c), ctx_fin, T_CTX);
    if (!c) return NULL;
    p.w = w; p.h = h;
    p.bpr = bpr ? bpr : w * (size_t) p.bpp;
    if (p.bpr < w * (size_t) p.bpp) { free(c); return NULL; }
    if (data) {
        p.data = data;
    } else {
        p.data = calloc(p.bpr, h);
        c->own = 1;
    }
    c->p = p;
    c->cs = (struct cgcs *) sh_CFRetain(cs);
    if (!c->cs) c->cs = cs_new(n);
    c->info = info;
    c->g.ctm = at_identity;
    c->g.fill[3] = c->g.stroke[3] = 1;
    c->g.lw = 1;
    c->g.alpha = 1;
    c->g.tm = at_identity;
    c->g.fsize = 12;
    c->g.aa = 1;
    c->g.clip[0] = 0; c->g.clip[1] = 0; c->g.clip[2] = (double) w; c->g.clip[3] = (double) h;
    return c;
}
static void *sh_CGBitmapContextGetData(struct cgctx *c) { return is_cf(c) ? c->p.data : NULL; }
static size_t sh_CGBitmapContextGetWidth(struct cgctx *c) { return is_cf(c) ? c->p.w : 0; }
static size_t sh_CGBitmapContextGetHeight(struct cgctx *c) { return is_cf(c) ? c->p.h : 0; }
static size_t sh_CGBitmapContextGetBytesPerRow(struct cgctx *c) { return is_cf(c) ? c->p.bpr : 0; }
static size_t sh_CGBitmapContextGetBitsPerComponent(struct cgctx *c) { (void) c; return 8; }
static size_t sh_CGBitmapContextGetBitsPerPixel(struct cgctx *c) { return is_cf(c) ? (size_t) c->p.bpp * 8 : 0; }
static uint32_t sh_CGBitmapContextGetBitmapInfo(struct cgctx *c) { return is_cf(c) ? c->info : 0; }
static uint32_t sh_CGBitmapContextGetAlphaInfo(struct cgctx *c) { return is_cf(c) ? (c->info & 0x1f) : 0; }
static void *sh_CGBitmapContextGetColorSpace(struct cgctx *c) { return is_cf(c) ? c->cs : NULL; }
static void *sh_CGBitmapContextCreateImage(struct cgctx *c) { return is_cf(c) ? image_from(&c->p, c->cs, c->info) : NULL; }

static void sh_CGContextSaveGState(struct cgctx *c) { if (is_cf(c) && c->sp < 32) c->stk[c->sp++] = c->g; }
static void sh_CGContextRestoreGState(struct cgctx *c) { if (is_cf(c) && c->sp > 0) c->g = c->stk[--c->sp]; }
static void sh_CGContextConcatCTM(struct cgctx *c, CGAT t) { if (is_cf(c)) c->g.ctm = at_concat(t, c->g.ctm); }
static void sh_CGContextTranslateCTM(struct cgctx *c, double x, double y) { sh_CGContextConcatCTM(c, sh_ATMakeTranslation(x, y)); }
static void sh_CGContextScaleCTM(struct cgctx *c, double x, double y) { sh_CGContextConcatCTM(c, sh_ATMakeScale(x, y)); }
static void sh_CGContextRotateCTM(struct cgctx *c, double r) { sh_CGContextConcatCTM(c, sh_ATMakeRotation(r)); }
static CGAT sh_CGContextGetCTM(struct cgctx *c) { return is_cf(c) ? c->g.ctm : at_identity; }

static void set4(double *d, double r, double g, double b, double a) { d[0] = r; d[1] = g; d[2] = b; d[3] = a; }
static void sh_SetRGBFill(struct cgctx *c, double r, double g, double b, double a) { if (is_cf(c)) set4(c->g.fill, r, g, b, a); }
static void sh_SetRGBStroke(struct cgctx *c, double r, double g, double b, double a) { if (is_cf(c)) set4(c->g.stroke, r, g, b, a); }
static void sh_SetGrayFill(struct cgctx *c, double v, double a) { if (is_cf(c)) set4(c->g.fill, v, v, v, a); }
static void sh_SetGrayStroke(struct cgctx *c, double v, double a) { if (is_cf(c)) set4(c->g.stroke, v, v, v, a); }
static void color_to(double *d, const struct cgcolor *k) {
    if (!is_cf(k)) return;
    if (k->n == 2) set4(d, k->c[0], k->c[0], k->c[0], k->c[1]);
    else if (k->n >= 4) set4(d, k->c[0], k->c[1], k->c[2], k->c[3]);
}
static void sh_SetFillColorWithColor(struct cgctx *c, const struct cgcolor *k) { if (is_cf(c)) color_to(c->g.fill, k); }
static void sh_SetStrokeColorWithColor(struct cgctx *c, const struct cgcolor *k) { if (is_cf(c)) color_to(c->g.stroke, k); }
static void comps_to(struct cgctx *c, double *d, const double *v) {
    if (!v) return;
    if (c->cs && c->cs->n == 1) set4(d, v[0], v[0], v[0], v[1]);
    else set4(d, v[0], v[1], v[2], v[3]);
}
static void sh_SetFillColor(struct cgctx *c, const double *v) { if (is_cf(c)) comps_to(c, c->g.fill, v); }
static void sh_SetStrokeColor(struct cgctx *c, const double *v) { if (is_cf(c)) comps_to(c, c->g.stroke, v); }
static void sh_SetAlpha(struct cgctx *c, double a) { if (is_cf(c)) c->g.alpha = a < 0 ? 0 : a > 1 ? 1 : a; }
static void sh_SetLineWidth(struct cgctx *c, double w) { if (is_cf(c)) c->g.lw = w; }
static void sh_ignore_int(struct cgctx *c, int v) { (void) c; (void) v; }
static void sh_ignore_dbl(struct cgctx *c, double v) { (void) c; (void) v; }
static void sh_ignore(struct cgctx *c) { (void) c; }
static void sh_SetAA(struct cgctx *c, int v) { if (is_cf(c)) c->g.aa = v != 0; }

/* 道 (path)。点は「画面の向き」(左下が 0、上が +) の画素の場所で持つ */
static void add_pt_dev(struct cgctx *c, double x, double y) {
    if (c->npt == c->cpt) {
        c->cpt = c->cpt ? c->cpt * 2 : 64;
        c->pt = realloc(c->pt, sizeof(double) * 2 * (size_t) c->cpt);
    }
    c->pt[c->npt * 2] = x;
    c->pt[c->npt * 2 + 1] = y;
    c->npt++;
    c->sb[c->nsb - 1].n++;
}
static void new_sub(struct cgctx *c) {
    if (c->nsb == c->csb) {
        c->csb = c->csb ? c->csb * 2 : 16;
        c->sb = realloc(c->sb, sizeof(struct sub) * (size_t) c->csb);
    }
    c->sb[c->nsb].start = c->npt;
    c->sb[c->nsb].n = 0;
    c->sb[c->nsb].closed = 0;
    c->nsb++;
}
static void move_to(struct cgctx *c, double x, double y) {
    CGPoint p = at_pt(c->g.ctm, x, y);
    new_sub(c);
    add_pt_dev(c, p.x, p.y);
    c->cx = x; c->cy = y; c->cur = 1;
}
static void line_to(struct cgctx *c, double x, double y) {
    if (!c->cur) { move_to(c, x, y); return; }
    CGPoint p = at_pt(c->g.ctm, x, y);
    add_pt_dev(c, p.x, p.y);
    c->cx = x; c->cy = y;
}
static void sh_BeginPath(struct cgctx *c) { if (is_cf(c)) { c->npt = 0; c->nsb = 0; c->cur = 0; } }
static void sh_MoveToPoint(struct cgctx *c, double x, double y) { if (is_cf(c)) move_to(c, x, y); }
static void sh_AddLineToPoint(struct cgctx *c, double x, double y) { if (is_cf(c)) line_to(c, x, y); }
static void sh_ClosePath(struct cgctx *c) {
    if (!is_cf(c) || !c->nsb) return;
    struct sub *s = &c->sb[c->nsb - 1];
    s->closed = 1;
    c->cx = c->pt[s->start * 2];
    c->cy = c->pt[s->start * 2 + 1];
    /* 次の点は、閉じた形の最初の点から続く (user の場所に戻す) */
    CGAT inv = sh_ATInvert(c->g.ctm);
    CGPoint u = at_pt(inv, c->cx, c->cy);
    c->cx = u.x; c->cy = u.y;
    c->cur = 0;
}
static void add_rect(struct cgctx *c, CGRect r) {
    move_to(c, r.o.x, r.o.y);
    line_to(c, r.o.x + r.s.w, r.o.y);
    line_to(c, r.o.x + r.s.w, r.o.y + r.s.h);
    line_to(c, r.o.x, r.o.y + r.s.h);
    sh_ClosePath(c);
}
static void sh_AddRect(struct cgctx *c, CGRect r) { if (is_cf(c)) add_rect(c, r); }
static void sh_AddRects(struct cgctx *c, const CGRect *r, size_t n) { if (is_cf(c)) for (size_t i = 0; i < n; i++) add_rect(c, r[i]); }
static void sh_AddLines(struct cgctx *c, const CGPoint *p, size_t n) {
    if (!is_cf(c) || !n) return;
    move_to(c, p[0].x, p[0].y);
    for (size_t i = 1; i < n; i++) line_to(c, p[i].x, p[i].y);
}
static void add_ellipse(struct cgctx *c, CGRect r) {
    r = std_rect(r);
    double cx = r.o.x + r.s.w / 2, cy = r.o.y + r.s.h / 2;
    for (int i = 0; i <= 96; i++) {
        double t = 2 * M_PI * i / 96;
        double x = cx + cos(t) * r.s.w / 2, y = cy + sin(t) * r.s.h / 2;
        if (i == 0) move_to(c, x, y); else line_to(c, x, y);
    }
    sh_ClosePath(c);
}
static void sh_AddEllipseInRect(struct cgctx *c, CGRect r) { if (is_cf(c)) add_ellipse(c, r); }
static void sh_AddArc(struct cgctx *c, double x, double y, double r, double a0, double a1, int cw) {
    if (!is_cf(c)) return;
    double d = a1 - a0;
    if (cw) { while (d > 0) d -= 2 * M_PI; } else { while (d < 0) d += 2 * M_PI; }
    int n = (int) (fabs(d) / (2 * M_PI) * 96) + 2;
    for (int i = 0; i <= n; i++) {
        double t = a0 + d * i / n;
        double px = x + r * cos(t), py = y + r * sin(t);
        if (i == 0 && !c->cur) move_to(c, px, py); else line_to(c, px, py);
    }
}
static void sh_AddArcToPoint(struct cgctx *c, double x1, double y1, double x2, double y2, double r) {
    if (!is_cf(c)) return;
    if (!c->cur) { move_to(c, x1, y1); return; }
    double ux = c->cx - x1, uy = c->cy - y1, vx = x2 - x1, vy = y2 - y1;
    double lu = hypot(ux, uy), lv = hypot(vx, vy);
    if (lu == 0 || lv == 0 || r <= 0) { line_to(c, x1, y1); return; }
    ux /= lu; uy /= lu; vx /= lv; vy /= lv;
    double cosv = ux * vx + uy * vy;
    if (cosv > 0.999999 || cosv < -0.999999) { line_to(c, x1, y1); return; }
    double th = acos(cosv), dist = r / tan(th / 2);
    double t1x = x1 + ux * dist, t1y = y1 + uy * dist, t2x = x1 + vx * dist, t2y = y1 + vy * dist;
    double bx = ux + vx, by = uy + vy, lb = hypot(bx, by);
    double ccx = x1 + bx / lb * (r / sin(th / 2)), ccy = y1 + by / lb * (r / sin(th / 2));
    line_to(c, t1x, t1y);
    double a0 = atan2(t1y - ccy, t1x - ccx), a1 = atan2(t2y - ccy, t2x - ccx);
    double d = a1 - a0;
    while (d > M_PI) d -= 2 * M_PI;
    while (d < -M_PI) d += 2 * M_PI;
    for (int i = 1; i <= 24; i++) {
        double t = a0 + d * i / 24;
        line_to(c, ccx + r * cos(t), ccy + r * sin(t));
    }
}
/* 曲線をいくつの線に分けるか (画面の上の長さで決める) */
static int curve_segs(struct cgctx *c, double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
    CGAT t = c->g.ctm;
    double sc = sqrt(fabs(t.a * t.d - t.b * t.c));
    double l = (hypot(x1 - x0, y1 - y0) + hypot(x2 - x1, y2 - y1) + hypot(x3 - x2, y3 - y2)) * sc;
    int n = (int) ceil(sqrt(l) * 1.5);
    return n < 2 ? 2 : n > 64 ? 64 : n;
}
static void sh_AddCurveToPoint(struct cgctx *c, double ax, double ay, double bx, double by, double x, double y) {
    if (!is_cf(c)) return;
    if (!c->cur) move_to(c, ax, ay);
    double sx = c->cx, sy = c->cy;
    int nseg = curve_segs(c, sx, sy, ax, ay, bx, by, x, y);
    for (int i = 1; i <= nseg; i++) {
        double t = (double) i / nseg, u = 1 - t;
        line_to(c, u * u * u * sx + 3 * u * u * t * ax + 3 * u * t * t * bx + t * t * t * x,
                u * u * u * sy + 3 * u * u * t * ay + 3 * u * t * t * by + t * t * t * y);
    }
}
static void sh_AddQuadCurveToPoint(struct cgctx *c, double ax, double ay, double x, double y) {
    if (!is_cf(c)) return;
    if (!c->cur) move_to(c, ax, ay);
    double sx = c->cx, sy = c->cy;
    int nseg = curve_segs(c, sx, sy, ax, ay, ax, ay, x, y);
    for (int i = 1; i <= nseg; i++) {
        double t = (double) i / nseg, u = 1 - t;
        line_to(c, u * u * sx + 2 * u * t * ax + t * t * x, u * u * sy + 2 * u * t * ay + t * t * y);
    }
}
static int sh_IsPathEmpty(struct cgctx *c) { return !is_cf(c) || c->npt == 0; }
static CGPoint sh_GetPathCurrentPoint(struct cgctx *c) { CGPoint p = {is_cf(c) ? c->cx : 0, is_cf(c) ? c->cy : 0}; return p; }

/* 塗る: 多角形の集まりを、0 でない巻き数 (eo なら奇数) のところで塗る */
struct poly { double *v; int n, cap; int *ring; int nr, cr; };
static void poly_pt(struct poly *P, double x, double y) {
    if (P->n == P->cap) {
        P->cap = P->cap ? P->cap * 2 : 64;
        P->v = realloc(P->v, sizeof(double) * 2 * (size_t) P->cap);
    }
    P->v[P->n * 2] = x;
    P->v[P->n * 2 + 1] = y;
    P->n++;
}
static void poly_ring(struct poly *P) {
    if (P->nr == P->cr) {
        P->cr = P->cr ? P->cr * 2 : 16;
        P->ring = realloc(P->ring, sizeof(int) * (size_t) P->cr);
    }
    P->ring[P->nr++] = P->n;
}

struct cross { double x; int w; };
static int cmp_cross(const void *a, const void *b) {
    double x = ((const struct cross *) a)->x, y = ((const struct cross *) b)->x;
    return x < y ? -1 : x > y;
}

/* 塗る。なめらか (aa) なら 1 画素を縦 4 本の線で調べ、横は重なった長さで、色の濃さを決める */
static void fill_poly(struct cgctx *c, struct poly *P, int eo, const double *col) {
    if (P->n < 3) return;
    double a = col[3] * c->g.alpha;
    if (a <= 0) return;
    double ymin = DBL_MAX, ymax = -DBL_MAX;
    for (int i = 0; i < P->n; i++) { ymin = fmin(ymin, P->v[i * 2 + 1]); ymax = fmax(ymax, P->v[i * 2 + 1]); }
    double cx0 = fmax(0, c->g.clip[0]), cy0 = fmax(0, c->g.clip[1]);
    double cx1 = fmin((double) c->p.w, c->g.clip[2]), cy1 = fmin((double) c->p.h, c->g.clip[3]);
    if (cx1 <= cx0 || cy1 <= cy0) return;
    double H = (double) c->p.h;
    long r0 = (long) floor(H - fmin(ymax, cy1)), r1 = (long) ceil(H - fmax(ymin, cy0));
    if (r0 < 0) r0 = 0;
    if (r1 > (long) c->p.h) r1 = (long) c->p.h;
    int S = c->g.aa ? 4 : 1;
    struct cross *xs = malloc(sizeof(struct cross) * (size_t) P->n + 1);
    float *cov = calloc(c->p.w + 2, sizeof(float));
    /* 横線ごとに、かかる辺だけを調べるため、辺を y の範囲で持っておく */
    for (long row = r0; row < r1; row++) {
        long xmin = (long) c->p.w, xmax = -1;
        for (int k = 0; k < S; k++) {
            double yc = H - (double) row - (k + 0.5) / S;
            if (yc < cy0 || yc > cy1 || yc < ymin || yc > ymax) continue;
            int nx = 0;
            for (int r = 0; r < P->nr; r++) {
                int s0 = P->ring[r], e = r + 1 < P->nr ? P->ring[r + 1] : P->n;
                for (int i = s0; i < e; i++) {
                    int j = i + 1 < e ? i + 1 : s0;
                    double y0 = P->v[i * 2 + 1], y1 = P->v[j * 2 + 1];
                    if (y0 == y1) continue;
                    if ((yc >= y0 && yc < y1) || (yc >= y1 && yc < y0)) {
                        double x0 = P->v[i * 2], x1 = P->v[j * 2];
                        xs[nx].x = x0 + (yc - y0) * (x1 - x0) / (y1 - y0);
                        xs[nx].w = y1 > y0 ? 1 : -1;
                        nx++;
                    }
                }
            }
            if (nx < 2) continue;
            qsort(xs, (size_t) nx, sizeof(*xs), cmp_cross);
            int w = 0;
            for (int i = 0; i + 1 < nx; i++) {
                w += eo ? 1 : xs[i].w;
                int inside = eo ? (w & 1) : (w != 0);
                if (!inside) continue;
                double xa = fmax(xs[i].x, cx0), xb = fmin(xs[i + 1].x, cx1);
                if (xb <= xa) continue;
                if (S == 1) {
                    /* なめらかでない: 画素の真ん中が中にあれば塗る */
                    long p0 = lrint(ceil(xa - 0.5)), p1 = lrint(ceil(xb - 0.5));
                    if (p0 < 0) p0 = 0;
                    for (long x = p0; x < p1 && x < (long) c->p.w; x++) cov[x] += 1;
                    if (p0 < xmin) xmin = p0;
                    if (p1 - 1 > xmax) xmax = p1 - 1;
                    continue;
                }
                long ia = (long) floor(xa), ib = (long) floor(xb);
                float wt = 1.0f / (float) S;
                if (ia == ib) {
                    cov[ia] += (float) (xb - xa) * wt;
                } else {
                    cov[ia] += (float) (ia + 1 - xa) * wt;
                    for (long x = ia + 1; x < ib; x++) cov[x] += wt;
                    if (ib < (long) c->p.w) cov[ib] += (float) (xb - ib) * wt;
                }
                if (ia < xmin) xmin = ia;
                if (ib > xmax) xmax = ib;
            }
        }
        if (xmax >= (long) c->p.w) xmax = (long) c->p.w - 1;
        for (long x = xmin < 0 ? 0 : xmin; x <= xmax; x++) {
            float v = cov[x];
            cov[x] = 0;
            if (v <= 0.002f) continue;
            double cc[4] = {col[0], col[1], col[2], a * (v > 1 ? 1 : v)};
            pix_blend(&c->p, (size_t) x, (size_t) row, cc);
        }
    }
    free(cov);
    free(xs);
}
static void poly_free(struct poly *P) { free(P->v); free(P->ring); }

static void path_poly(struct cgctx *c, struct poly *P) {
    for (int s = 0; s < c->nsb; s++) {
        if (c->sb[s].n < 2) continue;
        poly_ring(P);
        for (int i = 0; i < c->sb[s].n; i++) poly_pt(P, c->pt[(c->sb[s].start + i) * 2], c->pt[(c->sb[s].start + i) * 2 + 1]);
    }
}
/* 向き (反時計回り) をそろえて足す */
static void add_ring_ccw(struct poly *P, const double *v, int n) {
    double area = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        area += v[i * 2] * v[j * 2 + 1] - v[j * 2] * v[i * 2 + 1];
    }
    poly_ring(P);
    for (int i = 0; i < n; i++) {
        int k = area >= 0 ? i : n - 1 - i;
        poly_pt(P, v[k * 2], v[k * 2 + 1]);
    }
}
static void stroke_poly(struct cgctx *c, struct poly *P) {
    CGAT t = c->g.ctm;
    double hw = c->g.lw * sqrt(fabs(t.a * t.d - t.b * t.c)) / 2;
    if (hw < 0.5) hw = 0.5;
    for (int s = 0; s < c->nsb; s++) {
        struct sub *sb = &c->sb[s];
        int n = sb->n, segs = sb->closed ? n : n - 1;
        for (int i = 0; i < segs; i++) {
            const double *a = &c->pt[(sb->start + i) * 2], *b = &c->pt[(sb->start + (i + 1) % n) * 2];
            double dx = b[0] - a[0], dy = b[1] - a[1], l = hypot(dx, dy);
            if (l == 0) continue;
            double nx = -dy / l * hw, ny = dx / l * hw;
            double q[8] = {a[0] + nx, a[1] + ny, b[0] + nx, b[1] + ny, b[0] - nx, b[1] - ny, a[0] - nx, a[1] - ny};
            add_ring_ccw(P, q, 4);
        }
        /* 角は丸くつなぐ (端は切ったまま) */
        for (int i = 0; i < n; i++) {
            if (!sb->closed && (i == 0 || i == n - 1)) continue;
            const double *a = &c->pt[(sb->start + i) * 2];
            double q[32];
            for (int k = 0; k < 16; k++) {
                q[k * 2] = a[0] + hw * cos(2 * M_PI * k / 16);
                q[k * 2 + 1] = a[1] + hw * sin(2 * M_PI * k / 16);
            }
            add_ring_ccw(P, q, 16);
        }
    }
}
static void draw_path(struct cgctx *c, int mode) {
    struct poly P = {0};
    if (mode == 0 || mode == 1 || mode == 3 || mode == 4) {
        path_poly(c, &P);
        fill_poly(c, &P, mode == 1 || mode == 4, c->g.fill);
        poly_free(&P);
        memset(&P, 0, sizeof(P));
    }
    if (mode >= 2) {
        stroke_poly(c, &P);
        fill_poly(c, &P, 0, c->g.stroke);
        poly_free(&P);
    }
    c->npt = 0;
    c->nsb = 0;
    c->cur = 0;
}
static void sh_FillPath(struct cgctx *c) { if (is_cf(c)) draw_path(c, 0); }
static void sh_EOFillPath(struct cgctx *c) { if (is_cf(c)) draw_path(c, 1); }
static void sh_StrokePath(struct cgctx *c) { if (is_cf(c)) draw_path(c, 2); }
static void sh_DrawPath(struct cgctx *c, int m) { if (is_cf(c)) draw_path(c, m < 0 || m > 4 ? 0 : m); }
static void sh_FillRect(struct cgctx *c, CGRect r) { if (is_cf(c)) { sh_BeginPath(c); add_rect(c, r); draw_path(c, 0); } }
static void sh_FillRects(struct cgctx *c, const CGRect *r, size_t n) { if (is_cf(c)) { sh_BeginPath(c); for (size_t i = 0; i < n; i++) add_rect(c, r[i]); draw_path(c, 0); } }
static void sh_StrokeRect(struct cgctx *c, CGRect r) { if (is_cf(c)) { sh_BeginPath(c); add_rect(c, r); draw_path(c, 2); } }
static void sh_StrokeRectWithWidth(struct cgctx *c, CGRect r, double w) {
    if (!is_cf(c)) return;
    double o = c->g.lw;
    c->g.lw = w;
    sh_StrokeRect(c, r);
    c->g.lw = o;
}
static void sh_FillEllipseInRect(struct cgctx *c, CGRect r) { if (is_cf(c)) { sh_BeginPath(c); add_ellipse(c, r); draw_path(c, 0); } }
static void sh_StrokeEllipseInRect(struct cgctx *c, CGRect r) { if (is_cf(c)) { sh_BeginPath(c); add_ellipse(c, r); draw_path(c, 2); } }
static void sh_StrokeLineSegments(struct cgctx *c, const CGPoint *p, size_t n) {
    if (!is_cf(c)) return;
    sh_BeginPath(c);
    for (size_t i = 0; i + 1 < n; i += 2) { move_to(c, p[i].x, p[i].y); line_to(c, p[i + 1].x, p[i + 1].y); }
    draw_path(c, 2);
}
static void sh_ClearRect(struct cgctx *c, CGRect r) {
    if (!is_cf(c)) return;
    CGRect d = sh_RectApply(r, c->g.ctm);
    double h = (double) c->p.h;
    long x0 = lrint(ceil(d.o.x - 0.5)), x1 = lrint(ceil(d.o.x + d.s.w - 0.5));
    long r0 = lrint(ceil(h - (d.o.y + d.s.h) - 0.5)), r1 = lrint(ceil(h - d.o.y - 0.5));
    for (long y = r0 < 0 ? 0 : r0; y < r1 && y < (long) c->p.h; y++)
        for (long x = x0 < 0 ? 0 : x0; x < x1 && x < (long) c->p.w; x++)
            memset(c->p.data + (size_t) y * c->p.bpr + (size_t) x * (size_t) c->p.bpp, 0, (size_t) c->p.bpp);
}
static void sh_ClipToRect(struct cgctx *c, CGRect r) {
    if (!is_cf(c)) return;
    CGRect d = sh_RectApply(r, c->g.ctm);
    c->g.clip[0] = fmax(c->g.clip[0], d.o.x);
    c->g.clip[1] = fmax(c->g.clip[1], d.o.y);
    c->g.clip[2] = fmin(c->g.clip[2], d.o.x + d.s.w);
    c->g.clip[3] = fmin(c->g.clip[3], d.o.y + d.s.h);
}
/* 道で切り抜く: 道を囲む四角で切り抜く (おおよそ) */
static void sh_Clip(struct cgctx *c) {
    if (!is_cf(c) || !c->npt) return;
    double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
    for (int i = 0; i < c->npt; i++) {
        x0 = fmin(x0, c->pt[i * 2]); x1 = fmax(x1, c->pt[i * 2]);
        y0 = fmin(y0, c->pt[i * 2 + 1]); y1 = fmax(y1, c->pt[i * 2 + 1]);
    }
    c->g.clip[0] = fmax(c->g.clip[0], x0); c->g.clip[1] = fmax(c->g.clip[1], y0);
    c->g.clip[2] = fmin(c->g.clip[2], x1); c->g.clip[3] = fmin(c->g.clip[3], y1);
    c->npt = 0; c->nsb = 0; c->cur = 0;
}
static void sh_DrawImage(struct cgctx *c, CGRect r, const struct cgimage *im) {
    if (!is_cf(c) || !is_cf(im) || !im->p.w || !im->p.h) return;
    CGRect d = sh_RectApply(r, c->g.ctm);
    if (d.s.w <= 0 || d.s.h <= 0) return;
    double h = (double) c->p.h;
    double top = d.o.y + d.s.h;
    for (size_t row = 0; row < c->p.h; row++) {
        double yc = h - (double) row - 0.5;
        if (yc < d.o.y || yc >= top || yc < c->g.clip[1] || yc > c->g.clip[3]) continue;
        size_t sy = (size_t) ((top - yc) / d.s.h * (double) im->p.h);
        if (sy >= im->p.h) sy = im->p.h - 1;
        for (size_t x = 0; x < c->p.w; x++) {
            double xc = (double) x + 0.5;
            if (xc < d.o.x || xc >= d.o.x + d.s.w || xc < c->g.clip[0] || xc > c->g.clip[2]) continue;
            size_t sx = (size_t) ((xc - d.o.x) / d.s.w * (double) im->p.w);
            if (sx >= im->p.w) sx = im->p.w - 1;
            double col[4];
            pix_read(&im->p, sx, sy, col);
            col[3] *= c->g.alpha;
            pix_blend(&c->p, x, row, col);
        }
    }
}

/* ------------------------------------------------------------------ フォント・CoreText・ImageIO */

#include "machorun_font.inc"
#include "machorun_ct.inc"
#include "machorun_imageio.inc"

/* ------------------------------------------------------------------ Objective-C・Foundation・GCD・AppKit */

#include "machorun_objc.inc"
#include "machorun_dispatch.inc"
#include "machorun_foundation.inc"
#include "machorun_appkit.inc"

static uint8_t *sect_any(const char *name, uint64_t *sz) { return machorun_sect(name, sz); }
static const char *exec_path_c(void) { const char *p = machorun_exec_path(); return p ? p : ""; }
static void *nsnull_get(void *c, SEL s) { (void) c; (void) s; return &cf_null; }
static char *oh_desc(const void *p) { return objc_is_obj(p) ? objc_desc_c(p) : NULL; }
static int oh_equal(const void *a, const void *b) { return a == b || (b && callL1(a, s_isEqual, b) != 0); }
static unsigned long oh_hash(const void *p) { return (unsigned long) callL0(p, s_hash); }
static void objc_boot(void) {
    static int done;
    if (done) return;
    done = 1;
#define SI(v, n) v = sel_intern(n);
    SI(s_alloc, "alloc") SI(s_init, "init") SI(s_dealloc, "dealloc") SI(s_description, "description")
    SI(s_isEqual, "isEqual:") SI(s_hash, "hash") SI(s_copy, "copy") SI(s_mutableCopy, "mutableCopy")
    SI(s_copyWithZone, "copyWithZone:") SI(s_mutableCopyWithZone, "mutableCopyWithZone:") SI(s_retain, "retain")
    SI(s_release, "release") SI(s_autorelease, "autorelease") SI(s_initialize, "initialize") SI(s_load, "load")
    SI(s_cxx_destruct, ".cxx_destruct") SI(s_cxx_construct, ".cxx_construct") SI(s_class, "class")
    SI(s_respondsTo, "respondsToSelector:") SI(s_drawRect, "drawRect:") SI(s_UTF8String, "UTF8String")
    SI(s_length, "length") SI(s_count, "count") SI(s_objectAtIndex, "objectAtIndex:") SI(s_new, "new")
    SI(s_isKindOfClass, "isKindOfClass:")
#undef SI
    ocls *c = C_NSObject = bclass("NSObject", NULL, 0);
    bproto(c, "NSObject");
    bmeth(c, "+alloc", o_alloc); bmeth(c, "+allocWithZone:", o_allocZ); bmeth(c, "+new", o_new); bmeth(c, "-init", o_self);
    bmeth(c, "+class", o_class_c); bmeth(c, "-class", o_class); bmeth(c, "-superclass", o_superclass);
    bmeth(c, "+superclass", o_superclass_c); bmeth(c, "-dealloc", o_dealloc); bmeth(c, "-retain", o_retain);
    bmeth(c, "-release", o_release); bmeth(c, "-autorelease", o_autorelease); bmeth(c, "-retainCount", o_retainCount);
    bmeth(c, "+retain", o_self); bmeth(c, "+release", o_nop); bmeth(c, "+autorelease", o_self);
    bmeth(c, "-zone", o_zone); bmeth(c, "-self", o_self); bmeth(c, "+self", o_self); bmeth(c, "+initialize", o_nop);
    bmeth(c, "+load", o_nop); bmeth(c, "-isKindOfClass:", o_isKindOf); bmeth(c, "-isMemberOfClass:", o_isMemberOf);
    bmeth(c, "+isSubclassOfClass:", o_isSubclassOf); bmeth(c, "+isKindOfClass:", o_isKindOf);
    bmeth(c, "-respondsToSelector:", o_responds); bmeth(c, "+respondsToSelector:", o_responds);
    bmeth(c, "+instancesRespondToSelector:", o_instResponds); bmeth(c, "-conformsToProtocol:", o_conforms);
    bmeth(c, "+conformsToProtocol:", o_conforms_c); bmeth(c, "-isEqual:", o_isEqual); bmeth(c, "+isEqual:", o_isEqual);
    bmeth(c, "-hash", o_hash); bmeth(c, "+hash", o_hash); bmeth(c, "-description", o_desc);
    bmeth(c, "-debugDescription", o_desc); bmeth(c, "+description", o_desc_c); bmeth(c, "+debugDescription", o_desc_c);
    bmeth(c, "-copy", o_copy); bmeth(c, "-mutableCopy", o_mcopy); bmeth(c, "+copy", o_self); bmeth(c, "+copyWithZone:", o_self);
    bmeth(c, "-performSelector:", o_perform0); bmeth(c, "-performSelector:withObject:", o_perform1);
    bmeth(c, "-performSelector:withObject:withObject:", o_perform2); bmeth(c, "+performSelector:", o_perform0);
    bmeth(c, "+performSelector:withObject:", o_perform1); bmeth(c, "-methodForSelector:", o_methodFor);
    bmeth(c, "+methodForSelector:", o_methodFor); bmeth(c, "+instanceMethodForSelector:", o_instMethodFor);
    bmeth(c, "-doesNotRecognizeSelector:", o_dnr); bmeth(c, "-isProxy", o_no); bmeth(c, "-awakeFromNib", o_nop);
    bmeth(c, "-finalize", o_nop); bmeth(c, "-willChangeValueForKey:", o_nop1); bmeth(c, "-didChangeValueForKey:", o_nop1);
    bmeth(c, "-addObserver:forKeyPath:options:context:", o_nop4); bmeth(c, "-removeObserver:forKeyPath:", o_nop2);
    bmeth(c, "-removeObserver:forKeyPath:context:", o_nop3); bmeth(c, "-allowsWeakReference", o_yes);
    bmeth(c, "-retainWeakReference", o_yes); bmeth(c, "+allowsWeakReference", o_yes);
    C_Protocol = bclass("Protocol", c, 0);
    C_NSCFType = bclass("__NSCFType", c, 0);
    C_GlobalBlock = bclass_at((ocls *) sym_global_block, "__NSGlobalBlock__", c, 0);
    C_StackBlock = bclass_at((ocls *) sym_stack_block, "__NSStackBlock__", c, 0);
    C_MallocBlock = bclass_at((ocls *) sym_malloc_block, "__NSMallocBlock__", c, 0);
    bclass("NSBlock", c, 0);
    fnd_init();
    bmeth(C_NSNull, "+null", nsnull_get);
    dispatch_init();
    sync_init();
    appkit_init();
    oh.is_obj = objc_is_obj;
    oh.retain = objc_retain;
    oh.release = objc_release;
    oh.autorelease = objc_autorelease;
    oh.equal = oh_equal;
    oh.hash = oh_hash;
    oh.desc = oh_desc;
}
void machorun_objc_start(int *argc, char ***argv) {
    objc_boot();
    mac_argc_p = argc;
    mac_argv_p = argv;
    objc_image_setup();
}
void machorun_objc_load(void) { objc_image_load(); }

/* ------------------------------------------------------------------ zlib */

static int sh_gzprintf(gzFile f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
#if defined(__aarch64__)
    ap.__gr_offs = 0;
    ap.__vr_offs = 0;
#endif
    char *s = NULL;
    int n = vasprintf(&s, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    int r = gzwrite(f, s, (unsigned) n);
    free(s);
    return r;
}

/* Mac の数の関数で、Android に無いもの */
struct sc_d { double s, c; };
struct sc_f { float s, c; };
static struct sc_d sh_sincos_stret(double x) { return (struct sc_d) {sin(x), cos(x)}; }
static struct sc_f sh_sincosf_stret(float x) { return (struct sc_f) {sinf(x), cosf(x)}; }
static struct sc_d sh_sincospi_stret(double x) { return (struct sc_d) {sin(M_PI * x), cos(M_PI * x)}; }
static double sh_exp10(double x) { return pow(10, x); }

/* ------------------------------------------------------------------ 名前の表 */

#define F(n) {"_" #n, (void *) n}
#define S(n, f) {n, (void *) f}
static const struct { const char *name; void *addr; } fw[] = {
    /* CoreFoundation (一部) */
    CF_ENTRIES
    /* CommonCrypto */
    S("_CC_MD5", sh_MD5), S("_CC_MD5_Init", sh_MD5_Init), S("_CC_MD5_Update", sh_MD5_Update), S("_CC_MD5_Final", sh_MD5_Final),
    S("_CC_SHA1", sh_SHA1), S("_CC_SHA1_Init", sh_SHA1_Init), S("_CC_SHA1_Update", sh_SHA1_Update),
    S("_CC_SHA1_Final", sh_SHA1_Final), S("_CC_SHA224", sh_SHA224), S("_CC_SHA224_Init", sh_SHA224_Init),
    S("_CC_SHA224_Update", sh_SHA256_Update), S("_CC_SHA224_Final", sh_SHA224_Final),
    S("_CC_SHA256", sh_SHA256), S("_CC_SHA256_Init", sh_SHA256_Init), S("_CC_SHA256_Update", sh_SHA256_Update),
    S("_CC_SHA256_Final", sh_SHA256_Final), S("_CC_SHA384", sh_SHA384), S("_CC_SHA384_Init", sh_SHA384_Init),
    S("_CC_SHA384_Update", sh_SHA512_Update), S("_CC_SHA384_Final", sh_SHA384_Final),
    S("_CC_SHA512", sh_SHA512), S("_CC_SHA512_Init", sh_SHA512_Init), S("_CC_SHA512_Update", sh_SHA512_Update),
    S("_CC_SHA512_Final", sh_SHA512_Final), S("_CCHmac", sh_CCHmac), S("_CCHmacInit", sh_CCHmacInit),
    S("_CCHmacUpdate", sh_CCHmacUpdate), S("_CCHmacFinal", sh_CCHmacFinal),
    S("_CCRandomGenerateBytes", sh_CCRandomGenerateBytes),
    /* Security */
    S("_SecRandomCopyBytes", sh_SecRandomCopyBytes), S("_kSecRandomDefault", &kSecRandomDefault_v),
    S("_SecCopyErrorMessageString", sh_SecCopyErrorMessageString), S("_SecItemCopyMatching", sh_SecItem2),
    S("_SecItemAdd", sh_SecItem2), S("_SecItemUpdate", sh_SecItem2), S("_SecItemDelete", sh_SecItem1),
    /* CoreGraphics: 形の計算 */
    S("_CGRectStandardize", sh_CGRectStandardize), S("_CGRectGetMinX", sh_CGRectGetMinX),
    S("_CGRectGetMinY", sh_CGRectGetMinY), S("_CGRectGetMaxX", sh_CGRectGetMaxX), S("_CGRectGetMaxY", sh_CGRectGetMaxY),
    S("_CGRectGetMidX", sh_CGRectGetMidX), S("_CGRectGetMidY", sh_CGRectGetMidY), S("_CGRectGetWidth", sh_CGRectGetWidth),
    S("_CGRectGetHeight", sh_CGRectGetHeight), S("_CGRectIsNull", sh_CGRectIsNull), S("_CGRectIsEmpty", sh_CGRectIsEmpty),
    S("_CGRectIsInfinite", sh_CGRectIsInfinite), S("_CGRectEqualToRect", sh_CGRectEqualToRect),
    S("_CGPointEqualToPoint", sh_CGPointEqualToPoint), S("_CGSizeEqualToSize", sh_CGSizeEqualToSize),
    S("_CGRectIntersection", sh_CGRectIntersection), S("_CGRectIntersectsRect", sh_CGRectIntersectsRect),
    S("_CGRectUnion", sh_CGRectUnion), S("_CGRectContainsPoint", sh_CGRectContainsPoint),
    S("_CGRectContainsRect", sh_CGRectContainsRect), S("_CGRectInset", sh_CGRectInset), S("_CGRectOffset", sh_CGRectOffset),
    S("_CGRectIntegral", sh_CGRectIntegral), S("_CGAffineTransformMake", sh_ATMake),
    S("_CGAffineTransformMakeTranslation", sh_ATMakeTranslation), S("_CGAffineTransformMakeScale", sh_ATMakeScale),
    S("_CGAffineTransformMakeRotation", sh_ATMakeRotation), S("_CGAffineTransformConcat", sh_ATConcat),
    S("_CGAffineTransformTranslate", sh_ATTranslate), S("_CGAffineTransformScale", sh_ATScale),
    S("_CGAffineTransformRotate", sh_ATRotate), S("_CGAffineTransformInvert", sh_ATInvert),
    S("_CGAffineTransformIsIdentity", sh_ATIsIdentity), S("_CGAffineTransformEqualToTransform", sh_ATEqual),
    S("_CGPointApplyAffineTransform", sh_PointApply), S("_CGSizeApplyAffineTransform", sh_SizeApply),
    S("_CGRectApplyAffineTransform", sh_RectApply), S("_CGAffineTransformIdentity", &at_identity),
    S("_CGRectZero", &rect_zero), S("_CGRectNull", &rect_null), S("_CGRectInfinite", &rect_inf),
    S("_CGPointZero", &point_zero), S("_CGSizeZero", &size_zero),
    /* CoreGraphics: 画面 */
    S("_CGMainDisplayID", sh_CGMainDisplayID), S("_CGDisplayPixelsWide", sh_CGDisplayPixelsWide),
    S("_CGDisplayPixelsHigh", sh_CGDisplayPixelsHigh), S("_CGDisplayBounds", sh_CGDisplayBounds),
    S("_CGDisplayScreenSize", sh_CGDisplayScreenSize), S("_CGGetActiveDisplayList", sh_CGGetDisplayList),
    S("_CGGetOnlineDisplayList", sh_CGGetDisplayList), S("_CGDisplayIsMain", sh_CGDisplayIsMain),
    S("_CGDisplayIsActive", sh_CGDisplayIsActive),
    /* CoreGraphics: 色 */
    S("_CGColorSpaceCreateDeviceRGB", sh_CGColorSpaceCreateDeviceRGB),
    S("_CGColorSpaceCreateDeviceGray", sh_CGColorSpaceCreateDeviceGray),
    S("_CGColorSpaceCreateWithName", sh_CGColorSpaceCreateWithName), S("_CGColorSpaceRelease", sh_CFRelease),
    S("_CGColorSpaceRetain", sh_CFRetain), S("_CGColorSpaceGetNumberOfComponents", sh_CGColorSpaceGetNumberOfComponents),
    S("_CGColorSpaceGetModel", sh_CGColorSpaceGetModel),
    S("_kCGColorSpaceSRGB", &cs_srgb_p), S("_kCGColorSpaceGenericRGB", &cs_generic_rgb_p),
    S("_kCGColorSpaceLinearSRGB", &cs_linear_srgb_p), S("_kCGColorSpaceDisplayP3", &cs_p3_p),
    S("_kCGColorSpaceGenericGray", &cs_generic_gray_p), S("_kCGColorSpaceGenericGrayGamma2_2", &cs_gray_gamma_p),
    S("_kCGColorSpaceLinearGray", &cs_linear_gray_p),
    S("_CGColorCreate", sh_CGColorCreate), S("_CGColorCreateGenericRGB", sh_CGColorCreateGenericRGB),
    S("_CGColorCreateSRGB", sh_CGColorCreateGenericRGB), S("_CGColorCreateGenericGray", sh_CGColorCreateGenericGray),
    S("_CGColorGetComponents", sh_CGColorGetComponents), S("_CGColorGetNumberOfComponents", sh_CGColorGetNumberOfComponents),
    S("_CGColorGetAlpha", sh_CGColorGetAlpha), S("_CGColorGetColorSpace", sh_CGColorGetColorSpace),
    S("_CGColorCreateCopyWithAlpha", sh_CGColorCreateCopyWithAlpha), S("_CGColorRelease", sh_CFRelease),
    S("_CGColorRetain", sh_CFRetain),
    /* CoreGraphics: 絵 */
    S("_CGBitmapContextCreate", sh_CGBitmapContextCreate), S("_CGBitmapContextGetData", sh_CGBitmapContextGetData),
    S("_CGBitmapContextGetWidth", sh_CGBitmapContextGetWidth), S("_CGBitmapContextGetHeight", sh_CGBitmapContextGetHeight),
    S("_CGBitmapContextGetBytesPerRow", sh_CGBitmapContextGetBytesPerRow),
    S("_CGBitmapContextGetBitsPerComponent", sh_CGBitmapContextGetBitsPerComponent),
    S("_CGBitmapContextGetBitsPerPixel", sh_CGBitmapContextGetBitsPerPixel),
    S("_CGBitmapContextGetBitmapInfo", sh_CGBitmapContextGetBitmapInfo),
    S("_CGBitmapContextGetAlphaInfo", sh_CGBitmapContextGetAlphaInfo),
    S("_CGBitmapContextGetColorSpace", sh_CGBitmapContextGetColorSpace),
    S("_CGBitmapContextCreateImage", sh_CGBitmapContextCreateImage),
    S("_CGImageCreate", sh_CGImageCreate), S("_CGImageGetWidth", sh_CGImageGetWidth), S("_CGImageGetHeight", sh_CGImageGetHeight),
    S("_CGImageGetBytesPerRow", sh_CGImageGetBytesPerRow), S("_CGImageGetBitsPerComponent", sh_CGImageGetBitsPerComponent),
    S("_CGImageGetBitsPerPixel", sh_CGImageGetBitsPerPixel), S("_CGImageGetBitmapInfo", sh_CGImageGetBitmapInfo),
    S("_CGImageGetAlphaInfo", sh_CGImageGetAlphaInfo), S("_CGImageGetColorSpace", sh_CGImageGetColorSpace),
    S("_CGImageGetDataProvider", sh_CGImageGetDataProvider), S("_CGImageCreateWithImageInRect", sh_CGImageCreateWithImageInRect),
    S("_CGImageRelease", sh_CFRelease), S("_CGImageRetain", sh_CFRetain),
    S("_CGDataProviderCreateWithData", sh_CGDataProviderCreateWithData),
    S("_CGDataProviderCreateWithCFData", sh_CGDataProviderCreateWithCFData),
    S("_CGDataProviderCopyData", sh_CGDataProviderCopyData), S("_CGDataProviderRelease", sh_CFRelease),
    S("_CGDataProviderRetain", sh_CFRetain),
    /* CoreGraphics: 描く */
    S("_CGContextRelease", sh_CFRelease), S("_CGContextRetain", sh_CFRetain),
    S("_CGContextSaveGState", sh_CGContextSaveGState), S("_CGContextRestoreGState", sh_CGContextRestoreGState),
    S("_CGContextConcatCTM", sh_CGContextConcatCTM), S("_CGContextTranslateCTM", sh_CGContextTranslateCTM),
    S("_CGContextScaleCTM", sh_CGContextScaleCTM), S("_CGContextRotateCTM", sh_CGContextRotateCTM),
    S("_CGContextGetCTM", sh_CGContextGetCTM), S("_CGContextSetRGBFillColor", sh_SetRGBFill),
    S("_CGContextSetRGBStrokeColor", sh_SetRGBStroke), S("_CGContextSetGrayFillColor", sh_SetGrayFill),
    S("_CGContextSetGrayStrokeColor", sh_SetGrayStroke), S("_CGContextSetFillColorWithColor", sh_SetFillColorWithColor),
    S("_CGContextSetStrokeColorWithColor", sh_SetStrokeColorWithColor), S("_CGContextSetFillColor", sh_SetFillColor),
    S("_CGContextSetStrokeColor", sh_SetStrokeColor), S("_CGContextSetAlpha", sh_SetAlpha),
    S("_CGContextSetLineWidth", sh_SetLineWidth), S("_CGContextSetLineCap", sh_ignore_int),
    S("_CGContextSetLineJoin", sh_ignore_int), S("_CGContextSetMiterLimit", sh_ignore_dbl),
    S("_CGContextSetShouldAntialias", sh_SetAA), S("_CGContextSetAllowsAntialiasing", sh_ignore_int),
    S("_CGContextSetInterpolationQuality", sh_ignore_int), S("_CGContextSetBlendMode", sh_ignore_int),
    S("_CGContextFlush", sh_ignore), S("_CGContextSynchronize", sh_ignore),
    S("_CGContextBeginPath", sh_BeginPath), S("_CGContextMoveToPoint", sh_MoveToPoint),
    S("_CGContextAddLineToPoint", sh_AddLineToPoint), S("_CGContextAddLines", sh_AddLines),
    S("_CGContextAddRect", sh_AddRect), S("_CGContextAddRects", sh_AddRects),
    S("_CGContextAddEllipseInRect", sh_AddEllipseInRect), S("_CGContextAddArc", sh_AddArc),
    S("_CGContextAddArcToPoint", sh_AddArcToPoint), S("_CGContextAddCurveToPoint", sh_AddCurveToPoint),
    S("_CGContextAddQuadCurveToPoint", sh_AddQuadCurveToPoint), S("_CGContextClosePath", sh_ClosePath),
    S("_CGContextIsPathEmpty", sh_IsPathEmpty), S("_CGContextGetPathCurrentPoint", sh_GetPathCurrentPoint),
    S("_CGContextFillPath", sh_FillPath), S("_CGContextEOFillPath", sh_EOFillPath), S("_CGContextStrokePath", sh_StrokePath),
    S("_CGContextDrawPath", sh_DrawPath), S("_CGContextFillRect", sh_FillRect), S("_CGContextFillRects", sh_FillRects),
    S("_CGContextStrokeRect", sh_StrokeRect), S("_CGContextStrokeRectWithWidth", sh_StrokeRectWithWidth),
    S("_CGContextFillEllipseInRect", sh_FillEllipseInRect), S("_CGContextStrokeEllipseInRect", sh_StrokeEllipseInRect),
    S("_CGContextStrokeLineSegments", sh_StrokeLineSegments), S("_CGContextClearRect", sh_ClearRect),
    S("_CGContextClipToRect", sh_ClipToRect), S("_CGContextClip", sh_Clip), S("_CGContextEOClip", sh_Clip),
    S("_CGContextDrawImage", sh_DrawImage),
    /* CGPath・CoreText・CGFont・文字 */
    CT_ENTRIES
    /* ImageIO */
    IMG_ENTRIES
    /* Objective-C・GCD・Foundation・AppKit */
    OBJC_ENTRIES
    DISPATCH_ENTRIES
    FND_ENTRIES
    APPKIT_ENTRIES
    /* zlib (Android の libz) */
    F(zlibVersion), F(deflateInit_), F(deflateInit2_), F(deflate), F(deflateEnd), F(deflateReset), F(deflateBound),
    F(deflateSetDictionary), F(deflateParams), F(inflateInit_), F(inflateInit2_), F(inflate), F(inflateEnd),
    F(inflateReset), F(inflateSetDictionary), F(inflateSync), F(compress), F(compress2), F(compressBound),
    F(uncompress), F(crc32), F(adler32), F(crc32_combine), F(adler32_combine), F(zError), F(get_crc_table),
    F(gzopen), F(gzdopen), F(gzread), F(gzwrite), F(gzclose), F(gzgets), F(gzputs), F(gzgetc), F(gzputc),
    F(gzeof), F(gzerror), F(gzflush), F(gzseek), F(gztell), F(gzrewind), F(gzbuffer), F(gzungetc),
    S("_gzprintf", sh_gzprintf),
    S("___sincos_stret", sh_sincos_stret), S("___sincosf_stret", sh_sincosf_stret), S("___sincospi_stret", sh_sincospi_stret),
    S("___exp10", sh_exp10),
};

void *fw_lookup(const char *name, int *found) {
    objc_boot();
    if (strncmp(name, "_OBJC_CLASS_$_", 14) == 0 || strncmp(name, "_OBJC_METACLASS_$_", 18) == 0) {
        int meta = name[6] == 'M';
        const char *cn = name + (meta ? 18 : 14);
        ocls *k = class_named(cn);
        if (!k) k = stub_class(cn);
        *found = 1;
        return meta ? (void *) k->isa : (void *) k;
    }
    for (size_t i = 0; i < sizeof(fw) / sizeof(fw[0]); i++) {
        if (strcmp(fw[i].name, name) == 0) {
            *found = 1;
            return fw[i].addr;
        }
    }
    *found = 0;
    return NULL;
}
