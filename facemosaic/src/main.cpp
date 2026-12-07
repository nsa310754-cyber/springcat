// facemosaic — 動画に映っている顔をすべてモザイクにする (Android / bionic 用のコマンド)
//
//   facemosaic                      対話メニュー (Web 画面でアップロード / ファイルを指定して変換)
//   facemosaic serve [--lan]        Web 画面を開く: http://127.0.0.1:8080 で動画をアップロード → モザイク済みをダウンロード
//   facemosaic 入力.mp4 [出力.mp4]  ファイルを直接変換
//
// 中身: 動画の読み書きは FFmpeg (H.264 の書き出しは x264)、顔検出は libfacedetection (CNN、重みは内蔵)。
// 外部のコマンドもファイルも使わない。

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "facedetectcnn.h"

static const char *VERSION = "1.0.0";

// ============================================================================
//  設定
// ============================================================================

struct Options {
    int threshold = 55;      // 顔とみなす確からしさ (0〜100)。下げるほど見逃しが減り、誤検出が増える
    int detSize = 640;       // 顔を探すときの画像の長辺 (px)。上げると小さな顔も見つかるが遅くなる
    int blocks = 10;         // 顔の幅を何マスのモザイクにするか (小さいほど粗い)
    int margin = 30;         // 顔の枠を何 % 広げてからモザイクにするか (髪や耳まで隠す)
    int hold = 12;           // 顔を見失っても、何コマのあいだモザイクを残すか (ちらつき・見逃し対策)
    int detectEvery = 1;     // 何コマごとに顔を探すか (1 = 毎コマ。2 以上で速くなる)
    int crf = 20;            // 画質 (x264 の CRF。小さいほど高画質・大きなファイル)
    std::string preset = "veryfast";
    int port = 8080;
    bool lan = false;        // true なら同じ Wi-Fi の PC からも開ける
    std::string saveDir;     // Web 画面で変換したものを、ここにも保存する (空なら保存しない)
};

static Options g_opt;

// ============================================================================
//  小物
// ============================================================================

static std::mutex g_logMu;

// 簡易端末 (TERM=dumb) 向け: 色やカーソル移動は使わず、1 行ずつ出してすぐ flush する
static void logln(const char *fmt, ...) {
    std::lock_guard<std::mutex> lk(g_logMu);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

static std::string avErr(int e) {
    char b[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(e, b, sizeof(b));
    return b;
}

static std::string tmpDir() {
    const char *t = getenv("TMPDIR");
    std::string d = t && *t ? t : "";
    if (d.empty()) {
        const char *h = getenv("HOME");
        d = std::string(h && *h ? h : "/data/local/tmp") + "/.cache";
    }
    mkdir(d.c_str(), 0700);
    return d;
}

static bool fileExists(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static long long fileSize(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}

static std::string baseName(const std::string &p) {
    size_t s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

static std::string dirName(const std::string &p) {
    size_t s = p.find_last_of('/');
    return s == std::string::npos ? "." : (s == 0 ? "/" : p.substr(0, s));
}

static std::string stem(const std::string &name) {
    std::string b = baseName(name);
    size_t d = b.find_last_of('.');
    return d == std::string::npos || d == 0 ? b : b.substr(0, d);
}

static std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static bool copyFile(const std::string &from, const std::string &to) {
    FILE *i = fopen(from.c_str(), "rb");
    if (!i) return false;
    FILE *o = fopen(to.c_str(), "wb");
    if (!o) { fclose(i); return false; }
    std::vector<char> buf(1 << 20);
    size_t n;
    bool ok = true;
    while ((n = fread(buf.data(), 1, buf.size(), i)) > 0)
        if (fwrite(buf.data(), 1, n, o) != n) { ok = false; break; }
    fclose(i);
    if (fclose(o) != 0) ok = false;
    return ok;
}

// ============================================================================
//  顔検出 + モザイク
// ============================================================================

struct Box {
    int x, y, w, h;   // 元の (全画素の) 座標
    int ttl;          // あと何コマ残すか
};

static double iou(const Box &a, const Box &b) {
    int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return 0;
    double inter = double(x1 - x0) * (y1 - y0);
    return inter / (double(a.w) * a.h + double(b.w) * b.h - inter);
}

class FaceMasker {
public:
    // width/height: 動画の画素数。rotateCW: 表示するときに時計回りに回す角度 (縦撮り動画は 90 など)
    FaceMasker(int width, int height, int rotateCW, const Options &o)
        : W(width), H(height), rot(rotateCW), opt(o), result(0x20000) {
        double s = std::min(1.0, double(o.detSize) / std::max(W, H));
        dw = std::max(32, int(W * s) & ~1);
        dh = std::max(32, int(H * s) & ~1);
        scale = double(W) / dw;
        bgr.resize(size_t(dw) * dh * 3);
        upright.resize(bgr.size());
        sws = sws_getContext(W, H, AV_PIX_FMT_YUV420P, dw, dh, AV_PIX_FMT_BGR24, SWS_BILINEAR, nullptr, nullptr, nullptr);
    }
    ~FaceMasker() { sws_freeContext(sws); }

    long long facesSeen = 0;   // 見つけた顔の延べ数
    int lastCount = 0;         // いまモザイクをかけている数

    // yuv420p のコマ 1 枚を処理する (その場で書き換える)
    void process(AVFrame *f, bool detectNow) {
        if (detectNow) {
            auto found = detect(f);
            facesSeen += found.size();
            // 前のコマの枠と重なるものは新しい枠に置き換え、見つからなかった枠は少しのあいだ残す
            std::vector<Box> next;
            for (auto &n : found) next.push_back(n);
            for (auto &a : active) {
                bool matched = false;
                for (auto &n : found)
                    if (iou(a, n) > 0.2) { matched = true; break; }
                if (!matched && a.ttl > 0) next.push_back(a);
            }
            active.swap(next);
        }
        lastCount = 0;
        for (auto &b : active) {
            if (b.ttl <= 0) continue;
            pixelate(f, b);
            b.ttl--;
            lastCount++;
        }
        active.erase(std::remove_if(active.begin(), active.end(), [](const Box &b) { return b.ttl <= 0; }), active.end());
    }

private:
    int W, H, rot;
    const Options &opt;
    int dw, dh;
    double scale;
    SwsContext *sws = nullptr;
    std::vector<unsigned char> result, bgr, upright;
    std::vector<Box> active;

    std::vector<Box> detect(const AVFrame *f) {
        uint8_t *dst[4] = {bgr.data(), nullptr, nullptr, nullptr};
        int dstStride[4] = {dw * 3, 0, 0, 0};
        sws_scale(sws, f->data, f->linesize, 0, H, dst, dstStride);

        // 縦撮りの動画は横倒しのまま記録されているので、顔がまっすぐになる向きに回してから探す
        int rw = dw, rh = dh;
        const unsigned char *img = bgr.data();
        if (rot == 90 || rot == 180 || rot == 270) {
            if (rot != 180) { rw = dh; rh = dw; }
            for (int y = 0; y < dh; y++) {
                const unsigned char *s = bgr.data() + size_t(y) * dw * 3;
                for (int x = 0; x < dw; x++, s += 3) {
                    int xr, yr;
                    if (rot == 90) { xr = dh - 1 - y; yr = x; }
                    else if (rot == 180) { xr = dw - 1 - x; yr = dh - 1 - y; }
                    else { xr = y; yr = dw - 1 - x; }
                    unsigned char *d = upright.data() + (size_t(yr) * rw + xr) * 3;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
                }
            }
            img = upright.data();
        }

        int *res = facedetect_cnn(result.data(), const_cast<unsigned char *>(img), rw, rh, rw * 3);
        std::vector<Box> out;
        int n = res ? *res : 0;
        for (int i = 0; i < n; i++) {
            short *p = ((short *)(res + 1)) + 142 * i;
            int conf = p[0], x = p[1], y = p[2], w = p[3], h = p[4];
            if (getenv("FACEMOSAIC_DEBUG")) logln("  [顔の候補] 確からしさ %d  (%d,%d) %dx%d", conf, x, y, w, h);
            if (conf < opt.threshold || w <= 0 || h <= 0) continue;
            // 回した画像の座標 → 縮小画像の座標
            int ax, ay, bx, by;
            mapBack(x, y, ax, ay);
            mapBack(x + w, y + h, bx, by);
            double x0 = std::min(ax, bx), y0 = std::min(ay, by), x1 = std::max(ax, bx), y1 = std::max(ay, by);
            // 縮小画像 → 元の画素、そして枠を広げる
            x0 *= scale; y0 *= scale; x1 *= scale; y1 *= scale;
            double mx = (x1 - x0) * opt.margin / 100.0, my = (y1 - y0) * opt.margin / 100.0;
            Box b;
            b.x = int(x0 - mx);
            b.y = int(y0 - my * 1.3);   // 上 (髪) を少し多めに
            b.w = int(x1 - x0 + 2 * mx);
            b.h = int(y1 - y0 + my * 2.3);
            b.ttl = opt.hold;
            out.push_back(b);
        }
        return out;
    }

    // 回した画像の点 (xr, yr) を、回す前の縮小画像の点に戻す
    void mapBack(int xr, int yr, int &xs, int &ys) const {
        switch (rot) {
            case 90: xs = yr; ys = dh - 1 - xr; break;
            case 180: xs = dw - 1 - xr; ys = dh - 1 - yr; break;
            case 270: xs = dw - 1 - yr; ys = xr; break;
            default: xs = xr; ys = yr; break;
        }
    }

    // 枠の中を、ブロックごとの平均の色で塗る (Y と U・V それぞれ)
    void pixelate(AVFrame *f, const Box &b) {
        int x0 = std::max(0, b.x) & ~1, y0 = std::max(0, b.y) & ~1;
        int x1 = std::min(W, b.x + b.w), y1 = std::min(H, b.y + b.h);
        if (x1 <= x0 || y1 <= y0) return;
        int block = std::max(8, std::max(b.w, b.h) / std::max(2, opt.blocks)) & ~1;
        blur(f->data[0], f->linesize[0], x0, y0, x1, y1, block);
        blur(f->data[1], f->linesize[1], x0 / 2, y0 / 2, (x1 + 1) / 2, (y1 + 1) / 2, block / 2);
        blur(f->data[2], f->linesize[2], x0 / 2, y0 / 2, (x1 + 1) / 2, (y1 + 1) / 2, block / 2);
    }

    static void blur(uint8_t *plane, int stride, int x0, int y0, int x1, int y1, int block) {
        for (int by = y0; by < y1; by += block) {
            int ey = std::min(by + block, y1);
            for (int bx = x0; bx < x1; bx += block) {
                int ex = std::min(bx + block, x1);
                unsigned sum = 0, cnt = 0;
                for (int y = by; y < ey; y++) {
                    const uint8_t *r = plane + size_t(y) * stride;
                    for (int x = bx; x < ex; x++) sum += r[x];
                    cnt += ex - bx;
                }
                uint8_t v = uint8_t(sum / std::max(1u, cnt));
                for (int y = by; y < ey; y++) memset(plane + size_t(y) * stride + bx, v, ex - bx);
            }
        }
    }
};

// ============================================================================
//  動画の変換 (読む → 顔にモザイク → H.264 / AAC の MP4 に書く)
// ============================================================================

struct Progress {
    std::function<void(double percent, long long frames, long long faces, double fps)> onProgress;
    std::atomic<bool> *cancel = nullptr;
};

// 表示用の回転 (時計回りの度数 0/90/180/270)。スマホの縦撮り動画には入っている
static int displayRotation(const AVStream *st) {
    const AVPacketSideData *sd = av_packet_side_data_get(st->codecpar->coded_side_data,
                                                         st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * 4) return 0;
    double theta = -av_display_rotation_get((const int32_t *)sd->data);
    if (std::isnan(theta)) return 0;
    int r = int(std::lround(theta / 90.0)) * 90;
    r %= 360;
    if (r < 0) r += 360;
    return r;
}

class Transcoder {
public:
    ~Transcoder() { cleanup(); }

    std::string run(const std::string &in, const std::string &out, const Options &opt, Progress &prog) {
        int e;
        if ((e = avformat_open_input(&ic, in.c_str(), nullptr, nullptr)) < 0) return "動画を開けませんでした: " + avErr(e);
        if ((e = avformat_find_stream_info(ic, nullptr)) < 0) return "動画の中身を読めませんでした: " + avErr(e);
        vIn = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (vIn < 0) return "映像が入っていません";
        aIn = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, vIn, nullptr, 0);

        // ---------------- 映像の読み込み
        AVStream *vs = ic->streams[vIn];
        const AVCodec *vdc = avcodec_find_decoder(vs->codecpar->codec_id);
        if (!vdc) return std::string("この映像の形式には対応していません: ") + avcodec_get_name(vs->codecpar->codec_id);
        vDec = avcodec_alloc_context3(vdc);
        avcodec_parameters_to_context(vDec, vs->codecpar);
        vDec->pkt_timebase = vs->time_base;
        vDec->thread_count = 0;
        if ((e = avcodec_open2(vDec, vdc, nullptr)) < 0) return "映像を読み込めませんでした: " + avErr(e);

        if ((e = avformat_alloc_output_context2(&oc, nullptr, "mp4", out.c_str())) < 0 || !oc)
            return "出力を作れませんでした: " + avErr(e);

        // ---------------- 映像の書き出し (H.264 / x264)
        W = vDec->width & ~1;
        H = vDec->height & ~1;
        if (W < 16 || H < 16) return "映像の大きさが分かりません";
        const AVCodec *venc = avcodec_find_encoder_by_name("libx264");
        if (!venc) return "H.264 の書き出しが使えません";
        vEnc = avcodec_alloc_context3(venc);
        vEnc->width = W;
        vEnc->height = H;
        vEnc->pix_fmt = AV_PIX_FMT_YUV420P;
        vEnc->time_base = vs->time_base;
        AVRational fr = av_guess_frame_rate(ic, vs, nullptr);
        if (fr.num > 0 && fr.den > 0) {
            vEnc->framerate = fr;
            vEnc->gop_size = std::max(1, int(av_q2d(fr) * 2 + 0.5));
        }
        vEnc->sample_aspect_ratio = vDec->sample_aspect_ratio;
        vEnc->color_range = AVCOL_RANGE_MPEG;
        bool hdr = vDec->color_trc == AVCOL_TRC_SMPTE2084 || vDec->color_trc == AVCOL_TRC_ARIB_STD_B67;
        if (!hdr) {   // HDR (10bit) の動画は 8bit の普通の色にして書き出すので、色の情報は写さない
            vEnc->colorspace = vDec->colorspace;
            vEnc->color_primaries = vDec->color_primaries;
            vEnc->color_trc = vDec->color_trc;
        }
        vEnc->thread_count = 0;
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        av_opt_set(vEnc->priv_data, "preset", opt.preset.c_str(), 0);
        av_opt_set(vEnc->priv_data, "crf", std::to_string(opt.crf).c_str(), 0);
        if ((e = avcodec_open2(vEnc, venc, nullptr)) < 0) return "H.264 の書き出しを始められませんでした: " + avErr(e);
        vOut = avformat_new_stream(oc, nullptr);
        avcodec_parameters_from_context(vOut->codecpar, vEnc);
        vOut->time_base = vEnc->time_base;
        vOut->avg_frame_rate = fr;
        // 縦撮りの向きの情報をそのまま写す (再生するときに正しい向きになる)
        const AVPacketSideData *dm = av_packet_side_data_get(vs->codecpar->coded_side_data,
                                                             vs->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (dm) {
            AVPacketSideData *d = av_packet_side_data_new(&vOut->codecpar->coded_side_data,
                                                          &vOut->codecpar->nb_coded_side_data,
                                                          AV_PKT_DATA_DISPLAYMATRIX, dm->size, 0);
            if (d) memcpy(d->data, dm->data, dm->size);
        }
        rotation = displayRotation(vs);

        // ---------------- 音声 (そのまま写すか、AAC に変換する)
        if (aIn >= 0) {
            std::string err = setupAudio();
            if (!err.empty()) {
                logln("  (音声は付けません: %s)", err.c_str());
                aIn = -1;
            }
        }

        if ((e = avio_open(&oc->pb, out.c_str(), AVIO_FLAG_WRITE)) < 0) return "出力ファイルを作れませんでした: " + avErr(e);
        AVDictionary *mux = nullptr;
        av_dict_set(&mux, "movflags", "+faststart", 0);   // ダウンロード中でも再生を始められる形にする
        e = avformat_write_header(oc, &mux);
        av_dict_free(&mux);
        if (e < 0) return "出力を書き始められませんでした: " + avErr(e);

        // ---------------- 本体
        masker.reset(new FaceMasker(W, H, rotation, opt));
        double duration = ic->duration > 0 ? ic->duration / double(AV_TIME_BASE) : 0;
        double start = ic->start_time != AV_NOPTS_VALUE ? ic->start_time / double(AV_TIME_BASE) : 0;
        auto t0 = std::chrono::steady_clock::now();
        auto lastReport = t0;
        AVPacket *pkt = av_packet_alloc();
        AVFrame *fr2 = av_frame_alloc();
        std::string err;
        long long frameNo = 0;

        auto report = [&](bool force) {
            auto now = std::chrono::steady_clock::now();
            if (!force && now - lastReport < std::chrono::milliseconds(700)) return;
            lastReport = now;
            double sec = std::chrono::duration<double>(now - t0).count();
            double pct = 0;
            if (duration > 0 && lastPts != AV_NOPTS_VALUE)
                pct = std::min(99.9, std::max(0.0, (lastPts * av_q2d(vs->time_base) - start) / duration * 100));
            if (force) pct = 100;
            if (prog.onProgress) prog.onProgress(pct, frames, masker->facesSeen, sec > 0 ? frames / sec : 0);
        };

        auto handleVideoFrame = [&](AVFrame *f) -> std::string {
            if (!toYuv) {
                toYuv = av_frame_alloc();
                toYuv->format = AV_PIX_FMT_YUV420P;
                toYuv->width = W;
                toYuv->height = H;
                if (av_frame_get_buffer(toYuv, 0) < 0) return "メモリが足りません";
            }
            if (!sws || f->width != swsW || f->height != swsH || f->format != swsFmt) {
                sws_freeContext(sws);
                swsW = f->width; swsH = f->height; swsFmt = f->format;
                sws = sws_getContext(f->width, f->height, (AVPixelFormat)f->format, W, H, AV_PIX_FMT_YUV420P,
                                     SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws) return "この映像の色の形式には対応していません";
                // 色の範囲 (フルレンジの動画も普通の範囲にそろえる)
                int *invT, *t, srcRange, dstRange, br, ct, sat;
                if (sws_getColorspaceDetails(sws, &invT, &srcRange, &t, &dstRange, &br, &ct, &sat) >= 0) {
                    srcRange = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P;
                    sws_setColorspaceDetails(sws, invT, srcRange, t, 0, br, ct, sat);
                }
            }
            if (av_frame_make_writable(toYuv) < 0) return "メモリが足りません";
            sws_scale(sws, f->data, f->linesize, 0, f->height, toYuv->data, toYuv->linesize);

            masker->process(toYuv, frameNo % std::max(1, g_opt.detectEvery) == 0);
            frameNo++;

            int64_t pts = f->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE) pts = lastPts == AV_NOPTS_VALUE ? 0 : lastPts + std::max<int64_t>(1, f->duration);
            if (lastPts != AV_NOPTS_VALUE && pts <= lastPts) pts = lastPts + 1;   // 時刻は必ず増やす
            lastPts = pts;
            toYuv->pts = pts;
            toYuv->duration = f->duration;
            frames++;
            report(false);
            return encodeVideo(toYuv);
        };

        while (err.empty()) {
            if (prog.cancel && prog.cancel->load()) { err = "中止しました"; break; }
            int r = av_read_frame(ic, pkt);
            if (r == AVERROR_EOF) break;
            if (r < 0) { err = "動画の読み込みに失敗しました: " + avErr(r); break; }
            if (pkt->stream_index == vIn) {
                r = avcodec_send_packet(vDec, pkt);
                if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_INVALIDDATA) err = "映像の読み込みに失敗しました: " + avErr(r);
                while (err.empty() && avcodec_receive_frame(vDec, fr2) == 0) {
                    err = handleVideoFrame(fr2);
                    av_frame_unref(fr2);
                }
            } else if (pkt->stream_index == aIn) {
                err = handleAudioPacket(pkt);
            }
            av_packet_unref(pkt);
        }
        if (err.empty()) {
            avcodec_send_packet(vDec, nullptr);   // 残りのコマを出し切る
            while (err.empty() && avcodec_receive_frame(vDec, fr2) == 0) {
                err = handleVideoFrame(fr2);
                av_frame_unref(fr2);
            }
        }
        if (err.empty()) err = encodeVideo(nullptr);
        if (err.empty() && aIn >= 0) err = flushAudio();
        av_packet_free(&pkt);
        av_frame_free(&fr2);
        if (err.empty()) {
            if ((e = av_write_trailer(oc)) < 0) err = "書き終わりに失敗しました: " + avErr(e);
        }
        if (err.empty()) report(true);
        return err;
    }

    long long frames = 0;
    long long faces() const { return masker ? masker->facesSeen : 0; }

private:
    AVFormatContext *ic = nullptr, *oc = nullptr;
    AVCodecContext *vDec = nullptr, *vEnc = nullptr, *aDec = nullptr, *aEnc = nullptr;
    AVStream *vOut = nullptr, *aOut = nullptr;
    int vIn = -1, aIn = -1, W = 0, H = 0, rotation = 0;
    SwsContext *sws = nullptr;
    int swsW = 0, swsH = 0, swsFmt = -1;
    AVFrame *toYuv = nullptr;
    std::unique_ptr<FaceMasker> masker;
    int64_t lastPts = AV_NOPTS_VALUE;
    bool audioCopy = false;
    SwrContext *swr = nullptr;
    AVAudioFifo *fifo = nullptr;
    int64_t audioPts = 0;

    std::string writePackets(AVCodecContext *enc, AVStream *st) {
        AVPacket *p = av_packet_alloc();
        std::string err;
        while (true) {
            int r = avcodec_receive_packet(enc, p);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
            if (r < 0) { err = "書き出しに失敗しました: " + avErr(r); break; }
            av_packet_rescale_ts(p, enc->time_base, st->time_base);
            p->stream_index = st->index;
            r = av_interleaved_write_frame(oc, p);
            if (r < 0) { err = "書き込みに失敗しました (空き容量を確認してください): " + avErr(r); break; }
        }
        av_packet_free(&p);
        return err;
    }

    std::string encodeVideo(AVFrame *f) {
        int r = avcodec_send_frame(vEnc, f);
        if (r < 0 && r != AVERROR_EOF) return "H.264 の書き出しに失敗しました: " + avErr(r);
        return writePackets(vEnc, vOut);
    }

    std::string setupAudio() {
        AVStream *as = ic->streams[aIn];
        bool mp4In = ic->iformat && strstr(ic->iformat->name, "mp4");
        if (as->codecpar->codec_id == AV_CODEC_ID_AAC && mp4In) {
            // MP4 の AAC はそのまま写す (音質が落ちない)
            audioCopy = true;
            aOut = avformat_new_stream(oc, nullptr);
            avcodec_parameters_copy(aOut->codecpar, as->codecpar);
            aOut->codecpar->codec_tag = 0;
            aOut->time_base = as->time_base;
            return "";
        }
        const AVCodec *adc = avcodec_find_decoder(as->codecpar->codec_id);
        if (!adc) return std::string("形式 ") + avcodec_get_name(as->codecpar->codec_id) + " に対応していません";
        aDec = avcodec_alloc_context3(adc);
        avcodec_parameters_to_context(aDec, as->codecpar);
        aDec->pkt_timebase = as->time_base;
        if (avcodec_open2(aDec, adc, nullptr) < 0) return "音声を読み込めません";
        const AVCodec *aenc = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!aenc) return "AAC の書き出しが使えません";
        aEnc = avcodec_alloc_context3(aenc);
        static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
        aEnc->sample_rate = 48000;
        for (int r : rates) if (r == aDec->sample_rate) aEnc->sample_rate = r;
        if (aDec->ch_layout.nb_channels <= 2 && aDec->ch_layout.nb_channels > 0) av_channel_layout_default(&aEnc->ch_layout, aDec->ch_layout.nb_channels);
        else av_channel_layout_default(&aEnc->ch_layout, 2);
        aEnc->sample_fmt = AV_SAMPLE_FMT_FLTP;
        aEnc->bit_rate = 160000;
        aEnc->time_base = AVRational{1, aEnc->sample_rate};
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (avcodec_open2(aEnc, aenc, nullptr) < 0) return "AAC の書き出しを始められません";
        aOut = avformat_new_stream(oc, nullptr);
        avcodec_parameters_from_context(aOut->codecpar, aEnc);
        aOut->time_base = aEnc->time_base;
        AVChannelLayout inLayout;
        if (aDec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || aDec->ch_layout.nb_channels == 0)
            av_channel_layout_default(&inLayout, std::max(1, aDec->ch_layout.nb_channels));
        else
            av_channel_layout_copy(&inLayout, &aDec->ch_layout);
        int e = swr_alloc_set_opts2(&swr, &aEnc->ch_layout, aEnc->sample_fmt, aEnc->sample_rate,
                                    &inLayout, aDec->sample_fmt, aDec->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&inLayout);
        if (e < 0 || swr_init(swr) < 0) return "音声の変換を始められません";
        fifo = av_audio_fifo_alloc(aEnc->sample_fmt, aEnc->ch_layout.nb_channels, 4096);
        return "";
    }

    std::string handleAudioPacket(AVPacket *pkt) {
        if (audioCopy) {
            av_packet_rescale_ts(pkt, ic->streams[aIn]->time_base, aOut->time_base);
            pkt->stream_index = aOut->index;
            pkt->pos = -1;
            int r = av_interleaved_write_frame(oc, pkt);
            return r < 0 ? "音声の書き込みに失敗しました: " + avErr(r) : "";
        }
        if (avcodec_send_packet(aDec, pkt) < 0) return "";   // 壊れた音声は飛ばす
        return drainAudioDecoder();
    }

    std::string drainAudioDecoder() {
        AVFrame *f = av_frame_alloc();
        std::string err;
        while (err.empty() && avcodec_receive_frame(aDec, f) == 0) {
            int outMax = swr_get_out_samples(swr, f->nb_samples);
            uint8_t **buf = nullptr;
            av_samples_alloc_array_and_samples(&buf, nullptr, aEnc->ch_layout.nb_channels, outMax, aEnc->sample_fmt, 0);
            int n = swr_convert(swr, buf, outMax, (const uint8_t **)f->extended_data, f->nb_samples);
            if (n > 0) av_audio_fifo_write(fifo, (void **)buf, n);
            av_freep(&buf[0]);
            av_freep(&buf);
            av_frame_unref(f);
            err = encodeAudioFromFifo(false);
        }
        av_frame_free(&f);
        return err;
    }

    std::string encodeAudioFromFifo(bool last) {
        std::string err;
        int fs = aEnc->frame_size > 0 ? aEnc->frame_size : 1024;
        while (err.empty() && (av_audio_fifo_size(fifo) >= fs || (last && av_audio_fifo_size(fifo) > 0))) {
            int n = std::min(fs, av_audio_fifo_size(fifo));
            AVFrame *f = av_frame_alloc();
            f->nb_samples = n;
            av_channel_layout_copy(&f->ch_layout, &aEnc->ch_layout);
            f->format = aEnc->sample_fmt;
            f->sample_rate = aEnc->sample_rate;
            av_frame_get_buffer(f, 0);
            av_audio_fifo_read(fifo, (void **)f->data, n);
            f->pts = audioPts;
            audioPts += n;
            if (avcodec_send_frame(aEnc, f) < 0) err = "AAC の書き出しに失敗しました";
            av_frame_free(&f);
            if (err.empty()) err = writePackets(aEnc, aOut);
        }
        return err;
    }

    std::string flushAudio() {
        if (audioCopy) return "";
        avcodec_send_packet(aDec, nullptr);
        std::string err = drainAudioDecoder();
        if (err.empty()) err = encodeAudioFromFifo(true);
        if (err.empty()) {
            avcodec_send_frame(aEnc, nullptr);
            err = writePackets(aEnc, aOut);
        }
        return err;
    }

    void cleanup() {
        if (oc && oc->pb && !(oc->oformat->flags & AVFMT_NOFILE)) avio_closep(&oc->pb);
        avformat_free_context(oc);
        oc = nullptr;
        avformat_close_input(&ic);
        avcodec_free_context(&vDec);
        avcodec_free_context(&vEnc);
        avcodec_free_context(&aDec);
        avcodec_free_context(&aEnc);
        sws_freeContext(sws);
        sws = nullptr;
        av_frame_free(&toYuv);
        swr_free(&swr);
        if (fifo) av_audio_fifo_free(fifo);
        fifo = nullptr;
    }
};

// 1 本変換する。成功なら空文字、失敗なら理由
static std::string convertFile(const std::string &in, const std::string &out, Progress &prog,
                               long long *framesOut = nullptr, long long *facesOut = nullptr) {
    Transcoder t;
    std::string err = t.run(in, out, g_opt, prog);
    if (framesOut) *framesOut = t.frames;
    if (facesOut) *facesOut = t.faces();
    if (!err.empty()) unlink(out.c_str());
    return err;
}

// ============================================================================
//  Web 画面 (アップロード → 変換 → ダウンロード)
// ============================================================================

struct Job {
    std::string id, name, inPath, outPath;
    std::string state = "queued";   // queued / processing / done / error
    std::string message;
    double percent = 0;
    long long frames = 0, faces = 0;
    double fps = 0;
    long long size = 0;
};

static std::mutex g_jobsMu;
static std::condition_variable g_jobsCv;
static std::map<std::string, std::shared_ptr<Job>> g_jobs;
static std::vector<std::string> g_jobOrder;
static std::deque<std::shared_ptr<Job>> g_queue;
static std::atomic<bool> g_quit{false};
static std::atomic<bool> g_cancelCurrent{false};

static std::string newId() {
    static std::atomic<unsigned> counter{0};
    char b[32];
    snprintf(b, sizeof b, "%08lx%04x", (unsigned long)time(nullptr), (counter++ * 2654435761u + getpid()) & 0xffff);
    return b;
}

static std::string jsonEsc(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

static std::string jobJson(const Job &j) {
    char b[256];
    snprintf(b, sizeof b, "\"percent\":%.1f,\"frames\":%lld,\"faces\":%lld,\"fps\":%.1f,\"size\":%lld",
             j.percent, j.frames, j.faces, j.fps, j.size);
    return "{\"id\":\"" + j.id + "\",\"name\":\"" + jsonEsc(j.name) + "\",\"state\":\"" + j.state +
           "\",\"message\":\"" + jsonEsc(j.message) + "\"," + b + "}";
}

static void worker() {
    while (!g_quit) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lk(g_jobsMu);
            g_jobsCv.wait(lk, [] { return g_quit || !g_queue.empty(); });
            if (g_quit) return;
            job = g_queue.front();
            g_queue.pop_front();
            job->state = "processing";
        }
        logln("[変換開始] %s", job->name.c_str());
        g_cancelCurrent = false;
        Progress prog;
        prog.cancel = &g_cancelCurrent;
        int lastTen = -1;
        prog.onProgress = [&](double pct, long long frames, long long faces, double fps) {
            {
                std::lock_guard<std::mutex> lk(g_jobsMu);
                job->percent = pct;
                job->frames = frames;
                job->faces = faces;
                job->fps = fps;
            }
            if (int(pct / 10) != lastTen) {
                lastTen = int(pct / 10);
                logln("  %s: %3.0f%%  (%lld コマ, %.1f コマ/秒, 顔 延べ %lld)", job->name.c_str(), pct, frames, fps, faces);
            }
        };
        long long frames = 0, faces = 0;
        std::string err = convertFile(job->inPath, job->outPath, prog, &frames, &faces);
        unlink(job->inPath.c_str());   // アップロードされた元の動画は消す
        std::string saved;
        if (err.empty() && !g_opt.saveDir.empty()) {
            std::string dst = g_opt.saveDir + "/" + stem(job->name) + "_mosaic.mp4";
            if (copyFile(job->outPath, dst)) saved = dst;
        }
        {
            std::lock_guard<std::mutex> lk(g_jobsMu);
            job->frames = frames;
            job->faces = faces;
            if (err.empty()) {
                job->state = "done";
                job->percent = 100;
                job->size = fileSize(job->outPath);
                job->message = saved.empty() ? "" : "端末の " + saved + " にも保存しました";
            } else {
                job->state = "error";
                job->message = err;
            }
        }
        if (err.empty()) logln("[完了] %s (%lld コマ, 顔 延べ %lld)%s%s", job->name.c_str(), frames, faces,
                               saved.empty() ? "" : " → ", saved.c_str());
        else logln("[失敗] %s: %s", job->name.c_str(), err.c_str());
    }
}

static const char *PAGE = R"HTML(<!doctype html>
<html lang="ja"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>顔モザイク</title>
<style>
:root{color-scheme:light dark;--bg:#f5f6f8;--card:#fff;--fg:#1d2330;--sub:#5b6474;--acc:#2563eb;--ok:#16a34a;--ng:#dc2626;--line:#dde1e7}
@media(prefers-color-scheme:dark){:root{--bg:#111418;--card:#1a1e24;--fg:#e5e7eb;--sub:#9aa3b2;--acc:#60a5fa;--ok:#4ade80;--ng:#f87171;--line:#2a2f37}}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.6 system-ui,sans-serif}
main{max-width:640px;margin:0 auto;padding:16px}
h1{font-size:1.3rem;margin:8px 0 4px}
p.sub{color:var(--sub);margin:0 0 16px;font-size:.92rem}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin-bottom:14px}
label.pick{display:block;border:2px dashed var(--line);border-radius:10px;padding:22px;text-align:center;cursor:pointer}
input[type=file]{display:none}
button,a.btn{display:inline-block;background:var(--acc);color:#fff;border:0;border-radius:8px;padding:10px 18px;font-size:1rem;text-decoration:none;cursor:pointer}
button:disabled{opacity:.5}
.bar{height:10px;background:var(--line);border-radius:5px;overflow:hidden;margin:8px 0}
.bar>i{display:block;height:100%;width:0;background:var(--acc);transition:width .3s}
.job{border-top:1px solid var(--line);padding:12px 0}
.job:first-child{border-top:0}
.st{font-size:.9rem;color:var(--sub)}
.done{color:var(--ok)}.err{color:var(--ng)}
video{width:100%;border-radius:8px;margin:8px 0;background:#000}
</style></head><body><main>
<h1>動画の顔にモザイク</h1>
<p class="sub">動画を選ぶと、映っている顔をすべて探してモザイクをかけ、MP4 でダウンロードできます。処理はこの端末の中だけで行います (どこにも送りません)。</p>
<div class="card">
<label class="pick" id="pick">動画を選ぶ<br><span class="st" id="pickname">(タップしてファイルを選択)</span>
<input type="file" id="file" accept="video/*"></label>
<div style="margin-top:12px"><button id="go" disabled>アップロードしてモザイクをかける</button></div>
<div class="bar" id="upbar" hidden><i></i></div><div class="st" id="upst"></div>
</div>
<div class="card"><div id="jobs"><span class="st">まだありません</span></div></div>
</main><script>
const $=s=>document.querySelector(s);let file=null;const shown={};
$('#file').onchange=e=>{file=e.target.files[0];$('#pickname').textContent=file?file.name+' ('+(file.size/1048576).toFixed(1)+' MB)':'';$('#go').disabled=!file};
$('#go').onclick=()=>{if(!file)return;$('#go').disabled=true;const x=new XMLHttpRequest();
x.open('POST','/upload?name='+encodeURIComponent(file.name));$('#upbar').hidden=false;
x.upload.onprogress=e=>{if(e.lengthComputable){const p=e.loaded/e.total*100;$('#upbar>i').style.width=p+'%';$('#upst').textContent='アップロード中… '+p.toFixed(0)+'%'}};
x.onload=()=>{$('#upbar').hidden=true;$('#go').disabled=false;if(x.status==200){$('#upst').textContent='受け付けました';refresh()}else $('#upst').textContent='失敗: '+x.responseText};
x.onerror=()=>{$('#upbar').hidden=true;$('#go').disabled=false;$('#upst').textContent='通信に失敗しました'};x.send(file)};
function esc(s){return s.replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
async function refresh(){let r;try{r=await (await fetch('/jobs')).json()}catch(e){return}
if(!r.length)return;const box=$('#jobs');if(box.querySelector('.st:only-child'))box.innerHTML='';
for(const j of r){let el=document.getElementById('j'+j.id);if(!el){el=document.createElement('div');el.className='job';el.id='j'+j.id;box.prepend(el);el.innerHTML='<b></b><div class="st"></div><div class="bar"><i></i></div><div class="out"></div>'}
el.querySelector('b').textContent=j.name;const st=el.querySelector('.st'),bar=el.querySelector('.bar');
if(j.state=='queued'){st.textContent='順番待ち';bar.hidden=false}
else if(j.state=='processing'){st.textContent='モザイク処理中… '+j.percent.toFixed(0)+'%  ('+j.frames+' コマ, '+j.fps.toFixed(1)+' コマ/秒, 顔 延べ '+j.faces+')';bar.hidden=false;bar.firstChild.style.width=j.percent+'%'}
else if(j.state=='done'){st.className='st done';st.textContent='完了 ('+j.frames+' コマ, 顔 延べ '+j.faces+', '+(j.size/1048576).toFixed(1)+' MB) '+j.message;bar.hidden=true;
 if(!shown[j.id]){shown[j.id]=1;const n=j.name.replace(/\.[^.]*$/,'')+'_mosaic.mp4';el.querySelector('.out').innerHTML='<video controls playsinline preload="metadata" src="/view?id='+j.id+'"></video><a class="btn" href="/download?id='+j.id+'" download="'+esc(n)+'">ダウンロード</a>'}}
else{st.className='st err';st.textContent='失敗: '+j.message;bar.hidden=true}}}
setInterval(refresh,1000);refresh();
</script></body></html>)HTML";

struct Request {
    std::string method, path, query;
    std::map<std::string, std::string> headers;   // 名前は小文字
    std::string bodyStart;                        // ヘッダと一緒に読んでしまった本文の先頭
};

static std::string urlDecode(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            o += char(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else if (s[i] == '+') o += ' ';
        else o += s[i];
    }
    return o;
}

static std::string urlEncode(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || strchr("-._~", c)) o += char(c);
        else { char b[4]; snprintf(b, sizeof b, "%%%02X", c); o += b; }
    }
    return o;
}

static std::string queryParam(const std::string &q, const std::string &key) {
    size_t p = 0;
    while (p <= q.size()) {
        size_t amp = q.find('&', p);
        std::string kv = q.substr(p, amp == std::string::npos ? std::string::npos : amp - p);
        size_t eq = kv.find('=');
        if (eq != std::string::npos && kv.substr(0, eq) == key) return urlDecode(kv.substr(eq + 1));
        if (amp == std::string::npos) break;
        p = amp + 1;
    }
    return "";
}

static bool sendAll(int fd, const char *d, size_t n) {
    while (n > 0) {
        ssize_t w = send(fd, d, n, MSG_NOSIGNAL);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; return false; }
        d += w;
        n -= size_t(w);
    }
    return true;
}

static void respond(int fd, int code, const char *status, const std::string &type, const std::string &body,
                    const std::string &extra = "") {
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\nContent-Type: " + type +
                    "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nCache-Control: no-store\r\n" + extra +
                    "Connection: close\r\n\r\n";
    sendAll(fd, h.data(), h.size());
    sendAll(fd, body.data(), body.size());
}

static bool readRequest(int fd, Request &rq) {
    std::string buf;
    char tmp[8192];
    size_t end;
    while ((end = buf.find("\r\n\r\n")) == std::string::npos) {
        if (buf.size() > 65536) return false;
        ssize_t n = recv(fd, tmp, sizeof tmp, 0);
        if (n <= 0) return false;
        buf.append(tmp, size_t(n));
    }
    std::string head = buf.substr(0, end);
    rq.bodyStart = buf.substr(end + 4);
    size_t le = head.find("\r\n");
    std::string line = head.substr(0, le);
    size_t s1 = line.find(' '), s2 = line.find(' ', s1 + 1);
    if (s1 == std::string::npos || s2 == std::string::npos) return false;
    rq.method = line.substr(0, s1);
    std::string target = line.substr(s1 + 1, s2 - s1 - 1);
    size_t qm = target.find('?');
    rq.path = target.substr(0, qm);
    rq.query = qm == std::string::npos ? "" : target.substr(qm + 1);
    size_t p = le == std::string::npos ? head.size() : le + 2;
    while (p < head.size()) {
        size_t e = head.find("\r\n", p);
        if (e == std::string::npos) e = head.size();
        std::string h = head.substr(p, e - p);
        size_t c = h.find(':');
        if (c != std::string::npos) {
            std::string k = h.substr(0, c);
            for (auto &ch : k) ch = char(tolower((unsigned char)ch));
            rq.headers[k] = trim(h.substr(c + 1));
        }
        p = e + 2;
    }
    return true;
}

// アップロード: 本文 (動画そのもの) を一時ファイルに保存して、変換の順番待ちに入れる
static void handleUpload(int fd, Request &rq) {
    std::string name = baseName(queryParam(rq.query, "name"));
    if (name.empty()) name = "video.mp4";
    auto it = rq.headers.find("content-length");
    if (it == rq.headers.end()) { respond(fd, 411, "Length Required", "text/plain; charset=utf-8", "大きさ (Content-Length) が必要です"); return; }
    long long len = atoll(it->second.c_str());
    if (len <= 0) { respond(fd, 400, "Bad Request", "text/plain; charset=utf-8", "空のファイルです"); return; }
    std::string dir = tmpDir();
    struct statvfs vf;
    if (statvfs(dir.c_str(), &vf) == 0 && (long long)vf.f_bavail * vf.f_frsize < len * 2 + (64LL << 20)) {
        respond(fd, 507, "Insufficient Storage", "text/plain; charset=utf-8", "端末の空き容量が足りません");
        return;
    }
    auto job = std::make_shared<Job>();
    job->id = newId();
    job->name = name;
    std::string ext;
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && name.size() - dot <= 6) ext = name.substr(dot);
    job->inPath = dir + "/fm-" + job->id + "-in" + ext;
    job->outPath = dir + "/fm-" + job->id + "-out.mp4";
    FILE *f = fopen(job->inPath.c_str(), "wb");
    if (!f) { respond(fd, 500, "Error", "text/plain; charset=utf-8", "一時ファイルを作れません: " + job->inPath); return; }
    long long got = (long long)std::min<size_t>(rq.bodyStart.size(), size_t(len));
    fwrite(rq.bodyStart.data(), 1, size_t(got), f);
    std::vector<char> buf(1 << 20);
    while (got < len) {
        ssize_t n = recv(fd, buf.data(), size_t(std::min<long long>(buf.size(), len - got)), 0);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; break; }
        if (fwrite(buf.data(), 1, size_t(n), f) != size_t(n)) break;
        got += n;
    }
    fclose(f);
    if (got != len) {
        unlink(job->inPath.c_str());
        respond(fd, 400, "Bad Request", "text/plain; charset=utf-8", "アップロードが途中で切れました");
        logln("[アップロード失敗] %s (%lld / %lld バイト)", name.c_str(), got, len);
        return;
    }
    logln("[受付] %s (%.1f MB)", name.c_str(), len / 1048576.0);
    {
        std::lock_guard<std::mutex> lk(g_jobsMu);
        g_jobs[job->id] = job;
        g_jobOrder.push_back(job->id);
        g_queue.push_back(job);
    }
    g_jobsCv.notify_all();
    respond(fd, 200, "OK", "application/json", "{\"id\":\"" + job->id + "\"}");
}

// 変換済みの動画を送る (ダウンロード、または <video> での再生。Range にも対応)
static void handleFile(int fd, Request &rq, bool attachment) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lk(g_jobsMu);
        auto it = g_jobs.find(queryParam(rq.query, "id"));
        if (it != g_jobs.end() && it->second->state == "done") job = it->second;
    }
    if (!job) { respond(fd, 404, "Not Found", "text/plain; charset=utf-8", "見つかりません"); return; }
    FILE *f = fopen(job->outPath.c_str(), "rb");
    if (!f) { respond(fd, 404, "Not Found", "text/plain; charset=utf-8", "ファイルがありません"); return; }
    long long size = fileSize(job->outPath), from = 0, to = size - 1;
    bool partial = false;
    auto rg = rq.headers.find("range");
    if (rg != rq.headers.end() && rg->second.compare(0, 6, "bytes=") == 0) {
        std::string r = rg->second.substr(6);
        size_t dash = r.find('-');
        if (dash != std::string::npos && r.find(',') == std::string::npos) {
            std::string a = r.substr(0, dash), b = r.substr(dash + 1);
            if (a.empty() && !b.empty()) { from = std::max(0LL, size - atoll(b.c_str())); }
            else { from = atoll(a.c_str()); if (!b.empty()) to = std::min(size - 1, atoll(b.c_str())); }
            if (from <= to && from < size) partial = true; else { from = 0; to = size - 1; }
        }
    }
    std::string outName = stem(job->name) + "_mosaic.mp4";
    std::string h = std::string("HTTP/1.1 ") + (partial ? "206 Partial Content" : "200 OK") +
                    "\r\nContent-Type: video/mp4\r\nAccept-Ranges: bytes\r\nContent-Length: " + std::to_string(to - from + 1) + "\r\n";
    if (partial) h += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(size) + "\r\n";
    if (attachment) h += "Content-Disposition: attachment; filename=\"mosaic.mp4\"; filename*=UTF-8''" + urlEncode(outName) + "\r\n";
    h += "Connection: close\r\n\r\n";
    if (sendAll(fd, h.data(), h.size()) && rq.method != "HEAD") {
        fseeko(f, from, SEEK_SET);
        std::vector<char> buf(1 << 20);
        long long left = to - from + 1;
        while (left > 0) {
            size_t n = fread(buf.data(), 1, size_t(std::min<long long>(left, buf.size())), f);
            if (n == 0 || !sendAll(fd, buf.data(), n)) break;
            left -= (long long)n;
        }
    }
    fclose(f);
    if (attachment) logln("[ダウンロード] %s", outName.c_str());
}

static void handleClient(int fd) {
    Request rq;
    if (readRequest(fd, rq)) {
        if ((rq.method == "POST" || rq.method == "PUT") && rq.path == "/upload") handleUpload(fd, rq);
        else if (rq.method == "GET" && rq.path == "/") respond(fd, 200, "OK", "text/html; charset=utf-8", PAGE);
        else if (rq.method == "GET" && rq.path == "/jobs") {
            std::string o = "[";
            std::lock_guard<std::mutex> lk(g_jobsMu);
            for (size_t i = 0; i < g_jobOrder.size(); i++) {
                if (i) o += ",";
                o += jobJson(*g_jobs[g_jobOrder[i]]);
            }
            respond(fd, 200, "OK", "application/json", o + "]");
        } else if (rq.method == "GET" && rq.path == "/status") {
            std::lock_guard<std::mutex> lk(g_jobsMu);
            auto it = g_jobs.find(queryParam(rq.query, "id"));
            if (it == g_jobs.end()) respond(fd, 404, "Not Found", "application/json", "{}");
            else respond(fd, 200, "OK", "application/json", jobJson(*it->second));
        } else if ((rq.method == "GET" || rq.method == "HEAD") && rq.path == "/download") handleFile(fd, rq, true);
        else if ((rq.method == "GET" || rq.method == "HEAD") && rq.path == "/view") handleFile(fd, rq, false);
        else if (rq.path == "/favicon.ico") respond(fd, 204, "No Content", "text/plain", "");
        else respond(fd, 404, "Not Found", "text/plain; charset=utf-8", "見つかりません");
    }
    close(fd);
}

static std::vector<std::string> lanAddresses() {
    std::vector<std::string> v;
    struct ifaddrs *ifa = nullptr;
    if (getifaddrs(&ifa) != 0) return v;
    for (auto *p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || (p->ifa_flags & IFF_LOOPBACK)) continue;
        char b[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &((sockaddr_in *)p->ifa_addr)->sin_addr, b, sizeof b);
        v.push_back(std::string(b) + " (" + p->ifa_name + ")");
    }
    freeifaddrs(ifa);
    return v;
}

static void cleanupOldTemp() {
    // 前回の一時ファイル (fm-…) を消す
    std::string dir = tmpDir();
    if (auto *d = opendir(dir.c_str())) {
        while (auto *e = readdir(d)) {
            std::string n = e->d_name;
            if (n.compare(0, 3, "fm-") == 0) unlink((dir + "/" + n).c_str());
        }
        closedir(d);
    }
}

static int serve() {
    cleanupOldTemp();
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(uint16_t(g_opt.port));
    a.sin_addr.s_addr = htonl(g_opt.lan ? INADDR_ANY : INADDR_LOOPBACK);
    if (::bind(s, (sockaddr *)&a, sizeof a) < 0 || listen(s, 16) < 0) {
        logln("ポート %d を使えません (%s)。--port で別の番号を指定してください。", g_opt.port, strerror(errno));
        close(s);
        return 1;
    }
    std::thread(worker).detach();
    std::thread([s] {
        while (!g_quit) {
            int c = accept(s, nullptr, nullptr);
            if (c < 0) { if (errno == EINTR) continue; break; }
            std::thread(handleClient, c).detach();
        }
    }).detach();

    logln("");
    logln("Web 画面を開きました。この端末のブラウザ (Chrome など) で次のアドレスを開いてください:");
    logln("    http://127.0.0.1:%d", g_opt.port);
    if (g_opt.lan) {
        for (auto &ip : lanAddresses()) logln("    同じ Wi-Fi の PC などから: http://%s:%d", ip.substr(0, ip.find(' ')).c_str(), g_opt.port);
    }
    logln("動画を選んでアップロードすると、顔にモザイクをかけてダウンロードできるようになります。");
    logln("ここに打てる言葉: jobs (変換の一覧) / stop (変換中のものを中止) / q (終了)");

    char line[512];
    while (!g_quit) {
        if (!fgets(line, sizeof line, stdin)) {   // 入力が無い (閉じている) ときは、そのまま動き続ける
            while (!g_quit) sleep(3600);
            break;
        }
        std::string c = trim(line);
        if (c == "q" || c == "quit" || c == "exit") break;
        if (c == "jobs" || c == "j") {
            std::lock_guard<std::mutex> lk(g_jobsMu);
            if (g_jobOrder.empty()) logln("  (まだありません)");
            for (auto &id : g_jobOrder) {
                auto &j = *g_jobs[id];
                logln("  %s  %-10s %5.1f%%  %s %s", j.id.c_str(), j.state.c_str(), j.percent, j.name.c_str(), j.message.c_str());
            }
        } else if (c == "stop") {
            g_cancelCurrent = true;
            logln("  変換中のものを中止します");
        } else if (!c.empty()) {
            logln("  jobs / stop / q のどれかを入力してください");
        }
    }
    g_quit = true;
    g_cancelCurrent = true;
    g_jobsCv.notify_all();
    close(s);
    logln("終了しました");
    return 0;
}

// ============================================================================
//  ファイルを直接変換する
// ============================================================================

static int convertCli(const std::string &in, std::string out) {
    if (!fileExists(in)) { logln("ファイルが見つかりません: %s", in.c_str()); return 1; }
    if (out.empty()) {
        out = dirName(in) + "/" + stem(in) + "_mosaic.mp4";
        if (access(dirName(in).c_str(), W_OK) != 0) {
            const char *h = getenv("HOME");
            out = std::string(h ? h : ".") + "/" + stem(in) + "_mosaic.mp4";
        }
    }
    logln("入力: %s", in.c_str());
    logln("出力: %s", out.c_str());
    logln("顔を探してモザイクをかけています… (中止は Ctrl+C か「中断」ボタン)");
    Progress prog;
    int lastStep = -1;
    prog.onProgress = [&](double pct, long long frames, long long faces, double fps) {
        int step = int(pct / 5);
        if (step != lastStep) {
            lastStep = step;
            logln("  %3.0f%%  %lld コマ  %.1f コマ/秒  顔 延べ %lld", pct, frames, fps, faces);
        }
    };
    long long frames = 0, faces = 0;
    auto t0 = std::chrono::steady_clock::now();
    std::string err = convertFile(in, out, prog, &frames, &faces);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!err.empty()) { logln("失敗しました: %s", err.c_str()); return 1; }
    logln("完了しました: %s (%.1f MB, %lld コマ, 顔 延べ %lld, %.0f 秒)", out.c_str(), fileSize(out) / 1048576.0, frames, faces, sec);
    return 0;
}

// ============================================================================
//  入口
// ============================================================================

static void usage() {
    logln("facemosaic %s — 動画に映っている顔をすべてモザイクにします", VERSION);
    logln("");
    logln("使い方:");
    logln("  facemosaic                       メニューを出す");
    logln("  facemosaic serve                 Web 画面 (http://127.0.0.1:8080) でアップロード → ダウンロード");
    logln("  facemosaic 入力.mp4 [出力.mp4]    ファイルを直接変換 (出力を省くと 入力名_mosaic.mp4)");
    logln("");
    logln("設定 (どの使い方にも付けられる):");
    logln("  -t 数   顔とみなす確からしさ 0〜100 (いま %d。下げると見逃しが減る)", g_opt.threshold);
    logln("  -s 数   顔を探す画像の長辺 px (いま %d。上げると遠くの小さな顔も見つかるが遅い)", g_opt.detSize);
    logln("  -b 数   モザイクの細かさ: 顔の幅を何マスにするか (いま %d。小さいほど粗い)", g_opt.blocks);
    logln("  -m 数   顔の枠を何 %% 広げるか (いま %d)", g_opt.margin);
    logln("  -k 数   顔を見失っても何コマ残すか (いま %d)", g_opt.hold);
    logln("  -e 数   何コマごとに顔を探すか (いま %d。2 にすると約 2 倍速)", g_opt.detectEvery);
    logln("  -q 数   画質 (CRF、いま %d。小さいほど高画質)", g_opt.crf);
    logln("  -p 名前 速さ (ultrafast / superfast / veryfast / faster / fast / medium。いま %s)", g_opt.preset.c_str());
    logln("  --port 数   Web 画面のポート (いま %d)", g_opt.port);
    logln("  --lan       同じ Wi-Fi の PC からも開けるようにする");
    logln("  --save 場所 Web 画面で変換したものを、端末のこの場所にも保存する (例 /sdcard/Download)");
}

static std::string ask(const char *prompt) {
    logln("%s", prompt);
    char line[4096];
    if (!fgets(line, sizeof line, stdin)) return "\x04";
    return trim(line);
}

static std::string unquote(std::string s) {
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'')))
        s = s.substr(1, s.size() - 2);
    return s;
}

static int menu() {
    logln("facemosaic %s — 動画の顔にモザイクをかけます", VERSION);
    while (true) {
        logln("");
        logln("  1  ブラウザでアップロードして変換する (Web 画面を開く)");
        logln("  2  端末の中のファイルを指定して変換する");
        logln("  h  設定の説明");
        logln("  q  終了");
        std::string c = ask("番号を入力してください (何も入れずに Enter なら 1):");
        if (c == "\x04" || c == "q") return 0;
        if (c.empty() || c == "1") return serve();
        if (c == "h") { usage(); continue; }
        if (c == "2") {
            std::string in = unquote(ask("動画ファイルの場所を入力してください (例 /sdcard/DCIM/Camera/PXL_20261201_123456789.mp4):"));
            if (in == "\x04") return 0;
            if (in.empty()) continue;
            std::string out = unquote(ask("保存先を入力してください (何も入れずに Enter なら 元の名前_mosaic.mp4):"));
            if (out == "\x04") out.clear();
            convertCli(in, out);
            continue;
        }
        logln("1 / 2 / h / q のどれかを入力してください");
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    av_log_set_level(AV_LOG_ERROR);

    std::vector<std::string> pos;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto num = [&](int &v) {
            if (i + 1 >= argc) { logln("%s の後に数が要ります", a.c_str()); exit(2); }
            v = atoi(argv[++i]);
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "-v" || a == "--version") { logln("facemosaic %s", VERSION); return 0; }
        else if (a == "-t") num(g_opt.threshold);
        else if (a == "-s") num(g_opt.detSize);
        else if (a == "-b") num(g_opt.blocks);
        else if (a == "-m") num(g_opt.margin);
        else if (a == "-k") num(g_opt.hold);
        else if (a == "-e") num(g_opt.detectEvery);
        else if (a == "-q") num(g_opt.crf);
        else if (a == "--port") num(g_opt.port);
        else if (a == "-p" && i + 1 < argc) g_opt.preset = argv[++i];
        else if (a == "--lan") g_opt.lan = true;
        else if (a == "--save" && i + 1 < argc) g_opt.saveDir = argv[++i];
        else if (!a.empty() && a[0] == '-') { logln("知らない指定です: %s (-h で説明)", a.c_str()); return 2; }
        else pos.push_back(a);
    }
    g_opt.threshold = std::max(0, std::min(100, g_opt.threshold));
    g_opt.detSize = std::max(160, std::min(2048, g_opt.detSize));
    g_opt.blocks = std::max(2, std::min(64, g_opt.blocks));
    g_opt.hold = std::max(1, g_opt.hold);
    g_opt.detectEvery = std::max(1, g_opt.detectEvery);

    if (pos.empty()) return menu();
    if (pos[0] == "serve") return serve();
    return convertCli(pos[0], pos.size() > 1 ? pos[1] : "");
}
