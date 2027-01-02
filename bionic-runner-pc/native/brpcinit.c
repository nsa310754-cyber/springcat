/*
 * brpcinit: PC 版の「Mac のコマンド」で使う、ARM64 の小さな仮想マシンの中で最初に動くプログラム (/init)。
 *
 * 仮想マシンには、Alpine Linux のカーネルと、PC 版のアプリがその場で作った initramfs (cpio) だけを渡す。
 * initramfs の中:
 *   /init            このプログラム
 *   /brpc/machorun   Mac のプログラムを動かすローダー (bionic を静的にリンクしたもの)
 *   /brpc/args       動かすもの (NUL で区切った並び。1 つ目が /work の中のプログラムの名前、残りが引数)
 *   /work/…          利用者が選んだ作業フォルダの中身
 *
 * することは:
 *   1. /dev・/proc・/sys・/tmp を用意し、シリアル (ttyAMA0。PC 版のアプリの画面につながっている) を
 *      端末にする (Ctrl-C も届くように、新しいセッションの制御端末にする)
 *   2. /work で machorun <プログラム> <引数…> を動かして、終わるのを待つ
 *   3. /work の中身を tar にして、2 つ目の口 (virtio のコンソール /dev/hvc0。アプリの側ではファイル) へ書く。
 *      アプリはこれを見て、増えたものと変わったものだけを作業フォルダへ戻す
 *   4. 電源を切る
 * ネットワークは無い (仮想マシンにネットワークの部品を付けない)。
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static void say(const char *s) {
    if (write(1, s, strlen(s)) < 0) {}
}

static void power_off(void) {
    sync();
    reboot(RB_POWER_OFF);
    for (;;) pause();
}

/* ------------------------------------------------------------------ tar (ustar) */

static int tar_fd = -1;

static void tar_write(const void *p, size_t n) {
    const char *c = p;
    while (n > 0) {
        ssize_t w = write(tar_fd, c, n);
        if (w <= 0) {
            if (errno == EINTR) continue;
            return;
        }
        c += w;
        n -= (size_t) w;
    }
}

static void octal(char *dst, size_t width, unsigned long long v) {
    /* width - 1 桁の 8 進数と、最後に NUL */
    dst[width - 1] = 0;
    for (size_t i = width - 1; i-- > 0;) {
        dst[i] = (char) ('0' + (v & 7));
        v >>= 3;
    }
}

/* name は /work からの相対の名前。長い名前は prefix に分ける (合わせて 255 バイトまで。超えるものは飛ばす) */
static int tar_header(const char *name, const struct stat *st, char type) {
    char h[512];
    memset(h, 0, sizeof(h));
    size_t len = strlen(name);
    if (len <= 100) {
        memcpy(h, name, len);
    } else {
        const char *cut = NULL;
        for (const char *p = name; *p; p++) {
            if (*p == '/' && (size_t) (p - name) <= 155 && strlen(p + 1) <= 100) {
                cut = p;
                break;
            }
        }
        if (!cut) return 0;
        memcpy(h + 345, name, (size_t) (cut - name));
        memcpy(h, cut + 1, strlen(cut + 1));
    }
    octal(h + 100, 8, st->st_mode & 07777);
    octal(h + 108, 8, 0);
    octal(h + 116, 8, 0);
    octal(h + 124, 12, type == '0' ? (unsigned long long) st->st_size : 0);
    octal(h + 136, 12, (unsigned long long) st->st_mtime);
    memset(h + 148, ' ', 8);
    h[156] = type;
    memcpy(h + 257, "ustar", 6);
    memcpy(h + 263, "00", 2);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += (unsigned char) h[i];
    octal(h + 148, 7, sum);
    h[155] = ' ';
    tar_write(h, sizeof(h));
    return 1;
}

static void tar_file(const char *path, const char *name, const struct stat *st) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    if (!tar_header(name, st, '0')) {
        close(fd);
        return;
    }
    char buf[65536];
    unsigned long long left = (unsigned long long) st->st_size;
    while (left > 0) {
        ssize_t n = read(fd, buf, left < sizeof(buf) ? left : sizeof(buf));
        if (n <= 0) {
            /* 途中で短くなった: 残りを 0 で埋めて、tar の形を保つ */
            memset(buf, 0, sizeof(buf));
            while (left > 0) {
                size_t k = left < sizeof(buf) ? (size_t) left : sizeof(buf);
                tar_write(buf, k);
                left -= k;
            }
            break;
        }
        tar_write(buf, (size_t) n);
        left -= (unsigned long long) n;
    }
    close(fd);
    size_t pad = (size_t) ((512 - (st->st_size % 512)) % 512);
    memset(buf, 0, pad);
    tar_write(buf, pad);
}

static void tar_dir(const char *path, const char *name) {
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char p[4096], n[4096];
        if (snprintf(p, sizeof(p), "%s/%s", path, e->d_name) >= (int) sizeof(p)) continue;
        if (snprintf(n, sizeof(n), "%s%s%s", name, name[0] ? "/" : "", e->d_name) >= (int) sizeof(n)) continue;
        struct stat st;
        if (lstat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (tar_header(n, &st, '5')) tar_dir(p, n);
        } else if (S_ISREG(st.st_mode)) {
            tar_file(p, n, &st);
        }
        /* リンクや特別なファイルは戻さない */
    }
    closedir(d);
}

/* ------------------------------------------------------------------ 動かすもの */

static char **read_args(int *count) {
    int fd = open("/brpc/args", O_RDONLY);
    if (fd < 0) return NULL;
    static char buf[65536];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return NULL;
    buf[n] = 0;
    int c = 0;
    for (ssize_t i = 0; i < n; i++) if (buf[i] == 0) c++;
    if (buf[n - 1] != 0) c++;
    char **v = calloc((size_t) c + 2, sizeof(char *));
    if (!v) return NULL;
    int k = 0;
    for (char *p = buf; p < buf + n && k < c; p += strlen(p) + 1) v[k++] = p;
    *count = k;
    return v;
}

int main(void) {
    mkdir("/dev", 0755);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mkdir("/proc", 0555);
    mount("proc", "/proc", "proc", 0, NULL);
    mkdir("/sys", 0555);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mkdir("/tmp", 01777);
    mount("tmpfs", "/tmp", "tmpfs", 0, NULL);

    /* シリアルを端末にする */
    int tty = open("/dev/ttyAMA0", O_RDWR | O_NOCTTY);
    if (tty >= 0) {
        dup2(tty, 0);
        dup2(tty, 1);
        dup2(tty, 2);
        if (tty > 2) close(tty);
    }

    int argc = 0;
    char **args = read_args(&argc);
    if (!args || argc < 1) {
        say("brpcinit: 動かすものがありません\n");
        power_off();
    }

    pid_t child = fork();
    if (child == 0) {
        setsid();
        ioctl(0, TIOCSCTTY, 1);
        if (chdir("/work") != 0) _exit(127);
        setenv("HOME", "/work", 1);
        setenv("TMPDIR", "/tmp", 1);
        setenv("TERM", "dumb", 1);
        setenv("LANG", "ja_JP.UTF-8", 1);
        setenv("PATH", "/work:/brpc", 1);
        char **v = calloc((size_t) argc + 2, sizeof(char *));
        if (!v) _exit(127);
        v[0] = "/brpc/machorun";
        for (int i = 0; i < argc; i++) v[i + 1] = args[i];
        execv(v[0], v);
        say("brpcinit: machorun を動かせません\n");
        _exit(127);
    }
    /* 子が終わるまで待つ (Ctrl-C などで init 自身が止まらないように) */
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    int status = 0;
    for (;;) {
        pid_t w = waitpid(-1, &status, 0);
        if (w == child) break;
        if (w < 0 && errno != EINTR) break;
    }
    char msg[128];
    if (WIFEXITED(status)) snprintf(msg, sizeof(msg), "\n[終わりました: 終了コード %d]\n", WEXITSTATUS(status));
    else if (WIFSIGNALED(status)) snprintf(msg, sizeof(msg), "\n[止まりました: シグナル %d]\n", WTERMSIG(status));
    else snprintf(msg, sizeof(msg), "\n[終わりました]\n");
    say(msg);

    /* 作業フォルダの中身を、アプリへ返す */
    tar_fd = open("/dev/hvc0", O_WRONLY | O_NOCTTY);
    if (tar_fd >= 0) {
        struct termios t;
        /* 端末として扱われないよう、そのままのバイトを通す形にする */
        if (tcgetattr(tar_fd, &t) == 0) {
            cfmakeraw(&t);
            tcsetattr(tar_fd, TCSANOW, &t);
        }
        tar_dir("/work", "");
        char end[1024];
        memset(end, 0, sizeof(end));
        tar_write(end, sizeof(end));
        tcdrain(tar_fd);
        close(tar_fd);
    }
    power_off();
    return 0;
}
