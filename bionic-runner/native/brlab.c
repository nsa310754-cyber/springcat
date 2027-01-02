/*
 * brlab: マルウェア解析用の環境 (Bionic Runner の「マルウェア解析」) の、仮想マシンの中で動く部分。
 *
 * 仮想マシン (Alpine Linux) には本物のネットワークをつながない (QEMU の -nic none)。そのかわり、中に
 * 「偽のインターネット」を作り、検体の通信をすべてここで受ける:
 *   - すべての IP アドレスを、この仮想マシン自身の住所にする (ip route add local 0.0.0.0/0 dev lo)
 *   - DNS: どの名前にも偽の住所 (198.18.x.x) を返す
 *   - HTTP: 200 OK のダミーを返す (実行ファイルを求められたら、何もしないダミーのプログラムを返す)
 *   - HTTPS: 行き先の名前 (SNI) を記録し、openssl s_server につないで成功させる
 *   - FTP・SMTP・POP3・IMAP・IRC・SSH・Telnet: それらしい返事をする。ほかは、つながったままにして受け取る
 *   - システムコールを見ているとき (trace=1) は、どの番号への接続も偽のインターネットへ回す
 * C2 (遠隔操作の指令の通信) らしいもの (一定の間隔のくり返し・IP アドレスへの直接の接続・でたらめな名前・
 * よく悪用される番号・IRC ボット・DNS トンネルなど) は「C2 の疑い」として記録し、成功のダミーを返して
 * 検体が止まらないようにする。本物の相手には一度も届かない。
 *
 * ほかに記録するもの: プロセスの開始と終了、ファイルの作成・書き込み・削除 (永続化の場所は印を付ける)、
 * システムコール (execve・ファイル・通信・待ち受け・ptrace・モジュール・再起動など)。
 * 解析をじゃまする動き (ptrace でのデバッガの検出・長い sleep・再起動・全部のプロセスへの kill) は、
 * 成功したふりをしてかわす。最後に「まとめ」と、落としたファイルの SHA-256 を出す。
 *
 * 記録は、画面 (シリアル端末)・/dev/hvc0 (端末のアプリがファイルに保存する) に同時に書く。
 * 落としたファイルを持ち帰る設定のときは、/dev/hvc1 に tar で書く。
 *
 * 使い方: brlab run 設定ファイル (仮想マシンの起動時に brlab-boot から呼ばれる)
 * それ以外の名前で起動されたとき (偽のインターネットが返したダミーのプログラムとして) は、何もせずに終わる。
 *
 * ビルド: zig cc -target aarch64-linux-musl (x86_64-linux-musl) -O2 -static -o brlab brlab.c -lpthread -lm
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ptrace.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define CATCH_PORT 61000
#define TLS_PORT 61443
#define MAX_DROP_TOTAL (64L << 20)

/* ------------------------------------------------------------------ 設定 */

static char cfg_name[256] = "sample";
static int cfg_timeout = 120, cfg_trace = 1, cfg_slow = 1, cfg_root = 0, cfg_keep = 0;
static char cfg_args[1024];
static char sample_path[600];
static pid_t sample_pid, ssl_pid, my_pid;
static char my_exe[512];
static volatile int finished;

/* ------------------------------------------------------------------ 記録 */

static pthread_mutex_t log_mu = PTHREAD_MUTEX_INITIALIZER;
static int log_fd = -1;
static struct timespec t0;

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9;
}

static void write_all(int fd, const char *s, size_t n) {
    while (n > 0) {
        ssize_t w = write(fd, s, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        s += w;
        n -= (size_t) w;
    }
}

/* 端末 (virtconsole) が改行を \r\n に変えたりしないように、そのままのバイトで送る */
static void raw_tty(int fd) {
    struct termios t;
    if (fd >= 0 && tcgetattr(fd, &t) == 0) {
        cfmakeraw(&t);
        tcsetattr(fd, TCSANOW, &t);
    }
}

/* 1 行書く。種類 (DNS・通信・プロセスなど) と内容 */
static void logf_(const char *cat, const char *fmt, ...) {
    char msg[2048], line[2300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    int n = snprintf(line, sizeof line, "[%8.2f] %s: %s\n", now_s(), cat, msg);
    if (n < 0) return;
    if (n > (int) sizeof line - 1) n = sizeof line - 1;
    pthread_mutex_lock(&log_mu);
    write_all(1, line, (size_t) n);
    if (log_fd >= 0) write_all(log_fd, line, (size_t) n);
    pthread_mutex_unlock(&log_mu);
}

/* 見つけた怪しい動き (まとめに出す) */
#define MAX_FIND 300
static char *finds[MAX_FIND];
static int nfind, score, n_c2, n_persist, n_evade;

static void finding(int weight, int *counter, const char *fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&log_mu);
    for (int i = 0; i < nfind; i++) {
        if (strcmp(finds[i], msg) == 0) {
            pthread_mutex_unlock(&log_mu);
            return; /* 同じものは 1 回だけ */
        }
    }
    if (nfind < MAX_FIND) finds[nfind++] = strdup(msg);
    score += weight;
    if (counter) (*counter)++;
    pthread_mutex_unlock(&log_mu);
    logf_("★怪しい動き", "%s", msg);
}

/* 見せられる形にする (表示できない字は . 、長ければ切る) */
static void preview(const unsigned char *b, size_t n, char *out, size_t cap) {
    size_t printable = 0;
    for (size_t i = 0; i < n; i++) if (isprint(b[i]) || b[i] == '\r' || b[i] == '\n' || b[i] == '\t' || b[i] >= 0x80) printable++;
    size_t o = 0;
    if (n > 0 && printable * 10 >= n * 9) {
        for (size_t i = 0; i < n && o + 4 < cap; i++) {
            unsigned char c = b[i];
            if (c == '\r') continue;
            if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; continue; }
            out[o++] = (c < 0x20 || c == 0x7f) ? '.' : (char) c;
        }
    } else {
        o += (size_t) snprintf(out, cap, "(バイナリ) ");
        for (size_t i = 0; i < n && i < 48 && o + 4 < cap; i++) o += (size_t) snprintf(out + o, cap - o, "%02x ", b[i]);
    }
    if (o >= cap) o = cap - 1;
    out[o] = 0;
}

/* ------------------------------------------------------------------ SHA-256 */

typedef struct {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    size_t n;
} sha256_t;

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(sha256_t *s, const unsigned char *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t) p[i * 4] << 24 | (uint32_t) p[i * 4 + 1] << 16 | (uint32_t) p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(sha256_t *s) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, iv, sizeof iv);
    s->len = 0;
    s->n = 0;
}

static void sha_update(sha256_t *s, const void *data, size_t n) {
    const unsigned char *p = data;
    s->len += n;
    while (n > 0) {
        size_t k = 64 - s->n < n ? 64 - s->n : n;
        memcpy(s->buf + s->n, p, k);
        s->n += k; p += k; n -= k;
        if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
    }
}

static void sha_hex(sha256_t *s, char out[65]) {
    uint64_t bits = s->len * 8;
    unsigned char pad = 0x80, z = 0;
    sha_update(s, &pad, 1);
    while (s->n != 56) sha_update(s, &z, 1);
    unsigned char l[8];
    for (int i = 0; i < 8; i++) l[i] = (unsigned char) (bits >> (56 - i * 8));
    sha_update(s, l, 8);
    for (int i = 0; i < 8; i++) sprintf(out + i * 8, "%08x", s->h[i]);
}

static int file_sha(const char *path, char out[65], long *size) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    sha256_t s;
    sha_init(&s);
    unsigned char b[65536];
    long total = 0;
    ssize_t n;
    while ((n = read(fd, b, sizeof b)) > 0) { sha_update(&s, b, (size_t) n); total += n; }
    close(fd);
    sha_hex(&s, out);
    if (size) *size = total;
    return 0;
}

static const char *file_kind(const char *path) {
    unsigned char h[4] = {0};
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "?";
    ssize_t n = read(fd, h, 4);
    close(fd);
    if (n >= 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') return "実行ファイル (ELF)";
    if (n >= 2 && h[0] == '#' && h[1] == '!') return "スクリプト";
    if (n >= 2 && h[0] == 'M' && h[1] == 'Z') return "Windows の実行ファイル";
    return "データ";
}

/* ------------------------------------------------------------------ 名前と住所 (DNS の表・回した先の表) */

static pthread_mutex_t tab_mu = PTHREAD_MUTEX_INITIALIZER;

#define MAX_NAMES 4096
static struct { char name[256]; uint32_t ip; int count; } names[MAX_NAMES];
static int nnames;

/* その名前の偽の住所 (198.18.0.0/15 から順に)。host order */
static uint32_t fake_ip(const char *name) {
    pthread_mutex_lock(&tab_mu);
    for (int i = 0; i < nnames; i++) {
        if (strcasecmp(names[i].name, name) == 0) {
            names[i].count++;
            uint32_t ip = names[i].ip;
            pthread_mutex_unlock(&tab_mu);
            return ip;
        }
    }
    uint32_t ip = 0xC6120000u + 1 + (uint32_t) (nnames < MAX_NAMES ? nnames : MAX_NAMES - 1);
    if (nnames < MAX_NAMES) {
        snprintf(names[nnames].name, sizeof names[nnames].name, "%s", name);
        names[nnames].ip = ip;
        names[nnames].count = 1;
        nnames++;
    }
    pthread_mutex_unlock(&tab_mu);
    return ip;
}

static int name_of(uint32_t ip, char *out, size_t cap) {
    int ok = 0;
    pthread_mutex_lock(&tab_mu);
    for (int i = 0; i < nnames; i++) if (names[i].ip == ip) { snprintf(out, cap, "%s", names[i].name); ok = 1; break; }
    pthread_mutex_unlock(&tab_mu);
    return ok;
}

/* システムコールで回した先: 番号 i ↔ 127.(100+i/65536).(i/256%256).(i%256) */
#define MAX_REDIR 200000
static struct { uint32_t ip; uint16_t port; } *redir;
static int nredir;

static uint32_t redirect_addr(uint32_t ip, uint16_t port) {
    pthread_mutex_lock(&tab_mu);
    int i;
    for (i = 0; i < nredir; i++) if (redir[i].ip == ip && redir[i].port == port) break;
    if (i == nredir && nredir < MAX_REDIR) { redir[i].ip = ip; redir[i].port = port; nredir++; }
    pthread_mutex_unlock(&tab_mu);
    if (i >= MAX_REDIR) i = MAX_REDIR - 1;
    uint32_t idx = (uint32_t) i + 1;
    return (127u << 24) | ((100u + (idx >> 16)) << 16) | (((idx >> 8) & 255u) << 8) | (idx & 255u);
}

/* 受けた接続の先 (getsockname) が回したものなら、元の行き先に直す */
static int original_of(uint32_t ip, uint16_t port, uint32_t *oip, uint16_t *oport) {
    if ((ip >> 24) != 127 || ((ip >> 16) & 255) < 100 || port != CATCH_PORT) return 0;
    uint32_t idx = ((((ip >> 16) & 255) - 100) << 16) | (((ip >> 8) & 255) << 8) | (ip & 255);
    if (idx == 0) return 0;
    int ok = 0;
    pthread_mutex_lock(&tab_mu);
    if ((int) idx <= nredir) { *oip = redir[idx - 1].ip; *oport = redir[idx - 1].port; ok = 1; }
    pthread_mutex_unlock(&tab_mu);
    return ok;
}

static void ip_str(uint32_t ip, char *out) {
    sprintf(out, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

/* 行き先の見せ方 (名前があれば 名前 (住所)) と、名前を引かずに IP で直接つないだか */
static int describe(uint32_t ip, uint16_t port, char *out, size_t cap) {
    char n[256], a[20];
    ip_str(ip, a);
    if (name_of(ip, n, sizeof n)) {
        snprintf(out, cap, "%s:%u (%s)", n, port, a);
        return 0;
    }
    snprintf(out, cap, "%s:%u", a, port);
    return 1;
}

/* ------------------------------------------------------------------ C2 らしさの見分け */

#define MAX_DEST 512
static struct { char key[300]; double t[64]; int n, flagged; } dests[MAX_DEST];
static int ndest;

/* 同じ先へのくり返し: 4 回以上、間隔がそろっていればビーコン */
static void contact(const char *key) {
    double t = now_s();
    pthread_mutex_lock(&tab_mu);
    int i;
    for (i = 0; i < ndest; i++) if (strcmp(dests[i].key, key) == 0) break;
    if (i == ndest) {
        if (ndest == MAX_DEST) { pthread_mutex_unlock(&tab_mu); return; }
        snprintf(dests[i].key, sizeof dests[i].key, "%s", key);
        ndest++;
    }
    if (dests[i].n < 64) dests[i].t[dests[i].n++] = t;
    int n = dests[i].n, flag = 0;
    double mean = 0, sd = 0;
    if (n >= 4 && !dests[i].flagged) {
        for (int k = 1; k < n; k++) mean += dests[i].t[k] - dests[i].t[k - 1];
        mean /= (n - 1);
        for (int k = 1; k < n; k++) { double d = dests[i].t[k] - dests[i].t[k - 1] - mean; sd += d * d; }
        sd = sqrt(sd / (n - 1));
        if (mean > 0.3 && sd < mean * 0.3) { flag = 1; dests[i].flagged = 1; }
    }
    pthread_mutex_unlock(&tab_mu);
    if (flag) finding(4, &n_c2, "C2 の疑い (ビーコン): %s へ約 %.1f 秒ごとに %d 回つないだ", key, mean, n);
}

static double entropy(const char *s, size_t n) {
    int c[256] = {0};
    for (size_t i = 0; i < n; i++) c[(unsigned char) tolower((unsigned char) s[i])]++;
    double e = 0;
    for (int i = 0; i < 256; i++) if (c[i]) { double p = (double) c[i] / (double) n; e -= p * log2(p); }
    return e;
}

static const char *bad_port(unsigned port) {
    switch (port) {
        case 4444: case 4445: case 5555: case 1337: case 31337: case 12345: case 6666: case 7777: case 50050: case 2222:
            return "遠隔操作 (バックドア・RAT) によく使われる番号";
        case 6667: case 6668: case 6669: case 6697: return "IRC (ボットの指令によく使われる)";
        case 9050: case 9051: case 9001: case 9030: return "Tor";
        case 3333: case 14444: case 45700: case 5730: return "暗号通貨の採掘 (マイニング) のプール";
        case 23: case 2323: return "Telnet (IoT のボットがよく使う)";
        default: return NULL;
    }
}

static void check_name(const char *name) {
    static const char *svc[] = {"pastebin.com", "api.telegram.org", "discord.com", "discordapp.com", "ngrok", "duckdns.org",
                                "ddns.net", "hopto.org", "no-ip", "transfer.sh", "0x0.st", ".onion", "trycloudflare.com",
                                "portmap.io", "serveo.net", "github.io", "raw.githubusercontent.com", "workers.dev", NULL};
    for (int i = 0; svc[i]; i++) {
        if (strcasestr(name, svc[i])) {
            finding(2, &n_c2, "C2・持ち出しによく使われるサービスの名前を引いた: %s", name);
            break;
        }
    }
    /* いちばん長い部分 (ラベル) を調べる */
    const char *p = name;
    size_t longest = 0, total = strlen(name);
    const char *best = name;
    while (*p) {
        const char *d = strchr(p, '.');
        size_t len = d ? (size_t) (d - p) : strlen(p);
        if (len > longest) { longest = len; best = p; }
        if (!d) break;
        p = d + 1;
    }
    if (longest > 45 || total > 150) {
        finding(3, &n_c2, "C2 の疑い (DNS トンネル): とても長い名前を引いた %.80s…", name);
        return;
    }
    if (longest >= 12) {
        int vow = 0, dig = 0;
        for (size_t i = 0; i < longest; i++) {
            char c = (char) tolower((unsigned char) best[i]);
            if (strchr("aeiou", c)) vow++;
            if (isdigit((unsigned char) c)) dig++;
        }
        double e = entropy(best, longest);
        if (e > 3.4 && (vow * 10 < (int) longest * 3 || dig * 4 > (int) longest)) {
            finding(3, &n_c2, "C2 の疑い (DGA): でたらめに作ったような名前を引いた %s", name);
        }
    }
}

/* ------------------------------------------------------------------ DNS */

static int dns_name(const unsigned char *b, int n, int off, char *out, int cap) {
    int o = 0, jumps = 0;
    while (off < n) {
        int len = b[off];
        if (len == 0) { off++; break; }
        if ((len & 0xC0) == 0xC0) {
            if (off + 1 >= n || ++jumps > 8) return -1;
            off = ((len & 0x3F) << 8) | b[off + 1];
            continue;
        }
        if (off + 1 + len > n) return -1;
        if (o && o < cap - 1) out[o++] = '.';
        for (int i = 0; i < len && o < cap - 1; i++) out[o++] = (char) b[off + 1 + i];
        off += 1 + len;
    }
    out[o] = 0;
    return off;
}

/* DNS の問い合わせに答える。答えの長さ (答えないなら 0) */
static int dns_answer(const unsigned char *q, int n, unsigned char *r, const char *via) {
    if (n < 12 || (q[2] & 0x80)) return 0;
    char name[300];
    int off = dns_name(q, n, 12, name, sizeof name);
    if (off < 0 || off + 4 > n) return 0;
    int type = (q[off] << 8) | q[off + 1];
    int qend = off + 4;
    const char *tn = type == 1 ? "A" : type == 28 ? "AAAA" : type == 16 ? "TXT" : type == 15 ? "MX" : type == 5 ? "CNAME" : "その他";
    uint32_t ip = 0;
    if (type == 1 || type == 15) ip = fake_ip(name);
    char a[20] = "";
    if (ip) ip_str(ip, a);
    logf_("DNS", "%s (%s) を引いた%s%s → %s", name, tn, via ? " " : "", via ? via : "",
          type == 1 ? a : type == 16 ? "\"ok\" を返した" : type == 15 ? "mail の名前を返した" : "答えなし (この形には答えない)");
    check_name(name);
    memcpy(r, q, (size_t) qend);
    r[2] = 0x81 | (q[2] & 0x01);
    r[3] = 0x80;
    r[4] = 0; r[5] = 1; r[6] = 0; r[7] = 0; r[8] = 0; r[9] = 0; r[10] = 0; r[11] = 0;
    int o = qend;
    if (type == 1) {
        unsigned char ans[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4,
                               (unsigned char) (ip >> 24), (unsigned char) (ip >> 16), (unsigned char) (ip >> 8), (unsigned char) ip};
        memcpy(r + o, ans, sizeof ans);
        o += sizeof ans;
        r[7] = 1;
    } else if (type == 16) {
        unsigned char ans[] = {0xC0, 0x0C, 0, 16, 0, 1, 0, 0, 0, 60, 0, 3, 2, 'o', 'k'};
        memcpy(r + o, ans, sizeof ans);
        o += sizeof ans;
        r[7] = 1;
    } else if (type == 15) {
        unsigned char ans[] = {0xC0, 0x0C, 0, 15, 0, 1, 0, 0, 0, 60, 0, 4, 0, 10, 0xC0, 0x0C};
        memcpy(r + o, ans, sizeof ans);
        o += sizeof ans;
        r[7] = 1;
    }
    return o;
}

/* ------------------------------------------------------------------ 偽のインターネット (TCP) */

static unsigned char *dummy_exe;
static size_t dummy_exe_len;

static const unsigned short TCP_PORTS[] = {
    21, 22, 23, 25, 53, 80, 81, 110, 143, 443, 445, 465, 587, 993, 995, 1080, 1337, 1433, 1883, 2222, 2323, 3128, 3306,
    3333, 3389, 4443, 4444, 4445, 5000, 5222, 5555, 5900, 6379, 6666, 6667, 6668, 6669, 6697, 7547, 7777, 8000, 8008,
    8080, 8081, 8088, 8443, 8888, 9000, 9001, 9050, 9090, 9443, 9999, 10000, 12345, 14444, 20000, 31337, 50050, CATCH_PORT};

static int wait_read(int fd, int ms) {
    struct pollfd p = {fd, POLLIN, 0};
    int r;
    do r = poll(&p, 1, ms); while (r < 0 && errno == EINTR);
    return r > 0;
}

static void send_str(int fd, const char *s) {
    size_t n = strlen(s);
    while (n > 0) {
        ssize_t w = send(fd, s, n, MSG_NOSIGNAL);
        if (w <= 0) return;
        s += w;
        n -= (size_t) w;
    }
}

static void send_buf(int fd, const void *b, size_t n) {
    const char *p = b;
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) return;
        p += w;
        n -= (size_t) w;
    }
}

static int is_http(const unsigned char *b, size_t n) {
    static const char *m[] = {"GET ", "POST ", "PUT ", "HEAD ", "DELETE ", "OPTIONS ", "PATCH ", "CONNECT ", NULL};
    for (int i = 0; m[i]; i++) if (n >= strlen(m[i]) && memcmp(b, m[i], strlen(m[i])) == 0) return 1;
    return 0;
}

static void header(const char *h, const char *name, char *out, size_t cap) {
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = h; p && *p; ) {
        if (strncasecmp(p, name, nl) == 0 && p[nl] == ':') {
            p += nl + 1;
            while (*p == ' ') p++;
            size_t k = 0;
            while (p[k] && p[k] != '\r' && p[k] != '\n' && k + 1 < cap) { out[k] = p[k]; k++; }
            out[k] = 0;
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

static int looks_encoded(const unsigned char *b, size_t n) {
    if (n < 32) return 0;
    size_t ok = 0;
    for (size_t i = 0; i < n; i++) if (isalnum(b[i]) || b[i] == '+' || b[i] == '/' || b[i] == '=' || b[i] == '-' || b[i] == '_') ok++;
    return ok * 100 >= n * 95;
}

static void http_conn(int fd, unsigned char *buf, size_t have, const char *dest) {
    for (int req = 0; req < 200; req++) {
        /* ヘッダーの終わりまで読む */
        while (!memmem(buf, have, "\r\n\r\n", 4) && have < 65535) {
            if (!wait_read(fd, 10000)) return;
            ssize_t r = recv(fd, buf + have, 65535 - have, 0);
            if (r <= 0) return;
            have += (size_t) r;
        }
        buf[have] = 0;
        unsigned char *end = memmem(buf, have, "\r\n\r\n", 4);
        if (!end) return;
        size_t hlen = (size_t) (end - buf) + 4;
        char method[16] = "", path[1024] = "", host[256] = "", ua[300] = "", cl[32] = "", conn[64] = "";
        sscanf((char *) buf, "%15s %1023s", method, path);
        header((char *) buf, "Host", host, sizeof host);
        header((char *) buf, "User-Agent", ua, sizeof ua);
        header((char *) buf, "Content-Length", cl, sizeof cl);
        header((char *) buf, "Connection", conn, sizeof conn);
        long clen = atol(cl);
        if (clen < 0) clen = 0;
        size_t body_have = have - hlen;
        unsigned char *body = buf + hlen;
        while ((long) body_have < clen && hlen + body_have < 65535) {
            if (!wait_read(fd, 10000)) break;
            ssize_t r = recv(fd, buf + hlen + body_have, 65535 - hlen - body_have, 0);
            if (r <= 0) break;
            body_have += (size_t) r;
        }
        long skip = clen - (long) body_have;
        while (skip > 0) { /* 大きすぎる中身は読み捨てる */
            unsigned char junk[8192];
            if (!wait_read(fd, 10000)) break;
            ssize_t r = recv(fd, junk, sizeof junk, 0);
            if (r <= 0) break;
            skip -= r;
        }
        logf_("HTTP", "%s http://%s%s (行き先 %s、User-Agent: %s)", method, host[0] ? host : "?", path, dest, ua[0] ? ua : "なし");
        size_t used = (long) body_have < clen ? body_have : (size_t) clen;
        if (used > 0) {
            char pv[700];
            preview(body, used > 400 ? 400 : used, pv, sizeof pv);
            logf_("HTTP", "  送ってきた中身 %ld バイト: %s", clen, pv);
            if (looks_encoded(body, used)) finding(2, &n_c2, "C2 の疑い: エンコードした (base64 などの) データを %s へ送った", dest);
        }
        if (!ua[0]) finding(1, &n_c2, "C2 の疑い: User-Agent の無い HTTP の通信 (%s)", dest);
        static const char *panel[] = {"gate.php", "panel", "/bot", "cmd", "beacon", "/c2", "task", "upload.php", "post.php", "/api/v1/", NULL};
        for (int i = 0; panel[i]; i++) {
            if (strcasestr(path, panel[i])) { finding(2, &n_c2, "C2 の疑い: 指令の受け渡しによくある場所 %s%s", host, path); break; }
        }
        /* 返すもの */
        const char *ext = strrchr(path, '.');
        const char *q = strchr(path, '?');
        if (ext && q && ext > q) ext = NULL;
        const char *type = "text/html";
        const unsigned char *rb = (const unsigned char *) "<html><head><title>OK</title></head><body>OK</body></html>\n";
        size_t rl = strlen((const char *) rb);
        const char *what = "HTML のページ";
        static const unsigned char gif[] = {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff,
                                            '!', 0xf9, 4, 1, 0, 0, 0, 0, ',', 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 'D', 1, 0, ';'};
        if (ext && (!strcasecmp(ext, ".exe") || !strcasecmp(ext, ".elf") || !strcasecmp(ext, ".bin") || !strcasecmp(ext, ".so")
                    || !strcasecmp(ext, ".dll") || !strcasecmp(ext, ".x86") || !strcasecmp(ext, ".arm") || !strcasecmp(ext, ".arm7")
                    || !strcasecmp(ext, ".mips") || !strcasecmp(ext, ".x86_64") || !strcasecmp(ext, ".aarch64") || !strcasecmp(ext, ".i686"))
            && dummy_exe) {
            type = "application/octet-stream";
            rb = dummy_exe;
            rl = dummy_exe_len;
            what = "ダミーのプログラム (何もせずに終わるもの)";
            finding(2, NULL, "プログラムをダウンロードしようとした: http://%s%s", host, path);
        } else if (ext && (!strcasecmp(ext, ".sh") || !strcasecmp(ext, ".py") || !strcasecmp(ext, ".pl"))) {
            type = "text/plain";
            rb = (const unsigned char *) "#!/bin/sh\necho '[brlab] dummy script'\n";
            rl = strlen((const char *) rb);
            what = "ダミーのスクリプト";
            finding(2, NULL, "スクリプトをダウンロードしようとした: http://%s%s", host, path);
        } else if (ext && !strcasecmp(ext, ".json")) {
            type = "application/json"; rb = (const unsigned char *) "{}"; rl = 2; what = "空の JSON";
        } else if (ext && (!strcasecmp(ext, ".txt") || !strcasecmp(ext, ".php") || !strcasecmp(ext, ".asp"))) {
            type = "text/plain"; rb = (const unsigned char *) "OK"; rl = 2; what = "OK の文字";
        } else if (ext && (!strcasecmp(ext, ".gif") || !strcasecmp(ext, ".png") || !strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".ico"))) {
            type = "image/gif"; rb = gif; rl = sizeof gif; what = "小さな絵";
        }
        int close_after = strcasecmp(conn, "close") == 0 || strcmp(method, "HEAD") == 0;
        char h[400];
        snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nServer: Apache\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: %s\r\n\r\n",
                 type, rl, close_after ? "close" : "keep-alive");
        send_str(fd, h);
        if (strcmp(method, "HEAD") != 0) send_buf(fd, rb, rl);
        logf_("HTTP", "  → 200 OK のダミー (%s) を返した", what);
        if (close_after) return;
        /* 同じ接続の次の頼み */
        size_t consumed = hlen + used;
        if (consumed < have) {
            memmove(buf, buf + consumed, have - consumed);
            have -= consumed;
        } else {
            have = 0;
            if (!wait_read(fd, 15000)) return;
            ssize_t r = recv(fd, buf, 65535, 0);
            if (r <= 0) return;
            have = (size_t) r;
        }
        if (!is_http(buf, have)) return;
    }
}

/* TLS の ClientHello から行き先の名前 (SNI) を取り出す */
static void tls_sni(const unsigned char *b, size_t n, char *out, size_t cap) {
    out[0] = 0;
    if (n < 43 || b[0] != 0x16 || b[5] != 1) return;
    size_t p = 5 + 4 + 2 + 32;
    if (p >= n) return;
    p += 1 + b[p];
    if (p + 2 > n) return;
    p += 2 + ((b[p] << 8) | b[p + 1]);
    if (p + 1 > n) return;
    p += 1 + b[p];
    if (p + 2 > n) return;
    size_t ext_end = p + 2 + ((b[p] << 8) | b[p + 1]);
    p += 2;
    while (p + 4 <= n && p + 4 <= ext_end) {
        int type = (b[p] << 8) | b[p + 1], len = (b[p + 2] << 8) | b[p + 3];
        p += 4;
        if (type == 0 && p + 5 <= n) {
            int nl = (b[p + 3] << 8) | b[p + 4];
            size_t k;
            for (k = 0; k < (size_t) nl && k + 1 < cap && p + 5 + k < n; k++) out[k] = (char) b[p + 5 + k];
            out[k] = 0;
            return;
        }
        p += (size_t) len;
    }
}

/* 行き先の名前 (SNI) ごとの HTTPS の相手。偽の認証局 (仮想マシンの中だけで信頼させる) で、その名前の
   証明書を作り、openssl s_server を 127.0.0.2 の別の番号で動かす */
#define MAX_TLS 64
static struct { char name[256]; int port; } tls_be[MAX_TLS];
static int ntls;
static pthread_mutex_t tls_mu = PTHREAD_MUTEX_INITIALIZER;
static int have_ca;
#define MAX_HELPER 80
static pid_t helpers[MAX_HELPER];
static int nhelper;

static int is_helper(pid_t p) {
    if (p == ssl_pid) return 1;
    for (int i = 0; i < nhelper; i++) if (helpers[i] == p) return 1;
    return 0;
}

/* sh を使わずに、コマンドを動かして終わるまで待つ (名前が外から来るので、sh に渡さない) */
static int run_cmd(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0); dup2(nul, 1); dup2(nul, 2);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (p < 0) return -1;
    int st;
    while (waitpid(p, &st, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int valid_host(const char *n) {
    if (!n[0] || strlen(n) > 200) return 0;
    for (const char *c = n; *c; c++) if (!isalnum((unsigned char) *c) && *c != '.' && *c != '-' && *c != '_') return 0;
    return 1;
}

static int tls_port(const char *sni) {
    if (!have_ca || !valid_host(sni)) return TLS_PORT;
    pthread_mutex_lock(&tls_mu);
    for (int i = 0; i < ntls; i++) if (!strcasecmp(tls_be[i].name, sni)) { int p = tls_be[i].port; pthread_mutex_unlock(&tls_mu); return p; }
    if (ntls >= MAX_TLS) { pthread_mutex_unlock(&tls_mu); return TLS_PORT; }
    int port = TLS_PORT + 1 + ntls;
    char key[64], csr[64], crt[64], ext[64], subj[300], san[300], ports[16];
    snprintf(key, sizeof key, "/run/brlab/t%d.key", ntls);
    snprintf(csr, sizeof csr, "/run/brlab/t%d.csr", ntls);
    snprintf(crt, sizeof crt, "/run/brlab/t%d.crt", ntls);
    snprintf(ext, sizeof ext, "/run/brlab/t%d.ext", ntls);
    snprintf(subj, sizeof subj, "/CN=%s", sni);
    snprintf(san, sizeof san, "subjectAltName=DNS:%s\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n", sni);
    FILE *f = fopen(ext, "w");
    if (f) { fputs(san, f); fclose(f); }
    char *a1[] = {"openssl", "req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-subj", subj,
                  "-keyout", key, "-out", csr, NULL};
    char *a2[] = {"openssl", "x509", "-req", "-in", csr, "-CA", "/run/brlab/ca.crt", "-CAkey", "/run/brlab/ca.key",
                  "-CAcreateserial", "-days", "7", "-extfile", ext, "-out", crt, NULL};
    if (run_cmd(a1) != 0 || run_cmd(a2) != 0) { pthread_mutex_unlock(&tls_mu); return TLS_PORT; }
    snprintf(ports, sizeof ports, "127.0.0.2:%d", port);
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0); dup2(nul, 1); dup2(nul, 2);
        execlp("openssl", "openssl", "s_server", "-accept", ports, "-cert", crt, "-key", key, "-www", "-quiet",
               "-naccept", "100000", (char *) NULL);
        _exit(127);
    }
    if (p > 0 && nhelper < MAX_HELPER) helpers[nhelper++] = p;
    /* 待ち受けが始まるまで待つ */
    for (int i = 0; i < 100; i++) {
        int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t) port);
        a.sin_addr.s_addr = htonl(0x7F000002);
        int ok = connect(s, (struct sockaddr *) &a, sizeof a) == 0;
        close(s);
        if (ok) break;
        usleep(50000);
    }
    snprintf(tls_be[ntls].name, sizeof tls_be[ntls].name, "%s", sni);
    tls_be[ntls].port = port;
    ntls++;
    pthread_mutex_unlock(&tls_mu);
    return port;
}

static void tls_conn(int fd, unsigned char *buf, size_t have, const char *dest) {
    /* ClientHello がそろうまで読む */
    while (have >= 5 && have < 5 + (size_t) ((buf[3] << 8) | buf[4]) && have < 16384) {
        if (!wait_read(fd, 5000)) break;
        ssize_t r = recv(fd, buf + have, 16384 - have, 0);
        if (r <= 0) return;
        have += (size_t) r;
    }
    char sni[256];
    tls_sni(buf, have, sni, sizeof sni);
    logf_("HTTPS", "TLS の通信 %s (行き先の名前 SNI: %s)。中身は暗号なので見えない", dest, sni[0] ? sni : "なし");
    if (sni[0]) check_name(sni);
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t) (sni[0] ? tls_port(sni) : TLS_PORT));
    a.sin_addr.s_addr = htonl(0x7F000002);
    if (s < 0 || ssl_pid <= 0 || connect(s, (struct sockaddr *) &a, sizeof a) != 0) {
        logf_("HTTPS", "  TLS の相手を用意できなかったので閉じた");
        if (s >= 0) close(s);
        return;
    }
    send_buf(s, buf, have);
    long up = (long) have, down = 0;
    struct pollfd p[2] = {{fd, POLLIN, 0}, {s, POLLIN, 0}};
    unsigned char t[16384];
    while (poll(p, 2, 120000) > 0) {
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = recv(fd, t, sizeof t, 0);
            if (r <= 0) break;
            send_buf(s, t, (size_t) r);
            up += r;
        }
        if (p[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = recv(s, t, sizeof t, 0);
            if (r <= 0) break;
            send_buf(fd, t, (size_t) r);
            down += r;
        }
    }
    close(s);
    logf_("HTTPS", "  TLS の通信が終わった (%s、送った %ld バイト・受け取った %ld バイト。偽の証明書で答えた)", dest, up, down);
}

/* 相手が先に話す仕組み (FTP・SMTP など) と、そのあとのやり取り */
static void line_proto(int fd, unsigned port) {
    const char *greet = NULL, *name = "";
    switch (port) {
        case 21: greet = "220 FTP server ready\r\n"; name = "FTP"; break;
        case 25: case 587: case 2525: greet = "220 mail.example ESMTP ready\r\n"; name = "SMTP (メール)"; break;
        case 110: greet = "+OK POP3 ready\r\n"; name = "POP3"; break;
        case 143: greet = "* OK IMAP4rev1 ready\r\n"; name = "IMAP"; break;
        case 22: case 2222: greet = "SSH-2.0-OpenSSH_9.6\r\n"; name = "SSH"; break;
        case 23: case 2323: greet = "login: "; name = "Telnet"; break;
        default: break;
    }
    if (greet) {
        send_str(fd, greet);
        logf_("通信", "  %s として、はじめのあいさつを返した", name);
    }
}

static void line_reply(int fd, unsigned port, const char *line, int *in_data) {
    char up[16] = "";
    for (int i = 0; i < 15 && line[i] && line[i] != ' ' && line[i] != '\r' && line[i] != '\n'; i++) up[i] = (char) toupper((unsigned char) line[i]);
    if (port == 25 || port == 587 || port == 2525) {
        if (*in_data) {
            if (strcmp(line, ".") == 0 || strcmp(line, ".\r") == 0) { *in_data = 0; send_str(fd, "250 OK queued\r\n"); }
            return;
        }
        if (!strcmp(up, "DATA")) { *in_data = 1; send_str(fd, "354 go ahead\r\n"); }
        else if (!strcmp(up, "QUIT")) send_str(fd, "221 bye\r\n");
        else if (!strcmp(up, "EHLO")) send_str(fd, "250-mail.example\r\n250 AUTH LOGIN PLAIN\r\n");
        else if (!strcmp(up, "AUTH")) send_str(fd, "235 OK\r\n");
        else send_str(fd, "250 OK\r\n");
    } else if (port == 21) {
        if (!strcmp(up, "USER")) send_str(fd, "331 password please\r\n");
        else if (!strcmp(up, "PASS")) send_str(fd, "230 logged in\r\n");
        else if (!strcmp(up, "PASV")) send_str(fd, "502 not available\r\n");
        else if (!strcmp(up, "QUIT")) send_str(fd, "221 bye\r\n");
        else send_str(fd, "200 OK\r\n");
    } else if (port == 110) {
        send_str(fd, "+OK\r\n");
    } else if (port == 143) {
        char tag[32] = "*";
        sscanf(line, "%31s", tag);
        char r[80];
        snprintf(r, sizeof r, "%s OK done\r\n", tag);
        send_str(fd, r);
    } else if (!strcmp(up, "NICK") || !strcmp(up, "USER") || !strcmp(up, "JOIN") || !strcmp(up, "PING") || !strcmp(up, "PRIVMSG")) {
        if (!strcmp(up, "PING")) {
            char r[300];
            snprintf(r, sizeof r, "PONG %s\r\n", line + 5);
            send_str(fd, r);
        } else if (!strcmp(up, "NICK")) {
            char r[300];
            snprintf(r, sizeof r, ":irc.example 001 %s :Welcome\r\n", line + 5);
            send_str(fd, r);
        } else if (!strcmp(up, "JOIN")) {
            char r[300];
            snprintf(r, sizeof r, ":bot!bot@example JOIN %s\r\n", line + 5);
            send_str(fd, r);
        }
    }
}

static void *tcp_conn(void *arg) {
    int fd = (int) (intptr_t) arg;
    struct sockaddr_in me;
    socklen_t ml = sizeof me;
    getsockname(fd, (struct sockaddr *) &me, &ml);
    uint32_t ip = ntohl(me.sin_addr.s_addr);
    uint16_t port = ntohs(me.sin_port);
    uint32_t oip;
    uint16_t oport;
    int redirected = original_of(ip, port, &oip, &oport);
    if (redirected) { ip = oip; port = oport; }
    char dest[400];
    int direct = describe(ip, port, dest, sizeof dest);
    logf_("通信", "TCP の接続: %s%s → 偽のインターネットが受けた (本物には届かない)", dest, redirected ? " (システムコールで回した)" : "");
    contact(dest);
    if (direct && (ip >> 24) != 127) finding(2, &n_c2, "C2 の疑い: 名前を引かずに IP アドレスへ直接つないだ (%s)", dest);
    const char *bp = bad_port(port);
    if (bp) finding(3, &n_c2, "C2 の疑い: %s へつないだ (%s)", dest, bp);
    unsigned char *buf = malloc(65536 + 1);
    if (!buf) { close(fd); return NULL; }
    size_t have = 0;
    long total = 0;
    int chunks = 0, in_data = 0;
    if (!wait_read(fd, 1500)) line_proto(fd, port);
    for (;;) {
        if (!wait_read(fd, (cfg_timeout + 30) * 1000)) break;
        ssize_t r = recv(fd, buf + have, 65535 - have, 0);
        if (r <= 0) break;
        have += (size_t) r;
        total += r;
        if (chunks == 0 && port == 53 && have >= 2) {
            /* TCP の DNS: 2 バイトの長さ + 問い合わせ */
            size_t ql = (size_t) ((buf[0] << 8) | buf[1]);
            while (have < ql + 2 && have < 4096) {
                if (!wait_read(fd, 5000)) break;
                ssize_t r2 = recv(fd, buf + have, 4096 - have, 0);
                if (r2 <= 0) break;
                have += (size_t) r2;
            }
            unsigned char ans[4300];
            int al = have >= ql + 2 ? dns_answer(buf + 2, (int) ql, ans + 2, "(TCP)") : 0;
            if (al > 0) {
                ans[0] = (unsigned char) (al >> 8);
                ans[1] = (unsigned char) al;
                send_buf(fd, ans, (size_t) al + 2);
            }
            total = -1;
            break;
        }
        if (chunks == 0 && is_http(buf, have)) {
            http_conn(fd, buf, have, dest);
            have = 0;
            total = -1;
            break;
        }
        if (chunks == 0 && have >= 3 && buf[0] == 0x16 && buf[1] == 0x03) {
            tls_conn(fd, buf, have, dest);
            total = -1;
            break;
        }
        if (chunks < 30) {
            char pv[700];
            preview(buf, have > 300 ? 300 : have, pv, sizeof pv);
            logf_("通信", "  %s から受け取った %zu バイト: %s", dest, have, pv);
        } else if (chunks == 30) {
            logf_("通信", "  %s からの受け取りが多いので、ここからは数えるだけにする", dest);
        }
        if (chunks == 0 && (!strncmp((char *) buf, "NICK ", 5) || !strncmp((char *) buf, "USER ", 5) || !strncmp((char *) buf, "PASS ", 5))) {
            finding(4, &n_c2, "C2 の疑い (IRC ボット): %s で IRC の指令の部屋に入ろうとした", dest);
        }
        /* 行ごとの返事 (FTP・SMTP・IRC など) */
        buf[have] = 0;
        char *s = (char *) buf, *nl;
        while ((nl = strchr(s, '\n'))) {
            *nl = 0;
            if (nl > s && nl[-1] == '\r') nl[-1] = 0;
            line_reply(fd, port, s, &in_data);
            s = nl + 1;
        }
        have = 0;
        chunks++;
    }
    if (total >= 0) logf_("通信", "  %s との接続が閉じた (受け取った合計 %ld バイト)", dest, total);
    free(buf);
    close(fd);
    return NULL;
}

static volatile int tcp_ready, udp_ready, files_ready;

static void *tcp_server(void *arg) {
    (void) arg;
    /* 1〜1024 の番号すべてと、よく使われるほかの番号 */
    int nl = (int) (sizeof TCP_PORTS / sizeof TCP_PORTS[0]);
    int n = 1024 + nl;
    unsigned short *ports = calloc((size_t) n, sizeof *ports);
    int m = 0;
    for (int i = 1; i <= 1024; i++) ports[m++] = (unsigned short) i;
    for (int i = 0; i < nl; i++) if (TCP_PORTS[i] > 1024) ports[m++] = TCP_PORTS[i];
    n = m;
    struct pollfd *p = calloc((size_t) n, sizeof *p);
    int k = 0;
    for (int i = 0; i < n; i++) {
        int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons(ports[i]);
        if (bind(s, (struct sockaddr *) &a, sizeof a) != 0 || listen(s, 64) != 0) { close(s); continue; }
        p[k].fd = s;
        p[k].events = POLLIN;
        k++;
    }
    tcp_ready = 1;
    logf_("準備", "偽のインターネット: TCP の %d 個の番号で待ち受けた%s", k,
          cfg_trace ? " (システムコールの見張りで、ほかの番号への接続もここへ回す)" : " (ほかの番号への接続は断られる)");
    while (!finished) {
        if (poll(p, (nfds_t) k, 1000) <= 0) continue;
        for (int i = 0; i < k; i++) {
            if (!(p[i].revents & POLLIN)) continue;
            int c = accept4(p[i].fd, NULL, NULL, SOCK_CLOEXEC);
            if (c < 0) continue;
            pthread_t t;
            pthread_attr_t at;
            pthread_attr_init(&at);
            pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&at, 256 * 1024);
            if (pthread_create(&t, &at, tcp_conn, (void *) (intptr_t) c) != 0) close(c);
            pthread_attr_destroy(&at);
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ 偽のインターネット (UDP) */

static void *next_cmsg(struct msghdr *m, struct cmsghdr *c) {
    unsigned char *end = (unsigned char *) m->msg_control + m->msg_controllen;
    unsigned char *n = (unsigned char *) c + CMSG_ALIGN(c->cmsg_len);
    if (c->cmsg_len < sizeof *c || n + sizeof(struct cmsghdr) > end) return NULL;
    return n;
}

static void *udp_server(void *arg) {
    (void) arg;
    static const unsigned short ports[] = {53, 123, 1900, 5353, 69, 161, CATCH_PORT};
    int n = (int) (sizeof ports / sizeof ports[0]);
    struct pollfd p[16];
    int port_of[16], k = 0;
    for (int i = 0; i < n; i++) {
        int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        int one = 1;
        setsockopt(s, IPPROTO_IP, IP_PKTINFO, &one, sizeof one);
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons(ports[i]);
        if (bind(s, (struct sockaddr *) &a, sizeof a) != 0) { close(s); continue; }
        p[k].fd = s;
        p[k].events = POLLIN;
        port_of[k] = ports[i];
        k++;
    }
    udp_ready = 1;
    unsigned char b[4096], r[4200];
    while (!finished) {
        if (poll(p, (nfds_t) k, 1000) <= 0) continue;
        for (int i = 0; i < k; i++) {
            if (!(p[i].revents & POLLIN)) continue;
            struct sockaddr_in from;
            char cbuf[256];
            struct iovec iov = {b, sizeof b};
            struct msghdr mh = {0};
            mh.msg_name = &from;
            mh.msg_namelen = sizeof from;
            mh.msg_iov = &iov;
            mh.msg_iovlen = 1;
            mh.msg_control = cbuf;
            mh.msg_controllen = sizeof cbuf;
            ssize_t len = recvmsg(p[i].fd, &mh, 0);
            if (len <= 0) continue;
            struct in_addr dst = {0};
            for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = (struct cmsghdr *) next_cmsg(&mh, c)) {
                if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) dst = ((struct in_pktinfo *) CMSG_DATA(c))->ipi_addr;
            }
            uint32_t ip = ntohl(dst.s_addr), oip;
            uint16_t port = (uint16_t) port_of[i], oport;
            int redirected = original_of(ip, port, &oip, &oport);
            if (redirected) { ip = oip; port = oport; }
            char dest[400];
            describe(ip, port, dest, sizeof dest);
            int rl = 0;
            if (port == 53) {
                char via[420] = "";
                if (ip != 0x7F000001) snprintf(via, sizeof via, "(DNS の相手 %s を直接指定)", dest);
                rl = dns_answer(b, (int) len, r, via[0] ? via : NULL);
            } else {
                char pv[700];
                preview(b, (size_t) (len > 300 ? 300 : len), pv, sizeof pv);
                logf_("通信", "UDP: %s へ %zd バイト送った: %s (偽のインターネットが受けた)", dest, len, pv);
                contact(dest);
                const char *bp = bad_port(port);
                if (bp) finding(3, &n_c2, "C2 の疑い: UDP で %s へ送った (%s)", dest, bp);
            }
            if (rl > 0) {
                /* 問い合わせた先の住所から返す (相手が確かめても合うように) */
                char ob[CMSG_SPACE(sizeof(struct in_pktinfo))];
                memset(ob, 0, sizeof ob);
                struct iovec oi = {r, (size_t) rl};
                struct msghdr om = {0};
                om.msg_name = &from;
                om.msg_namelen = sizeof from;
                om.msg_iov = &oi;
                om.msg_iovlen = 1;
                om.msg_control = ob;
                om.msg_controllen = sizeof ob;
                struct cmsghdr *c = CMSG_FIRSTHDR(&om);
                c->cmsg_level = IPPROTO_IP;
                c->cmsg_type = IP_PKTINFO;
                c->cmsg_len = CMSG_LEN(sizeof(struct in_pktinfo));
                ((struct in_pktinfo *) CMSG_DATA(c))->ipi_spec_dst = dst;
                sendmsg(p[i].fd, &om, 0);
            }
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ プロセスの見張り */

#define MAX_PROC 8192
static struct { pid_t pid; char name[64]; } procs[MAX_PROC];
static int nproc;
static pid_t baseline[2048];
static int nbase;
static int n_started;

static int is_baseline(pid_t p) {
    for (int i = 0; i < nbase; i++) if (baseline[i] == p) return 1;
    return 0;
}

static int read_small(const char *path, char *out, size_t cap) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, cap - 1);
    close(fd);
    if (n < 0) return -1;
    out[n] = 0;
    return (int) n;
}

static int proc_info(pid_t pid, pid_t *ppid, char *comm, size_t ccap) {
    char path[64], st[1024];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    if (read_small(path, st, sizeof st) <= 0) return -1;
    char *l = strchr(st, '('), *r = strrchr(st, ')');
    if (!l || !r) return -1;
    size_t n = (size_t) (r - l - 1);
    if (n >= ccap) n = ccap - 1;
    memcpy(comm, l + 1, n);
    comm[n] = 0;
    int pp = 0;
    sscanf(r + 2, "%*c %d", &pp);
    *ppid = pp;
    return 0;
}

/* その pid が、解析している検体から生まれたものか (親をたどる) */
static int known_proc(pid_t pid) {
    for (int i = 0; i < nproc; i++) if (procs[i].pid == pid) return 1;
    return 0;
}

static int proc_sid(pid_t pid) {
    char path[64], st[1024];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    if (read_small(path, st, sizeof st) <= 0) return -1;
    char *r = strrchr(st, ')');
    int pp = 0, pg = 0, sid = -1;
    if (r) sscanf(r + 2, "%*c %d %d %d", &pp, &pg, &sid);
    return sid;
}

/* 親をたどる。親が先に終わったもの (init に引き取られたもの) も、検体の会話 (セッション) の番号で見分ける */
static int from_sample(pid_t pid) {
    if (sample_pid > 0 && proc_sid(pid) == sample_pid) return 1;
    for (int depth = 0; depth < 64 && pid > 1; depth++) {
        if (pid == sample_pid || known_proc(pid)) return 1;
        if (pid == my_pid || is_helper(pid) || is_baseline(pid)) return 0;
        pid_t pp;
        char c[64];
        if (proc_info(pid, &pp, c, sizeof c) != 0) return 0;
        pid = pp;
    }
    return 0;
}

static void snapshot_baseline(void) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        pid_t p = (pid_t) atoi(e->d_name);
        if (p > 0 && nbase < 2048) baseline[nbase++] = p;
    }
    if (d) closedir(d);
}

static int sample_alive(void) {
    int alive = 0;
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        pid_t p = (pid_t) atoi(e->d_name);
        if (p <= 0 || is_baseline(p) || p == my_pid || is_helper(p)) continue;
        char st[64], path[64];
        snprintf(path, sizeof path, "/proc/%d/stat", p);
        if (read_small(path, st, sizeof st) > 0 && from_sample(p)) { alive = 1; break; }
    }
    if (d) closedir(d);
    return alive;
}

/* 検体から生まれたプロセスを全部止める */
static void kill_sample(void) {
    for (int round = 0; round < 5; round++) {
        int any = 0;
        DIR *d = opendir("/proc");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            pid_t p = (pid_t) atoi(e->d_name);
            if (p <= 1 || is_baseline(p) || p == my_pid || is_helper(p)) continue;
            pid_t pp;
            char c[64];
            if (proc_info(p, &pp, c, sizeof c) != 0) continue;
            if (pp == 2 || p == 2) continue; /* カーネルのスレッド */
            if (kill(p, SIGKILL) == 0) any = 1;
        }
        if (d) closedir(d);
        if (!any) break;
        usleep(200000);
    }
}

static void *proc_watch(void *arg) {
    (void) arg;
    while (!finished) {
        DIR *d = opendir("/proc");
        struct dirent *e;
        /* 生きているかの印 */
        static unsigned char alive[MAX_PROC];
        memset(alive, 0, sizeof alive);
        while (d && (e = readdir(d))) {
            pid_t p = (pid_t) atoi(e->d_name);
            if (p <= 0 || is_baseline(p) || p == my_pid || is_helper(p)) continue;
            int i;
            for (i = 0; i < nproc; i++) if (procs[i].pid == p) break;
            if (i < nproc) { alive[i] = 1; continue; }
            pid_t pp;
            char comm[64];
            if (proc_info(p, &pp, comm, sizeof comm) != 0) continue;
            if (pp == 2 || is_helper(pp)) continue;
            if (!from_sample(p)) continue;
            char path[64], exe[512] = "", cmd[1024] = "", status[2048] = "";
            snprintf(path, sizeof path, "/proc/%d/exe", p);
            ssize_t n = readlink(path, exe, sizeof exe - 1);
            if (n > 0) exe[n] = 0;
            if (p == sample_pid && !strcmp(exe, my_exe)) continue; /* まだ検体に入れ替わっていない */
            snprintf(path, sizeof path, "/proc/%d/cmdline", p);
            int cn = read_small(path, cmd, sizeof cmd);
            for (int k = 0; k < cn - 1; k++) if (!cmd[k]) cmd[k] = ' ';
            snprintf(path, sizeof path, "/proc/%d/status", p);
            int uid = -1;
            if (read_small(path, status, sizeof status) > 0) {
                char *u = strstr(status, "\nUid:");
                if (u) uid = atoi(u + 5);
            }
            if (nproc < MAX_PROC) {
                procs[nproc].pid = p;
                snprintf(procs[nproc].name, sizeof procs[nproc].name, "%s", comm);
                alive[nproc] = 1;
                nproc++;
            }
            n_started++;
            logf_("プロセス", "始まった pid=%d 親=%d uid=%d 名前=%s 実体=%s 引数=%.300s", p, pp, uid, comm, exe[0] ? exe : "?", cmd);
            if (strstr(exe, "(deleted)")) finding(3, &n_evade, "自分のファイルを消してから動いている (pid %d %s)", p, exe);
            if (comm[0] == '[' || (cmd[0] == '[' && strchr(cmd, ']'))) finding(3, &n_evade, "カーネルのスレッドのふりをした名前 (pid %d %s)", p, cmd);
            if (strcmp(exe, sample_path) != 0 && (!strncmp(exe, "/tmp/", 5) || !strncmp(exe, "/dev/shm/", 9) || !strncmp(exe, "/var/tmp/", 9)))
                finding(2, NULL, "一時フォルダの中のプログラムを動かした (%s)", exe);
        }
        if (d) closedir(d);
        for (int i = 0; i < nproc; i++) {
            if (procs[i].pid && !alive[i]) {
                logf_("プロセス", "終わった pid=%d (%s)", procs[i].pid, procs[i].name);
                procs[i].pid = 0;
            }
        }
        usleep(100000);
    }
    return NULL;
}

/* ------------------------------------------------------------------ ファイルの見張り */

#define MAX_WATCH 16384
static char *wpath[MAX_WATCH];
static int ifd = -1;
#define MAX_DROP 2048
static char *dropped[MAX_DROP];
static int ndropped;

static const char *WATCH_ROOTS[] = {"/tmp", "/var/tmp", "/dev/shm", "/root", "/home", "/etc", "/usr/bin", "/usr/sbin", "/usr/local",
                                    "/usr/lib", "/bin", "/sbin", "/lib", "/var/spool", "/var/www", "/opt", "/run/user", NULL};

static void watch_tree(const char *path, int depth) {
    if (depth > 12) return;
    int wd = inotify_add_watch(ifd, path, IN_CREATE | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM | IN_ATTRIB | IN_DONT_FOLLOW | IN_ONLYDIR);
    if (wd < 0 || wd >= MAX_WATCH) return;
    free(wpath[wd]);
    wpath[wd] = strdup(path);
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        if (e->d_type != DT_DIR) continue;
        char sub[1024];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        watch_tree(sub, depth + 1);
    }
    closedir(d);
}

static void note_drop(const char *p, int deleted) {
    pthread_mutex_lock(&tab_mu);
    int i;
    for (i = 0; i < ndropped; i++) if (dropped[i] && strcmp(dropped[i], p) == 0) break;
    if (deleted) {
        if (i < ndropped) { free(dropped[i]); dropped[i] = NULL; }
    } else if (i == ndropped && ndropped < MAX_DROP) {
        dropped[ndropped++] = strdup(p);
    }
    pthread_mutex_unlock(&tab_mu);
}

static void persistence(const char *p) {
    static const struct { const char *pre, *what; } P[] = {
        {"/etc/crontabs", "cron (決まった時刻に動かす)"}, {"/var/spool/cron", "cron (決まった時刻に動かす)"},
        {"/etc/cron", "cron (決まった時刻に動かす)"}, {"/etc/init.d", "起動のときに動かすサービス"},
        {"/etc/local.d", "起動のときに動かすスクリプト"}, {"/etc/runlevels", "起動のときに動かすサービス"},
        {"/etc/rc.local", "起動のときに動かすスクリプト"}, {"/etc/systemd", "systemd のサービス"},
        {"/lib/systemd", "systemd のサービス"}, {"/etc/inittab", "init の設定"}, {"/etc/profile", "ログインのときに動かす設定"},
        {"/etc/ld.so.preload", "すべてのプログラムに読み込ませる (LD_PRELOAD の乗っ取り)"},
        {"/etc/passwd", "ユーザーの追加・書き換え"}, {"/etc/shadow", "パスワードの書き換え"}, {"/etc/sudoers", "管理者の権限の書き換え"},
        {"/etc/doas", "管理者の権限の書き換え"}, {"/etc/hosts", "名前と住所の対応の書き換え"}, {"/etc/resolv.conf", "DNS の相手の書き換え"},
        {"/etc/xdg/autostart", "デスクトップの自動起動"}, {NULL, NULL}};
    for (int i = 0; P[i].pre; i++) {
        if (!strncmp(p, P[i].pre, strlen(P[i].pre))) { finding(4, &n_persist, "永続化の疑い: %s を書き換えた (%s)", p, P[i].what); return; }
    }
    const char *base = strrchr(p, '/');
    base = base ? base + 1 : p;
    if (!strcmp(base, ".bashrc") || !strcmp(base, ".profile") || !strcmp(base, ".bash_profile") || !strcmp(base, ".ashrc"))
        finding(3, &n_persist, "永続化の疑い: %s を書き換えた (ログインのときに動かす)", p);
    if (strstr(p, "/.ssh/authorized_keys")) finding(4, &n_persist, "永続化の疑い: %s に SSH の鍵を置いた (外から入れるようにする)", p);
    if (strstr(p, "/.config/autostart")) finding(3, &n_persist, "永続化の疑い: %s (デスクトップの自動起動)", p);
}

static void *file_watch(void *arg) {
    (void) arg;
    ifd = inotify_init1(IN_CLOEXEC);
    if (ifd < 0) { files_ready = 1; logf_("準備", "ファイルの見張りを始められなかった"); return NULL; }
    for (int i = 0; WATCH_ROOTS[i]; i++) watch_tree(WATCH_ROOTS[i], 0);
    files_ready = 1;
    logf_("準備", "ファイルの見張りを始めた");
    char buf[65536] __attribute__((aligned(8)));
    struct pollfd p = {ifd, POLLIN, 0};
    while (!finished) {
        if (poll(&p, 1, 500) <= 0) continue;
        ssize_t n = read(ifd, buf, sizeof buf);
        for (char *q = buf; n > 0 && q < buf + n; ) {
            struct inotify_event *ev = (struct inotify_event *) q;
            q += sizeof *ev + ev->len;
            if (ev->wd < 0 || ev->wd >= MAX_WATCH || !wpath[ev->wd]) continue;
            char path[2048];
            snprintf(path, sizeof path, "%s/%s", wpath[ev->wd], ev->len ? ev->name : "");
            if (!strncmp(path, "/run/brlab", 10) || strstr(path, "/brlab-sample/")) continue;
            const char *what = NULL;
            int dir = ev->mask & IN_ISDIR;
            if (ev->mask & IN_CREATE) {
                what = dir ? "フォルダを作った" : NULL; /* ファイルは書き終わり (IN_CLOSE_WRITE) で出す */
                if (dir) watch_tree(path, 0);
                else note_drop(path, 0);
            } else if (ev->mask & IN_CLOSE_WRITE) {
                what = "書き込んだ";
                note_drop(path, 0);
            } else if (ev->mask & IN_DELETE) {
                what = dir ? "フォルダを消した" : "消した";
                note_drop(path, 1);
            } else if (ev->mask & IN_MOVED_TO) {
                what = "名前を変えて置いた";
                if (dir) watch_tree(path, 0); else note_drop(path, 0);
            } else if (ev->mask & IN_MOVED_FROM) {
                what = "名前を変えて動かした (元の場所)";
                note_drop(path, 1);
            } else if (ev->mask & IN_ATTRIB) {
                struct stat st;
                if (!dir && stat(path, &st) == 0 && (st.st_mode & 0111)) what = "権限を変えた (実行できるようにした)";
            }
            if (!what) continue;
            logf_("ファイル", "%s: %s", what, path);
            if (!(ev->mask & (IN_DELETE | IN_MOVED_FROM))) persistence(path);
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ システムコールの見張り (ptrace) */

#if defined(__x86_64__)
#define SYS_OPEN 2
#define SYS_OPENAT 257
#define SYS_CREAT 85
#define SYS_UNLINK 87
#define SYS_UNLINKAT 263
#define SYS_RENAME 82
#define SYS_RENAMEAT 264
#define SYS_RENAMEAT2 316
#define SYS_CHMOD 90
#define SYS_FCHMODAT 268
#define SYS_EXECVE 59
#define SYS_EXECVEAT 322
#define SYS_CONNECT 42
#define SYS_SENDTO 44
#define SYS_BIND 49
#define SYS_LISTEN 50
#define SYS_SOCKET 41
#define SYS_PTRACE 101
#define SYS_NANOSLEEP 35
#define SYS_CLOCK_NANOSLEEP 230
#define SYS_KILL 62
#define SYS_REBOOT 169
#define SYS_INIT_MODULE 175
#define SYS_FINIT_MODULE 313
#define SYS_PRCTL 157
#elif defined(__aarch64__)
#define SYS_OPEN (-100)
#define SYS_OPENAT 56
#define SYS_CREAT (-101)
#define SYS_UNLINK (-102)
#define SYS_UNLINKAT 35
#define SYS_RENAME (-103)
#define SYS_RENAMEAT 38
#define SYS_RENAMEAT2 276
#define SYS_CHMOD (-104)
#define SYS_FCHMODAT 53
#define SYS_EXECVE 221
#define SYS_EXECVEAT 281
#define SYS_CONNECT 203
#define SYS_SENDTO 206
#define SYS_BIND 200
#define SYS_LISTEN 201
#define SYS_SOCKET 198
#define SYS_PTRACE 117
#define SYS_NANOSLEEP 101
#define SYS_CLOCK_NANOSLEEP 115
#define SYS_KILL 129
#define SYS_REBOOT 142
#define SYS_INIT_MODULE 105
#define SYS_FINIT_MODULE 273
#define SYS_PRCTL 167
#ifndef NT_ARM_SYSTEM_CALL
#define NT_ARM_SYSTEM_CALL 0x404
#endif
#else
#error "x86_64 か aarch64 だけ"
#endif

#ifndef PTRACE_GET_SYSCALL_INFO
#define PTRACE_GET_SYSCALL_INFO 0x420e
#endif

struct sc_info {
    uint8_t op;
    uint8_t pad[3];
    uint32_t arch;
    uint64_t ip, sp;
    union {
        struct { uint64_t nr, args[6]; } entry;
        struct { int64_t rval; uint8_t is_error; } exit;
        struct { uint64_t nr, args[6]; uint32_t ret; } seccomp;
    } u;
};

#define MAX_TID 4096
static struct tstate {
    pid_t tid;
    long nr;
    uint64_t a[6];
    int skip;          /* 入口で止めたので、出口で返す値を ret にする */
    long ret;
    uint64_t restore;  /* 出口で元に戻すメモリ */
    unsigned char saved[16];
    int saved_len;
} ts[MAX_TID];
static int n_sleep_cut, n_traced;

static struct tstate *tget(pid_t tid) {
    for (int i = 0; i < MAX_TID; i++) if (ts[i].tid == tid) return &ts[i];
    for (int i = 0; i < MAX_TID; i++) if (ts[i].tid == 0) { memset(&ts[i], 0, sizeof ts[i]); ts[i].tid = tid; ts[i].nr = -1; return &ts[i]; }
    return NULL;
}

static void tdrop(pid_t tid) {
    for (int i = 0; i < MAX_TID; i++) if (ts[i].tid == tid) ts[i].tid = 0;
}

static int peek(pid_t pid, uint64_t addr, void *out, size_t n) {
    unsigned char *o = out;
    for (size_t i = 0; i < n; i += sizeof(long)) {
        errno = 0;
        long w = ptrace(PTRACE_PEEKDATA, pid, (void *) (uintptr_t) (addr + i), NULL);
        if (errno) return -1;
        size_t k = n - i < sizeof w ? n - i : sizeof w;
        memcpy(o + i, &w, k);
    }
    return 0;
}

static int poke(pid_t pid, uint64_t addr, const void *in, size_t n) {
    const unsigned char *s = in;
    for (size_t i = 0; i < n; i += sizeof(long)) {
        long w;
        size_t k = n - i < sizeof w ? n - i : sizeof w;
        if (k < sizeof w && peek(pid, addr + i, &w, sizeof w) != 0) return -1;
        memcpy(&w, s + i, k);
        if (ptrace(PTRACE_POKEDATA, pid, (void *) (uintptr_t) (addr + i), (void *) w) != 0) return -1;
    }
    return 0;
}

static void peek_str(pid_t pid, uint64_t addr, char *out, size_t cap) {
    size_t o = 0;
    out[0] = 0;
    if (!addr) return;
    while (o + 1 < cap) {
        long w;
        if (peek(pid, addr + o, &w, sizeof w) != 0) break;
        unsigned char *c = (unsigned char *) &w;
        size_t k;
        for (k = 0; k < sizeof w && o + 1 < cap; k++) {
            if (!c[k]) { out[o] = 0; return; }
            out[o++] = (char) c[k];
        }
    }
    out[o] = 0;
}

/* システムコールを行わずに、ret を返したことにする (入口で呼ぶ) */
static void skip_syscall(pid_t tid, struct tstate *t, long ret) {
#if defined(__x86_64__)
    struct user_regs_struct r;
    if (ptrace(PTRACE_GETREGS, tid, NULL, &r) == 0) {
        r.orig_rax = (unsigned long long) -1;
        ptrace(PTRACE_SETREGS, tid, NULL, &r);
    }
#else
    int n = -1;
    struct iovec v = {&n, sizeof n};
    ptrace(PTRACE_SETREGSET, tid, (void *) NT_ARM_SYSTEM_CALL, &v);
#endif
    t->skip = 1;
    t->ret = ret;
}

static void set_ret(pid_t tid, long ret) {
#if defined(__x86_64__)
    struct user_regs_struct r;
    if (ptrace(PTRACE_GETREGS, tid, NULL, &r) == 0) {
        r.rax = (unsigned long long) ret;
        ptrace(PTRACE_SETREGS, tid, NULL, &r);
    }
#else
    struct { uint64_t regs[31], sp, pc, pstate; } r;
    struct iovec v = {&r, sizeof r};
    if (ptrace(PTRACE_GETREGSET, tid, (void *) NT_PRSTATUS, &v) == 0) {
        r.regs[0] = (uint64_t) ret;
        ptrace(PTRACE_SETREGSET, tid, (void *) NT_PRSTATUS, &v);
    }
#endif
}

static int writing(long flags) {
    return (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC)) != 0;
}

static void sys_path(pid_t tid, uint64_t a, char *out, size_t cap) {
    peek_str(tid, a, out, cap);
}

/* ソケットの住所 (connect・sendto・bind) を読み、外への接続なら偽のインターネットへ回す */
static void sock_addr(pid_t pid, struct tstate *t, uint64_t addr, uint64_t len, const char *verb, int rewrite) {
    if (!addr || len < 2) return;
    unsigned char sa[28];
    size_t n = len > sizeof sa ? sizeof sa : (size_t) len;
    if (peek(pid, addr, sa, n) != 0) return;
    int fam = sa[0] | (sa[1] << 8);
    if (fam == AF_INET && n >= 8) {
        uint16_t port = (uint16_t) ((sa[2] << 8) | sa[3]);
        uint32_t ip = ((uint32_t) sa[4] << 24) | ((uint32_t) sa[5] << 16) | ((uint32_t) sa[6] << 8) | sa[7];
        char d[400];
        describe(ip, port, d, sizeof d);
        if ((ip >> 24) == 127 || ip == 0) {
            logf_("動き", "pid %d が %s %s (この仮想マシンの中)", pid, verb, d);
            return;
        }
        if (!rewrite) {
            logf_("動き", "pid %d が %s %s", pid, verb, d);
            return;
        }
        uint32_t to = redirect_addr(ip, port);
        unsigned char nsa[8];
        memcpy(nsa, sa, 8);
        nsa[2] = CATCH_PORT >> 8;
        nsa[3] = CATCH_PORT & 255;
        nsa[4] = (unsigned char) (to >> 24); nsa[5] = (unsigned char) (to >> 16); nsa[6] = (unsigned char) (to >> 8); nsa[7] = (unsigned char) to;
        memcpy(t->saved, sa, 8);
        t->saved_len = 8;
        t->restore = addr;
        if (poke(pid, addr, nsa, 8) == 0) logf_("動き", "pid %d が %s %s → 偽のインターネットへ回した", pid, verb, d);
        else t->restore = 0;
    } else if (fam == AF_INET6) {
        logf_("動き", "pid %d が IPv6 で %s (この環境の IPv6 はどこにもつながらない)", pid, verb);
    } else if (fam == AF_UNIX) {
        char p[110] = "";
        if (n > 2) { memcpy(p, sa + 2, n - 2 < sizeof p - 1 ? n - 2 : sizeof p - 1); }
        logf_("動き", "pid %d が UNIX ソケット %s %s", pid, p[0] ? p : "(名前なし)", verb);
    }
}

static void on_entry(pid_t tid, struct tstate *t) {
    long nr = t->nr;
    uint64_t *a = t->a;
    char p[512], q[512];
    if (nr == SYS_EXECVE || nr == SYS_EXECVEAT) {
        uint64_t pa = nr == SYS_EXECVE ? a[0] : a[1], av = nr == SYS_EXECVE ? a[1] : a[2];
        sys_path(tid, pa, p, sizeof p);
        char args[800] = "";
        size_t o = 0;
        for (int i = 1; i < 12 && av; i++) {
            uint64_t ptr;
            if (peek(tid, av + (uint64_t) i * 8, &ptr, 8) != 0 || !ptr) break;
            char s[160];
            peek_str(tid, ptr, s, sizeof s);
            o += (size_t) snprintf(args + o, sizeof args - o, "%s ", s);
            if (o >= sizeof args) break;
        }
        if (!p[0]) return;
        logf_("動き", "pid %d がプログラムを動かした: %s %s", tid, p, args);
        const char *base = strrchr(p, '/');
        base = base ? base + 1 : p;
        static const char *tools[] = {"wget", "curl", "tftp", "nc", "ncat", "socat", "chattr", "crontab", "iptables", "useradd", "adduser",
                                      "passwd", "insmod", "modprobe", "base64", "openssl", "ssh", "busybox", NULL};
        for (int i = 0; tools[i]; i++) if (!strcmp(base, tools[i])) { finding(2, NULL, "よく悪用される道具を動かした: %s %s", p, args); break; }
    } else if (nr == SYS_OPENAT || nr == SYS_OPEN || nr == SYS_CREAT) {
        uint64_t pa = nr == SYS_OPENAT ? a[1] : a[0];
        long fl = nr == SYS_OPENAT ? (long) a[2] : nr == SYS_OPEN ? (long) a[1] : (O_CREAT | O_WRONLY | O_TRUNC);
        sys_path(tid, pa, p, sizeof p);
        if (writing(fl) && strncmp(p, "/dev/", 5) && strncmp(p, "/proc/", 6)) logf_("動き", "pid %d が書き込むために開いた: %s", tid, p);
        if (!strcmp(p, "/proc/self/status") || strstr(p, "/status") == p + strlen(p) - 7) {
            if (!strncmp(p, "/proc/", 6)) finding(1, &n_evade, "デバッガがいるかを調べる場所を読んだ (%s)", p);
        }
        static const char *vm[] = {"/sys/class/dmi/id/product_name", "/sys/class/dmi/id/sys_vendor", "/sys/hypervisor", "/proc/scsi/scsi",
                                   "/sys/class/dmi/id/bios_vendor", NULL};
        for (int i = 0; vm[i]; i++) if (!strncmp(p, vm[i], strlen(vm[i]))) { finding(2, &n_evade, "仮想マシンかどうかを調べた (%s)", p); break; }
        if (!strcmp(p, "/etc/shadow") || strstr(p, "/.ssh/id_") || strstr(p, ".bash_history") || strstr(p, "/.aws/credentials"))
            finding(3, NULL, "秘密の情報のファイルを開いた (%s)", p);
    } else if (nr == SYS_UNLINK || nr == SYS_UNLINKAT) {
        sys_path(tid, nr == SYS_UNLINK ? a[0] : a[1], p, sizeof p);
        logf_("動き", "pid %d がファイルを消した: %s", tid, p);
        if (!strcmp(p, sample_path)) finding(2, &n_evade, "自分 (検体) のファイルを消した");
        if (strstr(p, "/var/log/") || strstr(p, "history")) finding(3, &n_evade, "記録 (ログ・履歴) を消した: %s", p);
    } else if (nr == SYS_RENAME || nr == SYS_RENAMEAT || nr == SYS_RENAMEAT2) {
        sys_path(tid, nr == SYS_RENAME ? a[0] : a[1], p, sizeof p);
        sys_path(tid, nr == SYS_RENAME ? a[1] : a[3], q, sizeof q);
        logf_("動き", "pid %d が名前を変えた: %s → %s", tid, p, q);
    } else if (nr == SYS_CHMOD || nr == SYS_FCHMODAT) {
        sys_path(tid, nr == SYS_CHMOD ? a[0] : a[1], p, sizeof p);
        logf_("動き", "pid %d が権限を変えた: %s (%lo)", tid, p, (unsigned long) (nr == SYS_CHMOD ? a[1] : a[2]));
    } else if (nr == SYS_CONNECT) {
        sock_addr(tid, t, a[1], a[2], "つなごうとした", 1);
    } else if (nr == SYS_SENDTO) {
        if (a[4]) sock_addr(tid, t, a[4], a[5], "UDP などで送ろうとした", 1);
    } else if (nr == SYS_BIND) {
        sock_addr(tid, t, a[1], a[2], "待ち受けの住所を決めた (bind)", 0);
    } else if (nr == SYS_LISTEN) {
        logf_("動き", "pid %d が待ち受けを始めた (listen)", tid);
        finding(3, &n_c2, "外からの接続を待ち受けた (バックドアの疑い。pid %d)", tid);
    } else if (nr == SYS_SOCKET) {
        long fam = (long) a[0], type = (long) a[1] & 0xf;
        if (fam == 17 /* AF_PACKET */ || type == 3 /* SOCK_RAW */) finding(3, NULL, "生のソケットを作った (スキャン・偽装の疑い。pid %d)", tid);
    } else if (nr == SYS_PTRACE) {
        if (a[0] == 0 /* PTRACE_TRACEME */) {
            skip_syscall(tid, t, 0);
            finding(3, &n_evade, "デバッガがいるかを ptrace で調べた (成功したふりをしてかわした。pid %d)", tid);
        } else {
            logf_("動き", "pid %d が ptrace (%lu) でほかのプロセスに触ろうとした", tid, (unsigned long) a[0]);
            finding(3, NULL, "ほかのプロセスを ptrace で操ろうとした (注入の疑い。pid %d)", tid);
        }
    } else if ((nr == SYS_NANOSLEEP || nr == SYS_CLOCK_NANOSLEEP) && cfg_slow) {
        uint64_t req = nr == SYS_NANOSLEEP ? a[0] : a[2];
        if (nr == SYS_CLOCK_NANOSLEEP && (a[1] & 1)) return; /* 時刻を指定した待ちは、そのまま */
        int64_t tsv[2];
        if (req && peek(tid, req, tsv, sizeof tsv) == 0 && tsv[0] >= 3) {
            int64_t one[2] = {1, 0};
            memcpy(t->saved, tsv, 16);
            t->saved_len = 16;
            t->restore = req;
            if (poke(tid, req, one, sizeof one) == 0) {
                if (n_sleep_cut++ < 20) logf_("動き", "pid %d の長い待ち (%lld 秒) を 1 秒にちぢめた", tid, (long long) tsv[0]);
                if (tsv[0] >= 30) finding(1, &n_evade, "長く待って解析をやり過ごそうとした (%lld 秒。ちぢめた)", (long long) tsv[0]);
            } else {
                t->restore = 0;
            }
        }
    } else if (nr == SYS_KILL) {
        long target = (long) a[0];
        if (target == -1 || target == 1 || target == my_pid || target == 0 - my_pid) {
            skip_syscall(tid, t, 0);
            finding(2, NULL, "全部のプロセス (または解析の仕組み) を止めようとした (止めたふりをした。pid %d)", tid);
        }
    } else if (nr == SYS_REBOOT) {
        skip_syscall(tid, t, 0);
        finding(3, NULL, "再起動・電源を切ろうとした (したふりをした。pid %d)", tid);
    } else if (nr == SYS_INIT_MODULE || nr == SYS_FINIT_MODULE) {
        skip_syscall(tid, t, 0);
        finding(4, &n_persist, "カーネルのモジュールを入れようとした (ルートキットの疑い。入れたふりをした。pid %d)", tid);
    } else if (nr == SYS_PRCTL && a[0] == 15 /* PR_SET_NAME */) {
        peek_str(tid, a[1], p, 32);
        logf_("動き", "pid %d が自分の名前を「%s」に変えた", tid, p);
        if (p[0] == '[' || strstr(p, "kworker") || strstr(p, "sshd") || strstr(p, "systemd")) finding(2, &n_evade, "ほかのプログラムのふりをした名前に変えた (%s)", p);
    }
}

static void on_exit_(pid_t tid, struct tstate *t) {
    if (t->restore) {
        poke(tid, t->restore, t->saved, (size_t) t->saved_len);
        t->restore = 0;
    }
    if (t->skip) {
        set_ret(tid, t->ret);
        t->skip = 0;
    }
}

static volatile int deadline_hit;

static volatile int deadline_done;

static void *deadline(void *arg) {
    (void) arg;
    for (int i = 0; i < cfg_timeout * 10 && !finished; i++) {
        usleep(100000);
        /* 検体が全部終わったら、5 秒待って打ち切る */
        if (i > 30 && i % 10 == 0 && !sample_alive()) {
            usleep(5000000);
            if (!sample_alive()) { deadline_done = 1; return NULL; }
        }
    }
    if (!finished) {
        deadline_hit = 1;
        logf_("終わり", "決めた時間 (%d 秒) になったので、検体を止めます", cfg_timeout);
        kill_sample();
    }
    deadline_done = 1;
    return NULL;
}

static int trace_run(void) {
    int status = 0, main_code = -1;
    if (ptrace(PTRACE_SETOPTIONS, sample_pid, 0,
               (void *) (long) (PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_TRACECLONE
                                | PTRACE_O_TRACEEXEC | PTRACE_O_EXITKILL)) != 0) {
        logf_("準備", "システムコールの見張りを始められなかった: %s", strerror(errno));
    }
    tget(sample_pid);
    ptrace(PTRACE_SYSCALL, sample_pid, 0, 0);
    int live = 1; /* 見張っているスレッド・プロセスの数 */
    int idle = 0;
    while (live > 0) {
        pid_t tid = waitpid(-1, &status, __WALL | __WNOTHREAD | WNOHANG);
        if (tid == 0) {
            /* 打ち切ったあと、知らせが来なくなったら終わる (数え違いで止まらないように) */
            if (deadline_done && ++idle > 1000) break;
            usleep(2000);
            continue;
        }
        idle = 0;
        if (tid < 0) {
            if (errno == EINTR) continue;
            break; /* もう子がいない */
        }
        if (tid == ssl_pid) continue;
        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            live--;
            if (tid == sample_pid) {
                main_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
                logf_("プロセス", "検体 (pid %d) が終わった: %s %d", tid, WIFEXITED(status) ? "終了コード" : "シグナル",
                      WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
            }
            tdrop(tid);
            continue;
        }
        if (!WIFSTOPPED(status)) continue;
        int sig = WSTOPSIG(status), ev = status >> 16;
        struct tstate *t = tget(tid);
        int inject = 0;
        if (sig == (SIGTRAP | 0x80) && t) {
            struct sc_info si;
            memset(&si, 0, sizeof si);
            if (ptrace(PTRACE_GET_SYSCALL_INFO, tid, (void *) sizeof si, &si) > 0) {
                if (si.op == 1) {
                    n_traced++;
                    t->nr = (long) si.u.entry.nr;
                    memcpy(t->a, si.u.entry.args, sizeof t->a);
                    t->skip = 0;
                    t->restore = 0;
                    on_entry(tid, t);
                } else if (si.op == 2) {
                    on_exit_(tid, t);
                }
            }
        } else if (sig == SIGTRAP && ev) {
            /* fork・clone・exec の知らせ: そのまま続ける */
            if (ev == PTRACE_EVENT_FORK || ev == PTRACE_EVENT_VFORK || ev == PTRACE_EVENT_CLONE) live++;
        } else if (sig == SIGSTOP && t && t->nr == -1 && tid != sample_pid) {
            /* 新しく見張りに入ったスレッド・プロセスのはじめの止まり */
            t->nr = 0;
        } else {
            inject = sig; /* 本物のシグナルは、そのまま渡す */
        }
        ptrace(PTRACE_SYSCALL, tid, 0, (void *) (long) inject);
    }
    return main_code;
}

/* ------------------------------------------------------------------ 落としたファイルを tar で持ち帰る */

static void tar_octal(char *f, size_t n, unsigned long v) {
    snprintf(f, n, "%0*lo", (int) n - 1, v);
}

static void send_dropped(void) {
    int fd = open("/dev/hvc1", O_WRONLY | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) { logf_("まとめ", "落としたファイルを持ち帰る口 (/dev/hvc1) が無い"); return; }
    raw_tty(fd);
    long total = 0;
    int count = 0;
    for (int i = 0; i < ndropped; i++) {
        if (!dropped[i]) continue;
        struct stat st;
        if (lstat(dropped[i], &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (total + st.st_size > MAX_DROP_TOTAL) { logf_("まとめ", "持ち帰る量が多すぎるので、残りは持ち帰らない"); break; }
        int in = open(dropped[i], O_RDONLY | O_CLOEXEC);
        if (in < 0) continue;
        char h[512];
        memset(h, 0, sizeof h);
        /* 名前は「番号_元の名前」(フォルダは付けない。中身はあとで実行しない) */
        const char *base = strrchr(dropped[i], '/');
        base = base ? base + 1 : dropped[i];
        snprintf(h, 100, "%03d_%.90s", count + 1, base);
        tar_octal(h + 100, 8, 0644);
        tar_octal(h + 108, 8, 0);
        tar_octal(h + 116, 8, 0);
        tar_octal(h + 124, 12, (unsigned long) st.st_size);
        tar_octal(h + 136, 12, (unsigned long) st.st_mtime);
        memset(h + 148, ' ', 8);
        h[156] = '0';
        memcpy(h + 257, "ustar", 6);
        memcpy(h + 263, "00", 2);
        unsigned sum = 0;
        for (int k = 0; k < 512; k++) sum += (unsigned char) h[k];
        snprintf(h + 148, 8, "%06o", sum);
        h[155] = ' ';
        write_all(fd, h, 512);
        char b[65536];
        ssize_t n;
        long left = st.st_size;
        while (left > 0 && (n = read(in, b, sizeof b)) > 0) { write_all(fd, b, (size_t) n); left -= n; }
        close(in);
        memset(b, 0, 512);
        if (st.st_size % 512) write_all(fd, b, (size_t) (512 - st.st_size % 512));
        total += st.st_size;
        count++;
    }
    char z[1024];
    memset(z, 0, sizeof z);
    write_all(fd, z, sizeof z);
    fsync(fd);
    close(fd);
    logf_("まとめ", "落としたファイル %d 個 (%ld バイト) を、端末の結果のフォルダに持ち帰った (実行はしない)", count, total);
}

/* ------------------------------------------------------------------ まとめ */

static void summary(int code, double secs) {
    char sha[65] = "?";
    long size = 0;
    file_sha(sample_path, sha, &size);
    logf_("まとめ", "==================== まとめ ====================");
    logf_("まとめ", "検体: %s (%ld バイト、%s)", cfg_name, size, file_kind(sample_path));
    logf_("まとめ", "SHA-256: %s", sha);
    logf_("まとめ", "動いた時間: %.0f 秒 (%s)", secs, deadline_hit ? "時間切れで止めた" : code >= 0 ? "自分で終わった" : "終わった");
    logf_("まとめ", "生まれたプロセス: %d 個、見たシステムコール: %d 回", n_started, n_traced);
    pthread_mutex_lock(&tab_mu);
    int nn = nnames;
    pthread_mutex_unlock(&tab_mu);
    logf_("まとめ", "DNS で引いた名前: %d 個", nn);
    for (int i = 0; i < nn && i < 60; i++) logf_("まとめ", "  %s (%d 回)", names[i].name, names[i].count);
    logf_("まとめ", "つないだ先: %d か所", ndest);
    for (int i = 0; i < ndest && i < 60; i++) logf_("まとめ", "  %s (%d 回)", dests[i].key, dests[i].n);
    int nd = 0;
    for (int i = 0; i < ndropped; i++) {
        if (!dropped[i]) continue;
        struct stat st;
        if (lstat(dropped[i], &st) != 0 || !S_ISREG(st.st_mode)) continue;
        char h[65];
        long sz = 0;
        if (file_sha(dropped[i], h, &sz) != 0) continue;
        if (nd++ == 0) logf_("まとめ", "作った・書き換えたファイル:");
        if (nd <= 100) logf_("まとめ", "  %s (%ld バイト、%s) SHA-256 %s", dropped[i], sz, file_kind(dropped[i]), h);
        if (!strcmp(file_kind(dropped[i]), "実行ファイル (ELF)")) finding(2, NULL, "実行ファイルを置いた: %s", dropped[i]);
    }
    if (nd == 0) logf_("まとめ", "作った・書き換えたファイル: なし");
    logf_("まとめ", "怪しい動き: %d 件 (C2 の疑い %d、永続化 %d、解析のじゃま %d)", nfind, n_c2, n_persist, n_evade);
    for (int i = 0; i < nfind; i++) logf_("まとめ", "  ・%s", finds[i]);
    const char *level = score == 0 ? "目立った動きは見つからなかった" : score < 5 ? "少し怪しい" : score < 12 ? "怪しい" : "とても怪しい";
    logf_("まとめ", "目安: %s (点数 %d)。自動の目安なので、安全の保証ではありません", level, score);
    logf_("まとめ", "この仮想マシンには本物のネットワークをつないでいないので、外 (インターネット) には一度も出ていません");
}

/* 検体の画面への出力 (標準出力・標準エラー) を記録する */
static void *out_watch(void *arg) {
    int fd = (int) (intptr_t) arg;
    char b[4096], line[600];
    size_t n = 0;
    int lines = 0;
    long dropped_bytes = 0;
    for (;;) {
        ssize_t r = read(fd, b, sizeof b);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        for (ssize_t i = 0; i < r; i++) {
            char c = b[i];
            if (c == '\n' || n + 1 >= sizeof line) {
                line[n] = 0;
                if (lines < 500) logf_("検体の出力", "%s", line);
                else dropped_bytes += (long) n;
                lines++;
                n = 0;
                if (c == '\n') continue;
            }
            if (c != '\r') line[n++] = (unsigned char) c < 0x20 && c != '\t' ? '.' : c;
        }
    }
    if (n) { line[n] = 0; if (lines < 500) logf_("検体の出力", "%s", line); }
    if (lines > 500) logf_("検体の出力", "(多すぎるので、%d 行目からは記録していない)", 501);
    (void) dropped_bytes;
    close(fd);
    return NULL;
}

/* ------------------------------------------------------------------ 準備と実行 */

static void read_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "name") && v[0]) snprintf(cfg_name, sizeof cfg_name, "%s", v);
        else if (!strcmp(k, "timeout")) cfg_timeout = atoi(v) < 10 ? 10 : atoi(v) > 3600 ? 3600 : atoi(v);
        else if (!strcmp(k, "trace")) cfg_trace = atoi(v);
        else if (!strcmp(k, "slow")) cfg_slow = atoi(v);
        else if (!strcmp(k, "root")) cfg_root = atoi(v);
        else if (!strcmp(k, "keep")) cfg_keep = atoi(v);
        else if (!strcmp(k, "args")) snprintf(cfg_args, sizeof cfg_args, "%s", v);
    }
    fclose(f);
    /* 名前に / などを入れない */
    for (char *c = cfg_name; *c; c++) if (*c == '/' || *c == '\\' || (unsigned char) *c < 0x20) *c = '_';
    if (!strcmp(cfg_name, ".") || !strcmp(cfg_name, "..")) strcpy(cfg_name, "sample");
}

static int copy_file(const char *from, const char *to) {
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (out < 0) { close(in); return -1; }
    char b[65536];
    ssize_t n;
    while ((n = read(in, b, sizeof b)) > 0) write_all(out, b, (size_t) n);
    close(in);
    close(out);
    return 0;
}

static void load_dummy(void) {
    int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < (32 << 20)) {
        dummy_exe = malloc((size_t) st.st_size);
        if (dummy_exe && read(fd, dummy_exe, (size_t) st.st_size) == st.st_size) dummy_exe_len = (size_t) st.st_size;
    }
    close(fd);
}

static void start_tls(void) {
    if (system("command -v openssl >/dev/null 2>&1") != 0) {
        logf_("準備", "openssl が無いので、HTTPS には行き先の名前の記録だけ行う");
        return;
    }
    mkdir("/run/brlab", 0700);
    if (system("openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 7 -subj /CN=localhost "
               "-keyout /run/brlab/key.pem -out /run/brlab/cert.pem >/dev/null 2>&1") != 0) {
        logf_("準備", "偽の証明書を作れなかった");
        return;
    }
    /* 偽の認証局。仮想マシンの中の「信頼する認証局」に足すので、確かめる検体でも HTTPS が成功する */
    if (system("openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 7 "
               "-subj '/CN=Bionic Runner brlab fake CA' -addext basicConstraints=critical,CA:TRUE "
               "-addext keyUsage=critical,keyCertSign,cRLSign "
               "-keyout /run/brlab/ca.key -out /run/brlab/ca.crt >/dev/null 2>&1 && "
               "cat /run/brlab/ca.crt >> /etc/ssl/certs/ca-certificates.crt") == 0) {
        have_ca = 1;
        logf_("準備", "偽の認証局を作り、仮想マシンの中だけで信頼させた (HTTPS の行き先の名前ごとに証明書を作る)");
    }
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0); dup2(nul, 1); dup2(nul, 2);
        execlp("openssl", "openssl", "s_server", "-accept", "127.0.0.2:61443", "-cert", "/run/brlab/cert.pem", "-key",
               "/run/brlab/key.pem", "-www", "-quiet", "-naccept", "100000", (char *) NULL);
        _exit(127);
    }
    ssl_pid = p;
    logf_("準備", "HTTPS の相手 (偽の証明書の openssl s_server) を用意した");
}

static int run(const char *config) {
    my_pid = getpid();
    ssize_t xl = readlink("/proc/self/exe", my_exe, sizeof my_exe - 1);
    if (xl > 0) my_exe[xl] = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    signal(SIGPIPE, SIG_IGN);
    log_fd = open("/dev/hvc0", O_WRONLY | O_CLOEXEC | O_NOCTTY);
    raw_tty(log_fd);
    read_config(config);
    char dir[256];
    snprintf(dir, sizeof dir, "%s", config);
    char *sl = strrchr(dir, '/');
    if (sl) *sl = 0;
    logf_("準備", "マルウェア解析の環境 (Bionic Runner brlab) を始めます");
    logf_("準備", "検体: %s / 時間 %d 秒 / システムコールの見張り %s / 長い待ちをちぢめる %s / %s で動かす",
          cfg_name, cfg_timeout, cfg_trace ? "あり" : "なし", cfg_slow ? "あり" : "なし", cfg_root ? "root" : "普通のユーザー (analyst)");
    struct rlimit rl = {65536, 65536};
    setrlimit(RLIMIT_NOFILE, &rl);
    redir = calloc(MAX_REDIR, sizeof *redir);
    load_dummy();

    /* 偽のインターネット: すべての住所を自分にし、DNS を自分に向ける */
    if (system("ip link set lo up && ip route add local 0.0.0.0/0 dev lo") != 0) logf_("準備", "住所の設定に失敗した (偽のインターネットが一部使えない)");
    FILE *rf = fopen("/etc/resolv.conf", "w");
    if (rf) { fputs("nameserver 127.0.0.1\n", rf); fclose(rf); }
    if (!cfg_root) system("adduser -D -h /home/analyst analyst >/dev/null 2>&1");
    start_tls();

    /* 検体を置く */
    snprintf(sample_path, sizeof sample_path, "%s/%s", cfg_root ? "/root/brlab-sample" : "/home/analyst/brlab-sample", cfg_name);
    char d2[300];
    snprintf(d2, sizeof d2, "%s", sample_path);
    *strrchr(d2, '/') = 0;
    mkdir(d2, 0755);
    char src[600];
    snprintf(src, sizeof src, "%s/sample.bin", dir);
    if (copy_file(src, sample_path) != 0) {
        logf_("準備", "検体を置けなかった (%s)", strerror(errno));
        return 1;
    }
    if (!cfg_root) {
        char c[700];
        snprintf(c, sizeof c, "chown -R analyst:analyst /home/analyst");
        system(c);
    }
    char sha[65];
    long size = 0;
    file_sha(sample_path, sha, &size);
    logf_("準備", "検体を %s に置いた (%ld バイト、%s、SHA-256 %s)", sample_path, size, file_kind(sample_path), sha);

    snapshot_baseline();
    pthread_t th[5];
    pthread_create(&th[0], NULL, tcp_server, NULL);
    pthread_create(&th[1], NULL, udp_server, NULL);
    pthread_create(&th[2], NULL, file_watch, NULL);
    /* 待ち受けとファイルの見張りが整うまで (最大 60 秒) */
    for (int i = 0; i < 600 && !(tcp_ready && udp_ready && files_ready); i++) usleep(100000);
    usleep(200000);

    /* 動かす */
    char *argv[40];
    int ac = 0;
    argv[ac++] = sample_path;
    char argbuf[1024];
    snprintf(argbuf, sizeof argbuf, "%s", cfg_args);
    for (char *tok = strtok(argbuf, " "); tok && ac < 39; tok = strtok(NULL, " ")) argv[ac++] = tok;
    argv[ac] = NULL;
    logf_("実行", "検体を動かします");
    double started = now_s();
    int outp[2] = {-1, -1};
    if (pipe2(outp, O_CLOEXEC) != 0) outp[0] = outp[1] = -1;
    sample_pid = fork();
    if (sample_pid == 0) {
        setsid();
        if (!cfg_root) {
            if (setgid(1000) != 0 || setuid(1000) != 0) {
                /* adduser の番号が違うとき */
                struct stat st;
                if (stat("/home/analyst", &st) == 0) { setgid(st.st_gid); setuid(st.st_uid); }
            }
        }
        if (chdir(d2) != 0) _exit(126);
        int nul = open("/dev/null", O_RDONLY);
        dup2(nul, 0);
        if (outp[1] >= 0) { dup2(outp[1], 1); dup2(outp[1], 2); }
        char *envp[] = {"PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", "TERM=xterm", "LANG=C.UTF-8",
                        cfg_root ? "HOME=/root" : "HOME=/home/analyst", cfg_root ? "USER=root" : "USER=analyst", NULL};
        if (cfg_trace) {
            ptrace(PTRACE_TRACEME, 0, 0, 0);
            raise(SIGSTOP);
        }
        execve(sample_path, argv, envp);
        /* 実行の形でなければ、sh のスクリプトとして */
        char *sh[42] = {"/bin/sh", sample_path};
        for (int i = 1; i < ac && i < 40; i++) sh[i + 1] = argv[i];
        execve("/bin/sh", sh, envp);
        _exit(127);
    }
    if (outp[1] >= 0) {
        close(outp[1]);
        pthread_create(&th[4], NULL, out_watch, (void *) (intptr_t) outp[0]);
    }
    pthread_create(&th[3], NULL, proc_watch, NULL);
    pthread_t dl;
    pthread_create(&dl, NULL, deadline, NULL);
    int code = -1;
    if (cfg_trace) {
        int st;
        if (waitpid(sample_pid, &st, __WALL) == sample_pid && WIFSTOPPED(st)) {
            logf_("準備", "システムコールの見張りを始めた");
            code = trace_run();
        }
    } else {
        int st = 0;
        for (;;) {
            pid_t w = waitpid(sample_pid, &st, __WALL);
            if (w < 0) {
                if (errno == EINTR) continue;
                st = 0;
                break;
            }
            if (WIFSTOPPED(st)) {
                /* 検体が自分で PTRACE_TRACEME をすると、ここ (親) が見張り役になる。止まったままにせず、
                   シグナルを渡して続けさせる */
                if (ptrace(PTRACE_CONT, sample_pid, 0, (void *) (long) WSTOPSIG(st)) != 0) kill(sample_pid, SIGCONT);
                continue;
            }
            break;
        }
        code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        logf_("プロセス", "検体 (pid %d) が終わった: 終了コード %d", sample_pid, code);
    }
    pthread_join(dl, NULL);
    kill_sample();
    double secs = now_s() - started;
    logf_("終わり", "検体を止めました");
    usleep(500000);
    finished = 1;
    summary(code, secs);
    if (cfg_keep) send_dropped();
    logf_("終わり", "解析が終わりました。仮想マシンを切ります");
    if (ssl_pid > 0) kill(ssl_pid, SIGKILL);
    for (int i = 0; i < nhelper; i++) kill(helpers[i], SIGKILL);
    if (log_fd >= 0) fsync(log_fd);
    sync();
    return 0;
}

int main(int argc, char **argv) {
    const char *base = strrchr(argv[0], '/');
    base = base ? base + 1 : argv[0];
    if (strncmp(base, "brlab", 5) != 0) {
        /* 偽のインターネットが返したダミーのプログラムとして動いた */
        const char m[] = "[brlab] dummy program (downloaded from the fake internet). Doing nothing.\n";
        write_all(2, m, sizeof m - 1);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "run")) {
        int r = run(argv[2]);
        if (getpid() == my_pid && argc >= 4 && !strcmp(argv[3], "poweroff")) {
            sync();
            reboot(RB_POWER_OFF);
        }
        return r;
    }
    fprintf(stderr, "使い方: brlab run 設定ファイル [poweroff]\n");
    return 2;
}
