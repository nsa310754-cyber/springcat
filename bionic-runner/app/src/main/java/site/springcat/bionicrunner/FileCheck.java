package site.springcat.bionicrunner;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.TimeUnit;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * 個別検査。1 つのファイルを、アプリにあるいろいろな検知の仕組み (エンジン) で順に調べ、
 * エンジンごとに「検知あり (レベル 1〜5)」「安全」「検知不可」を出す (VirusTotal のような一覧)。
 *
 * すべて端末の中だけで行い、ファイルもハッシュ値も外へ送らない (API キーも使わない)。
 */
final class FileCheck {

    enum State { DETECTED, SAFE, UNKNOWN }

    /** 1 つのエンジンの結果 */
    static final class Result {
        final String engine;
        /** そのエンジンが何を見るか (一覧に小さく出す) */
        final String about;
        volatile State state;
        /** 検知ありのときのレベル (1〜5) */
        volatile int level;
        /** 検知名や、検知不可の理由 */
        volatile String detail = "";
        volatile boolean done;

        Result(String engine, String about) {
            this.engine = engine;
            this.about = about;
        }

        void detect(int lv, String why) {
            if (state != State.DETECTED || lv > level) level = Math.max(1, Math.min(5, lv));
            detail = detail.isEmpty() || state != State.DETECTED ? why : detail + "\n" + why;
            state = State.DETECTED;
        }

        void safe(String why) {
            state = State.SAFE;
            detail = why;
        }

        void unknown(String why) {
            state = State.UNKNOWN;
            detail = why;
        }
    }

    static String levelLabel(int lv) {
        switch (lv) {
            case 1: return "レベル 1 (ごく低い)";
            case 2: return "レベル 2 (低い)";
            case 3: return "レベル 3 (中)";
            case 4: return "レベル 4 (高い)";
            default: return "レベル 5 (とても高い)";
        }
    }

    static int levelColor(int lv) {
        switch (lv) {
            case 1: return 0xFFCA8A04;
            case 2: return 0xFFEA580C;
            case 3: return 0xFFDC2626;
            case 4: return 0xFFB91C1C;
            default: return 0xFF7F1D1D;
        }
    }

    /** まとめの判定。レベル 1〜5 の検知 / 安全 / 検知不可 の 7 段階 */
    static final class Summary {
        State state = State.UNKNOWN;
        int level;
        int detected, safe, unknown;

        String title() {
            if (state == State.DETECTED) return "検知あり " + levelLabel(level);
            if (state == State.SAFE) return "安全 (検知なし)";
            return "検知不可";
        }

        String line() {
            int checked = detected + safe;
            if (state == State.UNKNOWN) return "どのエンジンもこのファイルを調べられませんでした";
            return checked + " 個のエンジンのうち " + detected + " 個が検知"
                    + (unknown > 0 ? " (対象外・調べられない " + unknown + " 個)" : "");
        }

        int color() {
            if (state == State.DETECTED) return levelColor(level);
            return state == State.SAFE ? 0xFF166534 : 0xFF475569;
        }
    }

    static Summary summarize(List<Result> rs) {
        Summary s = new Summary();
        for (Result r : rs) {
            if (!r.done) continue;
            if (r.state == State.DETECTED) {
                s.detected++;
                s.level = Math.max(s.level, r.level);
            } else if (r.state == State.SAFE) {
                s.safe++;
            } else {
                s.unknown++;
            }
        }
        s.state = s.detected > 0 ? State.DETECTED : s.safe > 0 ? State.SAFE : State.UNKNOWN;
        return s;
    }

    // ------------------------------------------------------------------ 状態 (画面から読む)

    static volatile boolean running;
    static volatile boolean cancel;
    static volatile String fileName = "";
    static volatile String fileInfo = "";
    static volatile String sha256 = "";
    static final List<Result> results = new ArrayList<>();
    private static volatile Process engineProcess;

    static List<Result> results() {
        synchronized (results) {
            return new ArrayList<>(results);
        }
    }

    static void stop() {
        cancel = true;
        Process p = engineProcess;
        if (p != null) p.destroy();
    }

    /**
     * file を調べ始める (別のスレッド)。name は元のファイル名 (拡張子の偽装を見るのに使う)。
     * deleteAfter なら、調べ終わったら file を消す (取り込んだ写し)
     */
    static synchronized boolean start(Context c, File file, String name, boolean deleteAfter) {
        if (running) return false;
        running = true;
        cancel = false;
        fileName = name;
        sha256 = "";
        fileInfo = "";
        final Context app = c.getApplicationContext();
        List<Result> list = new ArrayList<>();
        list.add(new Result("ウイルスの定義 (ハッシュ値)", "ClamAV の定義のハッシュ値と照合"));
        list.add(new Result("ClamAV エンジン", "定義のすべて (約 360 万件) で中身を調べる"));
        list.add(new Result("危険な操作の記述", "プログラム・スクリプトに書かれた危険な操作"));
        list.add(new Result("YARA ルール", "追加した YARA ルール"));
        list.add(new Result("Windows プログラムの構造", "exe・dll の作り (中身を隠して読み込むなど)"));
        list.add(new Result("Android アプリの中身", "APK の中のプログラム・スクリプト"));
        list.add(new Result("Android アプリの権限", "APK が求める権限・署名 (リスクのスコア)"));
        list.add(new Result("圧縮ファイルの中身", "zip の中のファイル"));
        list.add(new Result("拡張子の偽装", "名前と中身の形が合っているか"));
        list.add(new Result("中身の偏り (暗号化・圧縮)", "プログラムの中身が隠されていないか"));
        synchronized (results) {
            results.clear();
            results.addAll(list);
        }
        new Thread(() -> {
            try {
                run(app, file, name, list);
            } finally {
                for (Result r : list) {
                    if (!r.done) {
                        if (r.state == null) r.unknown("中止しました");
                        r.done = true;
                    }
                }
                if (deleteAfter) file.delete();
                Summary s = summarize(list);
                if (!cancel) {
                    AvScanner.history(app, "個別検査: " + s.title(), name,
                            s.state == State.DETECTED ? firstDetection(list) : "");
                }
                running = false;
            }
        }, "file-check").start();
        return true;
    }

    private static String firstDetection(List<Result> list) {
        for (Result r : list) if (r.state == State.DETECTED) return r.engine + ": " + r.detail.split("\n")[0];
        return "";
    }

    // ------------------------------------------------------------------ 本体

    private static final long MAX_HASH = 200L * 1024 * 1024;
    private static final long MAX_TEXT = 64L * 1024 * 1024;

    private static void run(Context c, File f, String name, List<Result> rs) {
        long size = f.length();
        Kind kind = kind(f);
        fileInfo = Kind.label(kind) + " / " + sizeText(size);
        try {
            byte[][] h = size > 0 && size <= MAX_HASH ? AvDefs.hashes(f) : null;
            if (h != null) sha256 = AvDefs.hex(h[2]);
            // 1. ハッシュ値
            step(rs.get(0), r -> {
                if (!AvDefs.ready(c)) r.unknown("ウイルスの定義がありません (セキュリティ →「定義の更新」)");
                else if (h == null) r.unknown(size == 0 ? "空のファイルです" : "200MB より大きいので対象外");
                else {
                    String hit = AvDefs.lookup(c, h, size);
                    if (hit == null) r.safe("一致する定義なし");
                    else r.detect(virusLevel(hit), hit);
                }
            });
            // 2. ClamAV エンジン
            step(rs.get(1), r -> clamscan(c, f, r));
            boolean exe = AvScanner.executableLike(f) || kind == Kind.SCRIPT;
            // 3. 危険な操作の記述
            step(rs.get(2), r -> {
                if (!exe) r.unknown("プログラム・スクリプトではないので対象外");
                else if (size > MAX_TEXT) r.unknown("64MB より大きいので対象外");
                else {
                    ExeScanner.Report rep = ExeScanner.scan(f);
                    reportTo(rep, r);
                }
            });
            // 4. YARA
            step(rs.get(3), r -> {
                File[] rules = Yara.rules(c);
                if (!Yara.available(c)) r.unknown("YARA がこの端末用に入っていません");
                else if (rules.length == 0) r.unknown("ルールが追加されていません");
                else {
                    int hits = 0;
                    for (File rule : rules) {
                        if (cancel) return;
                        try {
                            for (Yara.Match m : Yara.scan(c, rule, f)) {
                                r.detect(4, m.rule + " (" + rule.getName() + ")");
                                hits++;
                            }
                        } catch (IOException ignored) {
                            // そのルールでは調べられなかった
                        }
                    }
                    if (hits == 0) r.safe(rules.length + " 個のルールに一致なし");
                }
            });
            // 5. Windows プログラムの構造
            step(rs.get(4), r -> {
                if (kind != Kind.PE) r.unknown("Windows のプログラムではないので対象外");
                else {
                    ExeScanner.PeReport pe = ExeScanner.scanPe(f);
                    StringBuilder why = new StringBuilder(pe.summary());
                    for (ExeScanner.PeFinding x : pe.findings) why.append("\n").append(x.title).append(" (").append(x.points).append(" 点)");
                    if (pe.level == ExeScanner.PeLevel.DANGER) r.detect(4, why.toString());
                    else if (pe.level == ExeScanner.PeLevel.CAUTION) r.detect(2, why.toString());
                    else if (pe.error != null) r.unknown(pe.summary());
                    else r.safe(why.toString());
                }
            });
            // 6・7. APK
            ApkCheck.Info info = kind == Kind.APK ? ApkCheck.inspect(c, f) : null;
            step(rs.get(5), r -> {
                if (kind != Kind.APK) r.unknown("Android アプリ (APK) ではないので対象外");
                else {
                    File work = new File(c.getCacheDir(), "file-check-apk");
                    try {
                        ExeScanner.Report rep = ApkCheck.scan(c, f, work);
                        // ハッシュ値の照合は 1 番のエンジンと同じなので数えない
                        rep.findings.removeIf(x -> x.title.startsWith("ウイルスの定義"));
                        reportTo(rep, r);
                    } finally {
                        deleteTree(work);
                    }
                }
            });
            step(rs.get(6), r -> {
                if (info == null) r.unknown("Android アプリ (APK) ではないので対象外");
                else {
                    ApkCheck.Score s = ApkCheck.score(info, null, false);
                    String why = "スコア " + s.points + " / 100 " + s.level()
                            + (s.reasons.isEmpty() ? "" : "\n" + String.join("\n", s.reasons));
                    if (s.points >= 90) r.detect(4, why);
                    else if (s.points >= 70) r.detect(3, why);
                    else if (s.points >= 40) r.detect(2, why);
                    else if (s.points >= 15) r.detect(1, why);
                    else r.safe(why);
                }
            });
            // 8. zip の中身
            step(rs.get(7), r -> {
                if (kind != Kind.ZIP) r.unknown(kind == Kind.APK ? "APK は「Android アプリの中身」で調べます" : "zip ではないので対象外");
                else zipContents(c, f, r);
            });
            // 9. 拡張子の偽装
            step(rs.get(8), r -> disguise(name, kind, r));
            // 10. 中身の偏り
            step(rs.get(9), r -> {
                if (kind != Kind.ELF && kind != Kind.PE) r.unknown("ELF・Windows のプログラムだけが対象");
                else {
                    double e = entropy(f);
                    String v = String.format(Locale.ROOT, "%.2f / 8", e);
                    if (e >= 7.5) r.detect(2, "中身がほぼ乱数のよう (" + v + ")。圧縮・暗号化で中身を隠している可能性があります");
                    else r.safe("ふつう (" + v + ")");
                }
            });
        } catch (IOException e) {
            for (Result r : rs) if (!r.done) {
                r.unknown("読めませんでした: " + e.getMessage());
                r.done = true;
            }
        }
    }

    private interface Step {
        void run(Result r) throws IOException;
    }

    private static void step(Result r, Step s) {
        if (cancel) return;
        try {
            s.run(r);
        } catch (IOException | RuntimeException e) {
            r.unknown("調べられませんでした: " + (e.getMessage() == null ? e.toString() : e.getMessage()));
        }
        if (r.state == null) r.unknown(cancel ? "中止しました" : "結果がありません");
        r.done = true;
    }

    /** 定義の名前からレベルを決める (テスト用の文字列は 1、望ましくないアプリは 2、推測は 3、ほかは 5) */
    static int virusLevel(String name) {
        String n = name.toLowerCase(Locale.ROOT);
        if (n.contains("eicar")) return 1;
        if (n.startsWith("pua.") || n.contains(".pua.")) return 2;
        if (n.startsWith("heuristics.")) return 3;
        return 5;
    }

    /** ExeScanner の結果を 1 つのエンジンの結果にする */
    private static void reportTo(ExeScanner.Report rep, Result r) {
        int n = 0;
        for (ExeScanner.Finding x : rep.findings) {
            if (x.title.contains("EICAR")) {
                r.detect(1, x.title + " (動作確認用の無害な文字列)");
            } else {
                n++;
                r.detect(n >= 2 ? 4 : 3, x.title);
            }
        }
        if (r.state != State.DETECTED) r.safe(rep.truncated ? "危険な記述なし (大きいので一部だけ調べました)" : "危険な記述なし");
    }

    private static void clamscan(Context c, File f, Result r) {
        if (!AvEngine.available(c)) {
            r.unknown("この端末ではエンジンが使えません (64bit の ARM だけ)");
            return;
        }
        if (!AvDefs.ready(c)) {
            r.unknown("ウイルスの定義がありません");
            return;
        }
        try {
            Process p = AvEngine.start(c, f.getAbsolutePath());
            engineProcess = p;
            Yara.drain(p.getErrorStream());
            String found = null;
            int lines = 0;
            try (BufferedReader in = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = in.readLine()) != null) {
                    lines++;
                    int colon = line.lastIndexOf(": ");
                    if (colon >= 0 && line.endsWith(" FOUND")) found = line.substring(colon + 2, line.length() - 6);
                }
            }
            if (!p.waitFor(10, TimeUnit.MINUTES)) {
                p.destroy();
                r.unknown("時間内に終わりませんでした");
                return;
            }
            int code = p.exitValue();
            if (cancel) return;
            if (found != null) r.detect(virusLevel(found), found);
            else if (code == 0) r.safe("検知なし");
            else if (code > 128) r.unknown("メモリが足りずに止められました (約 1GB 使います)");
            else r.unknown("エンジンが終了コード " + code + " で終わりました");
        } catch (IOException e) {
            r.unknown("エンジンを動かせませんでした: " + e.getMessage());
        } catch (InterruptedException e) {
            r.unknown("中断");
        } finally {
            engineProcess = null;
        }
    }

    // ------------------------------------------------------------------ zip の中身

    private static final long ZIP_ENTRY_MAX = 32L * 1024 * 1024, ZIP_TOTAL_MAX = 256L * 1024 * 1024;
    private static final int ZIP_COUNT_MAX = 300;

    private static void zipContents(Context c, File f, Result r) throws IOException {
        File work = new File(c.getCacheDir(), "file-check-zip");
        deleteTree(work);
        work.mkdirs();
        int checked = 0, skipped = 0, encrypted = 0;
        long total = 0;
        boolean defs = AvDefs.ready(c);
        try (ZipFile z = new ZipFile(f)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements() && !cancel) {
                ZipEntry e = es.nextElement();
                if (e.isDirectory()) continue;
                String en = e.getName();
                long sz = e.getSize();
                if (checked >= ZIP_COUNT_MAX || sz > ZIP_ENTRY_MAX || total + Math.max(0, sz) > ZIP_TOTAL_MAX) {
                    skipped++;
                    continue;
                }
                String base = en.substring(en.lastIndexOf('/') + 1);
                File out = new File(work, checked + "-" + base.replaceAll("[^A-Za-z0-9._-]", "_"));
                long wrote;
                try {
                    wrote = copyLimited(z.getInputStream(e), out, ZIP_ENTRY_MAX);
                } catch (IOException ex) {
                    // 暗号化された zip (パスワード付き) は中身を読めない
                    encrypted++;
                    out.delete();
                    continue;
                }
                if (wrote < 0) {
                    skipped++;
                    out.delete();
                    continue;
                }
                total += wrote;
                checked++;
                if (defs && wrote > 0) {
                    String hit = AvDefs.lookup(c, AvDefs.hashes(out), wrote);
                    if (hit != null) r.detect(virusLevel(hit), en + ": " + hit);
                }
                if (AvScanner.executableLike(out) && wrote <= MAX_TEXT) {
                    for (ExeScanner.Finding x : ExeScanner.scan(out).findings) {
                        r.detect(x.title.contains("EICAR") ? 1 : 3, en + ": " + x.title);
                    }
                }
                Kind k = kind(out);
                Result d = new Result("", "");
                disguise(base, k, d);
                if (d.state == State.DETECTED) r.detect(d.level, en + ": " + d.detail);
                out.delete();
            }
        } finally {
            deleteTree(work);
        }
        if (r.state == State.DETECTED) return;
        if (checked == 0) {
            r.unknown(encrypted > 0 ? "パスワード付きで中身を読めません" : "調べられるファイルがありません");
            return;
        }
        r.safe(checked + " 個のファイルに検知なし"
                + (skipped + encrypted > 0 ? " (" + (skipped + encrypted) + " 個は大きい・読めないため省きました)" : "")
                + (defs ? "" : "。定義が無いのでハッシュ値の照合はしていません"));
    }

    // ------------------------------------------------------------------ 形の判定

    enum Kind {
        ELF, PE, APK, ZIP, SCRIPT, PDF, IMAGE, MEDIA, OTHER;

        static String label(Kind k) {
            switch (k) {
                case ELF: return "Linux・Android のプログラム (ELF)";
                case PE: return "Windows のプログラム (exe・dll)";
                case APK: return "Android アプリ (APK)";
                case ZIP: return "zip 圧縮ファイル";
                case SCRIPT: return "スクリプト";
                case PDF: return "PDF";
                case IMAGE: return "画像";
                case MEDIA: return "音声・動画";
                default: return "そのほかのファイル";
            }
        }
    }

    static Kind kind(File f) {
        byte[] h = new byte[12];
        int n;
        try (InputStream in = new FileInputStream(f)) {
            n = AvDefs.readFully(in, h);
        } catch (IOException e) {
            return Kind.OTHER;
        }
        if (n >= 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') return Kind.ELF;
        if (n >= 2 && h[0] == 'M' && h[1] == 'Z') return Kind.PE;
        if (n >= 4 && h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4) return Archive.isApk(f) ? Kind.APK : Kind.ZIP;
        if (n >= 2 && h[0] == '#' && h[1] == '!') return Kind.SCRIPT;
        if (n >= 4 && h[0] == '%' && h[1] == 'P' && h[2] == 'D' && h[3] == 'F') return Kind.PDF;
        if (n >= 4 && (h[0] & 0xff) == 0x89 && h[1] == 'P' && h[2] == 'N' && h[3] == 'G') return Kind.IMAGE;
        if (n >= 3 && (h[0] & 0xff) == 0xFF && (h[1] & 0xff) == 0xD8 && (h[2] & 0xff) == 0xFF) return Kind.IMAGE;
        if (n >= 4 && h[0] == 'G' && h[1] == 'I' && h[2] == 'F' && h[3] == '8') return Kind.IMAGE;
        if (n >= 12 && h[0] == 'R' && h[1] == 'I' && h[2] == 'F' && h[3] == 'F' && h[8] == 'W' && h[9] == 'E' && h[10] == 'B') return Kind.IMAGE;
        if (n >= 8 && h[4] == 'f' && h[5] == 't' && h[6] == 'y' && h[7] == 'p') return Kind.MEDIA;
        if (n >= 3 && h[0] == 'I' && h[1] == 'D' && h[2] == '3') return Kind.MEDIA;
        String nm = f.getName().toLowerCase(Locale.ROOT);
        if (nm.matches(".*\\.(sh|bash|py|pl|rb|lua|js|php|bat|cmd|ps1|vbs|vbe|wsf|hta|jse)$")) return Kind.SCRIPT;
        return Kind.OTHER;
    }

    /** 見た目は文書・画像なのに中身はプログラム、などの偽装 */
    static void disguise(String name, Kind kind, Result r) {
        String n = name.toLowerCase(Locale.ROOT);
        // 右から左に書く文字 (U+202E) で「gpj.exe」を「exe.jpg」のように見せる手口
        if (name.indexOf('‮') >= 0 || name.indexOf('‭') >= 0) {
            r.detect(4, "名前に文字の向きを変える見えない文字が入っています (拡張子を偽る手口)");
        }
        String ext = n.contains(".") ? n.substring(n.lastIndexOf('.') + 1) : "";
        boolean looksDoc = ext.matches("jpg|jpeg|png|gif|webp|bmp|heic|pdf|txt|doc|docx|xls|xlsx|ppt|pptx|mp3|mp4|m4a|wav|mov|avi|mkv|csv|html?");
        boolean program = kind == Kind.ELF || kind == Kind.PE || kind == Kind.APK;
        if (looksDoc && program) {
            r.detect(3, "名前は「." + ext + "」なのに、中身は " + Kind.label(kind) + " です");
        }
        // 「写真.jpg.exe」「請求書.pdf .apk」のような二重の拡張子
        if (n.matches(".*\\.(jpg|jpeg|png|gif|pdf|txt|doc|docx|xls|xlsx|mp3|mp4)[ ._]*\\.(exe|scr|com|bat|cmd|pif|vbs|js|apk|jar|ps1|hta|lnk)$")) {
            r.detect(3, "拡張子が二重になっています (文書・画像に見せかけたプログラムによくある名前)");
        }
        if (n.matches(".*\\.(scr|pif)$") && kind == Kind.PE) {
            r.detect(2, "「." + ext + "」は古い形の Windows のプログラムで、悪用が多い形です");
        }
        if (r.state != State.DETECTED) r.safe("名前と中身の形は合っています (" + Kind.label(kind) + ")");
    }

    /** ファイル全体 (最大 64MB) のバイトの散らばり (シャノンのエントロピー。0〜8) */
    static double entropy(File f) throws IOException {
        long[] count = new long[256];
        long total = 0;
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[65536];
            int r;
            while ((r = in.read(buf)) > 0 && total < MAX_TEXT && !cancel) {
                for (int i = 0; i < r; i++) count[buf[i] & 0xff]++;
                total += r;
            }
        }
        if (total == 0) return 0;
        double e = 0;
        for (long k : count) {
            if (k == 0) continue;
            double p = (double) k / total;
            e -= p * Math.log(p) / Math.log(2);
        }
        return e;
    }

    // ------------------------------------------------------------------ 道具

    static String sizeText(long b) {
        if (b < 1024) return b + " B";
        if (b < 1024 * 1024) return String.format(Locale.ROOT, "%.1f KB", b / 1024.0);
        return String.format(Locale.ROOT, "%.1f MB", b / 1048576.0);
    }

    private static long copyLimited(InputStream in, File out, long limit) throws IOException {
        long n = 0;
        try (InputStream src = in; OutputStream os = new FileOutputStream(out)) {
            byte[] buf = new byte[65536];
            int r;
            while ((r = src.read(buf)) > 0) {
                n += r;
                if (n > limit) return -1;
                os.write(buf, 0, r);
            }
        }
        return n;
    }

    /** 作業用のフォルダを消す (リンクはたどらない) */
    static void deleteTree(File d) {
        if (Archive.isSymlink(d)) {
            d.delete();
            return;
        }
        File[] kids = d.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        d.delete();
    }

    private FileCheck() {
    }
}
