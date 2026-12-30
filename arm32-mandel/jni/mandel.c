// ARM32 (armeabi-v7a) 専用のマンデルブロ描画。
// NEON で4ピクセル同時に計算し、全コアでスレッド並列化する。
#include <jni.h>
#include <android/bitmap.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#if !defined(__arm__) || defined(__aarch64__)
#error "このライブラリは 32bit ARM (armeabi-v7a) 専用です"
#endif

static uint32_t palette[256];
static int palette_ready;

static void make_palette(void) {
    for (int i = 0; i < 256; i++) {
        float t = i / 255.0f;
        // 青→水色→白→橙→暗紫 のグラデーション
        float r = 9 * (1 - t) * t * t * t * 255;
        float g = 15 * (1 - t) * (1 - t) * t * t * 255;
        float b = 8.5f * (1 - t) * (1 - t) * (1 - t) * t * 255;
        int R = r > 255 ? 255 : (int)r, G = g > 255 ? 255 : (int)g, B = b > 255 ? 255 : (int)b;
        palette[i] = 0xFF000000u | ((uint32_t)B << 16) | ((uint32_t)G << 8) | (uint32_t)R; // ARGB_8888 = RGBA bytes
    }
    palette_ready = 1;
}

static inline uint32_t color(int it, int max) {
    if (it >= max) return 0xFF000000u;
    return palette[(it * 7) & 255];
}

typedef struct {
    uint32_t *pix; int stride, w, h, y0, y1, max, neon;
    double cx, cy, scale;
} job_t;

static void row_scalar(job_t *j, int y) {
    uint32_t *line = (uint32_t *)((uint8_t *)j->pix + (size_t)y * j->stride);
    double ci = j->cy + (y - j->h * 0.5) * j->scale;
    for (int x = 0; x < j->w; x++) {
        double cr = j->cx + (x - j->w * 0.5) * j->scale, zr = 0, zi = 0;
        int it = 0;
        while (it < j->max) {
            double zr2 = zr * zr, zi2 = zi * zi;
            if (zr2 + zi2 > 4.0) break;
            zi = 2 * zr * zi + ci;
            zr = zr2 - zi2 + cr;
            it++;
        }
        line[x] = color(it, j->max);
    }
}

#if defined(__ARM_NEON)
static void row_neon(job_t *j, int y) {
    uint32_t *line = (uint32_t *)((uint8_t *)j->pix + (size_t)y * j->stride);
    float32x4_t ci = vdupq_n_f32((float)(j->cy + (y - j->h * 0.5) * j->scale));
    float32x4_t four = vdupq_n_f32(4.0f);
    float s = (float)j->scale, x0 = (float)(j->cx - j->w * 0.5 * j->scale);
    const float lane[4] = {0, 1, 2, 3};
    float32x4_t lanes = vld1q_f32(lane);
    int x = 0;
    for (; x + 4 <= j->w; x += 4) {
        float32x4_t cr = vmlaq_n_f32(vdupq_n_f32(x0 + x * s), lanes, s);
        float32x4_t zr = vdupq_n_f32(0), zi = vdupq_n_f32(0);
        uint32x4_t cnt = vdupq_n_u32(0), one = vdupq_n_u32(1);
        for (int it = 0; it < j->max; it++) {
            float32x4_t zr2 = vmulq_f32(zr, zr), zi2 = vmulq_f32(zi, zi);
            uint32x4_t in = vcleq_f32(vaddq_f32(zr2, zi2), four);
            // 4つとも発散したら終了 (ARMv7 には横方向の max 命令が無いので pairwise で畳む)
            uint32x2_t m = vorr_u32(vget_low_u32(in), vget_high_u32(in));
            if ((vget_lane_u32(m, 0) | vget_lane_u32(m, 1)) == 0) break;
            cnt = vaddq_u32(cnt, vandq_u32(in, one));
            float32x4_t zrzi = vmulq_f32(zr, zi);
            zi = vaddq_f32(vaddq_f32(zrzi, zrzi), ci);
            zr = vaddq_f32(vsubq_f32(zr2, zi2), cr);
        }
        uint32_t c[4];
        vst1q_u32(c, cnt);
        for (int k = 0; k < 4; k++) line[x + k] = color((int)c[k], j->max);
    }
    if (x < j->w) { // 端数は1ピクセルずつ
        double ci_d = j->cy + (y - j->h * 0.5) * j->scale;
        for (; x < j->w; x++) {
            double cr = j->cx + (x - j->w * 0.5) * j->scale, zr = 0, zi = 0; int it = 0;
            while (it < j->max && zr * zr + zi * zi <= 4.0) { double nz = zr * zr - zi * zi + cr; zi = 2 * zr * zi + ci_d; zr = nz; it++; }
            line[x] = color(it, j->max);
        }
    }
}
#endif

static void *worker(void *arg) {
    job_t *j = (job_t *)arg;
    for (int y = j->y0; y < j->y1; y++) {
#if defined(__ARM_NEON)
        if (j->neon) row_neon(j, y); else
#endif
        row_scalar(j, y);
    }
    return NULL;
}

static int ncpu(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n < 1 ? 1 : n > 16 ? 16 : (int)n;
}

JNIEXPORT jlong JNICALL
Java_jp_springcat_arm32_Native_render(JNIEnv *env, jclass cls, jobject bmp, jdouble cx, jdouble cy,
                                      jdouble scale, jint maxIter, jboolean useNeon) {
    (void)cls;
    if (!palette_ready) make_palette();
    AndroidBitmapInfo info;
    void *pix;
    if (AndroidBitmap_getInfo(env, bmp, &info) < 0 || info.format != ANDROID_BITMAP_FORMAT_RGBA_8888) return -1;
    if (AndroidBitmap_lockPixels(env, bmp, &pix) < 0) return -1;

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int n = ncpu();
    pthread_t th[16];
    job_t jobs[16];
    // 行を交互に配るより、帯に分けた方がキャッシュに優しい。重い中心部が偏らないよう細かめに分割
    int bands = n, h = (int)info.height;
    for (int i = 0; i < bands; i++) {
        jobs[i] = (job_t){ (uint32_t *)pix, (int)info.stride, (int)info.width, h,
                           h * i / bands, h * (i + 1) / bands, maxIter, useNeon ? 1 : 0, cx, cy, scale };
        if (pthread_create(&th[i], NULL, worker, &jobs[i]) != 0) { worker(&jobs[i]); th[i] = 0; }
    }
    for (int i = 0; i < bands; i++) if (th[i]) pthread_join(th[i], NULL);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    AndroidBitmap_unlockPixels(env, bmp);
    return (jlong)((t1.tv_sec - t0.tv_sec) * 1000000LL + (t1.tv_nsec - t0.tv_nsec) / 1000);
}

JNIEXPORT jstring JNICALL
Java_jp_springcat_arm32_Native_info(JNIEnv *env, jclass cls) {
    (void)cls;
    char buf[512], hw[128] = "";
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "Hardware", 8) || !strncmp(line, "model name", 10)) {
                char *p = strchr(line, ':');
                if (p) { snprintf(hw, sizeof hw, "%s", p + 2); hw[strcspn(hw, "\n")] = 0; break; }
            }
        }
        fclose(f);
    }
    snprintf(buf, sizeof buf,
             "ネイティブ: armeabi-v7a (ARMv%d, %s)\n"
             "ポインタ幅: %u bit / NEON: %s / コア: %d\n"
             "コンパイラ: clang %s%s%s",
             __ARM_ARCH, __thumb__ ? "Thumb-2" : "ARM",
             (unsigned)(sizeof(void *) * 8),
#if defined(__ARM_NEON)
             "あり",
#else
             "なし",
#endif
             ncpu(), __clang_version__, hw[0] ? "\nCPU: " : "", hw);
    return (*env)->NewStringUTF(env, buf);
}
