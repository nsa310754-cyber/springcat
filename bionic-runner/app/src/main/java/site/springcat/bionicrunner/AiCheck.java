package site.springcat.bionicrunner;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TreeSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * 「AI に作らせる」で AI から受け取ったファイルを、開く前に確かめる。
 * 形式 (APK・ELF・exe・ソース・文)、CPU、ページの大きさ、要る DLL、APK の部品などを見て、
 * 頼んだものと違う・この端末で動かない点を problems に入れる (AI に直してもらう文にもなる)。
 *
 * {@link #inspect} は Android に頼らないので、PC の Java でも確かめられる。APK の中の設定 (minSdk・パッケージ名) は
 * {@link #apkManifest} で、Android の PackageManager を使って読む。
 */
final class AiCheck {

    enum Type { APK, ZIP, ELF, EXE, SCRIPT, HTML, C_SOURCE, TEXT, UNKNOWN, FAPP, DOS, ASM_SOURCE, MACHO }

    /** ソースとして (文字列に) 読み込む大きさの上限。これより大きい C のソースは、ファイルのまま使う */
    static final int MAX_TEXT = 4 * 1024 * 1024;
    /** 大きな C のソースとして受け付ける上限 (データを配列で書いたものなど) */
    static final long MAX_BIG_SOURCE = 512L * 1024 * 1024;

    static final class Result {
        Type type = Type.UNKNOWN;
        /** 動かすときの種類 (APK・Belf・Gelf・EXE)。動かせる形でなければ null */
        AiMake.Kind kind;
        /** 見つかったものの説明 */
        String what = "";
        /** 頼んだものと違う・動かない・入らない点 (AI に直してもらうときに、そのまま伝える) */
        final List<String> problems = new ArrayList<>();
        /** 知らせるだけのこと */
        final List<String> notes = new ArrayList<>();
        long size;
        String sha256 = "";
        /** APK の中の部品の CPU (lib/○○/) */
        final Set<String> apkAbis = new TreeSet<>();
        /** APK のパッケージ名 ({@link #apkManifest} で読む) */
        String apkPackage;
        /** HTML・C のソースのとき、その中身 (端末の上で作るため) */
        String text;
        /** 大きな C のソース (MAX_TEXT より大きい) のときは、中身を読み込まずにファイルのまま使う (text は null) */
        File sourceFile;
        /** 「ソースコードの復元」(radare2 の pdc) で作った、C に近い形の読み物 (そのままではコンパイルできない) */
        boolean decompiled;

        boolean ok() {
            return problems.isEmpty();
        }

        /** 端末の上で作れるソースか */
        boolean source() {
            return type == Type.HTML || type == Type.C_SOURCE || type == Type.ASM_SOURCE;
        }

        /** 確認の画面に出す文 */
        String report() {
            StringBuilder sb = new StringBuilder("受け取ったもの: ").append(what);
            sb.append("\n大きさ: ").append(size < 1024 ? size + " バイト" : size < 1024 * 1024 ? size / 1024 + " KB"
                    : String.format(Locale.ROOT, "%.1f MB", size / 1048576.0));
            if (!problems.isEmpty()) {
                sb.append("\n\n⚠ 気になるところ:");
                for (String p : problems) sb.append("\n・").append(p);
            }
            if (!notes.isEmpty()) {
                sb.append("\n\nメモ:");
                for (String n : notes) sb.append("\n・").append(n);
            }
            sb.append("\n\nSHA-256: ").append(sha256);
            return sb.toString();
        }

        /** AI に直してもらうときに伝える文 */
        String problemText() {
            StringBuilder sb = new StringBuilder("受け取ったファイル: ").append(what);
            for (String p : problems) sb.append("\n- ").append(p);
            return sb.toString();
        }
    }

    private AiCheck() {
    }

    /**
     * f を調べる。expected は頼んだ種類 (分からなければ null)、abis は端末の CPU (Build.SUPPORTED_ABIS)、
     * pageSize は端末のメモリのページの大きさ、root は root のシェルを使えるか
     */
    static Result inspect(File f, AiMake.Kind expected, String[] abis, long pageSize, boolean root) throws IOException {
        Result r = new Result();
        r.size = f.length();
        r.sha256 = sha256(f);
        if (r.size == 0) {
            r.what = "空のファイル";
            r.problems.add("中身が空のファイルでした");
            return r;
        }
        byte[] h = head(f, 4096);
        if (h.length >= 4 && h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4) {
            zip(f, r, abis);
        } else if (h.length >= 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') {
            elf(f, r, abis, pageSize, root);
        } else if (MachORun.looksLike(f)) {
            macho(f, r);
        } else if (h.length >= 2 && (h[0] == 'M' && h[1] == 'Z' || h[0] == 'Z' && h[1] == 'M') && ExtraRunners.isDosExe(f)) {
            r.type = Type.DOS;
            r.kind = AiMake.Kind.DOS;
            r.what = "MS-DOS のプログラム (16bit の .exe)";
            r.notes.add("頼んだ .com ではなく .exe の形でしたが、DOSBox で同じように動きます");
        } else if (h.length >= 2 && h[0] == 'M' && h[1] == 'Z') {
            pe(f, r);
        } else if (h.length >= 2 && h[0] == '#' && h[1] == '!') {
            String line = new String(h, StandardCharsets.UTF_8);
            int nl = line.indexOf('\n');
            r.type = Type.SCRIPT;
            r.what = "スクリプト (" + (nl > 0 ? line.substring(0, nl) : line).trim() + ")";
        } else if (expected == AiMake.Kind.DOS && !looksText(h)) {
            // .com には見出しが無い (機械語がそのまま並ぶ) ので、頼んだのが MS-DOS のときだけ、大きさで確かめる
            r.type = Type.DOS;
            r.kind = AiMake.Kind.DOS;
            r.what = "MS-DOS のプログラム (.com・" + r.size + " バイト)";
            if (r.size > AiMake.MAX_COM) {
                r.problems.add(".com が " + r.size + " バイトでした。.com は " + AiMake.MAX_COM + " バイトまでです (小さくするか、.exe の形にしてほしい)");
            }
        } else if (looksText(h)) {
            text(f, r);
        } else {
            r.what = "形式の分からないファイル";
            r.problems.add("APK・実行ファイルとして読めない形式でした");
        }
        compare(r, expected);
        return r;
    }

    // ------------------------------------------------------------------ 頼んだものと比べる

    private static void compare(Result r, AiMake.Kind expected) {
        if (r.decompiled) {
            boolean c = expected == null || AiMake.cSource(expected) || expected == AiMake.Kind.MACHO;
            r.problems.add("これは Bionic Runner の「ソースコードの復元」で作った「C に近い形の読み物」(radare2 の pdc) で、元のソースでは"
                    + "ありません (関数の名前は fcn.番地、変数はレジスタの名前、#include も型も無いので、そのままではコンパイルできません)");
            r.problems.add("添付したこのファイルを読んで、同じ動きをするプログラムを、" + (c ? "コンパイルできる C のソース main.c 1 つ"
                    : "頼んだ形") + " に書き直してほしい。fcn.番地・sym.… は働きの分かる名前に、レジスタの名前 (x0・rax など) は"
                    + "変数に、番地への飛び先 (goto loc_…) は if・for・while に直し、要る #include を書く。"
                    + "ファイルの中の [文字列] (同じ場所の「名前.情報.txt」) も手がかりにする。大きすぎて全部を読めないときは、"
                    + "main (sym.main・entry0) から呼ばれる関数を中心に書き直し、分からないところはそのことをコメントに書く");
            return;
        }
        if (expected == null) {
            if (r.type == Type.TEXT) r.problems.add("APK・実行ファイルではなく、文 (テキスト) でした");
            if (r.source()) r.problems.add("できあがったファイルではなく、ソースでした");
            return;
        }
        // Self・HTML・拡張 HTML は、ソース (ページ) をもらって、この端末の上で作る (そのまま動かす) もの
        if ((expected == AiMake.Kind.SELF || expected == AiMake.Kind.SELF32) && r.type == Type.C_SOURCE) {
            r.kind = expected;
            r.notes.add("この端末の上で " + expected.label + " にビルドしてから開きます");
            return;
        }
        if ((expected == AiMake.Kind.HTML || expected == AiMake.Kind.BHTML) && r.type == Type.HTML) {
            r.kind = expected;
            r.notes.add("ゲームモードで開きます (~/ai/名前/ に ." + expected.ext + " として置きます)");
            return;
        }
        if (expected.sourceOnly() && r.type == Type.ELF && r.kind == expected) return; // 端末の外で Self を作れた
        if (expected.sourceOnly()) {
            boolean html = expected == AiMake.Kind.HTML || expected == AiMake.Kind.BHTML;
            r.problems.add("頼んだのは " + expected.label + " なので、" + (html ? "HTML のファイル 1 つ" : "C のソース main.c 1 つ")
                    + " がほしかったのですが、" + r.what + " が来ました");
            return;
        }
        if (r.source()) {
            r.problems.add("頼んだのは " + expected.label + " ですが、ビルドしたファイルではなくソース ("
                    + (r.type == Type.HTML ? "HTML" : r.type == Type.ASM_SOURCE ? "アセンブリ" : "C") + ") が来ました。ビルドして、できたファイルを渡してほしい");
            return;
        }
        if (r.type == Type.TEXT) {
            r.problems.add("頼んだのは " + expected.label + " ですが、文 (テキスト) が来ました。ビルドして、できたファイルを渡してほしい");
            return;
        }
        if (r.type == Type.FAPP) {
            if (expected != AiMake.Kind.FAPP && expected != AiMake.Kind.SWIFT) {
                r.problems.add("頼んだのは " + expected.label + " ですが、" + r.what + " が来ました");
            } else if (expected == AiMake.Kind.SWIFT && r.kind == AiMake.Kind.FAPP) {
                r.problems.add("頼んだのは Swift の FApp ですが、HTML の FApp (Contents/MacOS に実行ファイルが無い) が来ました");
            }
            return;
        }
        if (r.type == Type.ZIP) {
            if (expected == AiMake.Kind.APK || expected == AiMake.Kind.FAPP || expected == AiMake.Kind.SWIFT) {
                r.problems.add("頼んだのは APK ですが、APK ではない zip (中に AndroidManifest.xml が無い) が来ました");
            } else {
                r.notes.add("zip (圧縮ファイル) でした。開くと、中の実行ファイルを取り出して登録します");
            }
            return;
        }
        if (r.type == Type.SCRIPT) {
            r.problems.add("頼んだのは " + expected.label + " ですが、" + r.what + " が来ました。ビルドしたファイルを渡してほしい");
            return;
        }
        if (r.kind == null || r.kind == expected) return;
        if (expected == AiMake.Kind.BELF && r.kind == AiMake.Kind.GELF) {
            r.notes.add("Android 用 (Belf) ではなく glibc 用 (Gelf) でした。同梱の glibc で動きます");
        } else if (expected == AiMake.Kind.GELF && r.kind == AiMake.Kind.BELF) {
            r.notes.add("glibc 用 (Gelf) ではなく、Android でそのまま動く形でした");
        } else {
            r.problems.add("頼んだのは " + expected.label + " ですが、" + r.what + " が来ました");
        }
    }

    // ------------------------------------------------------------------ zip・APK

    private static void zip(File f, Result r, String[] abis) {
        boolean manifest = false, v1 = false, dex = false;
        int count = 0;
        try (ZipFile z = new ZipFile(f)) {
            Enumeration<? extends ZipEntry> en = z.entries();
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                String n = e.getName();
                count++;
                if (n.equals("AndroidManifest.xml")) manifest = true;
                else if (n.matches("classes\\d*\\.dex")) dex = true;
                else if (AiApk.isSignatureFile(n) && !n.toUpperCase(Locale.ROOT).endsWith("MANIFEST.MF")) v1 = true;
                if (n.startsWith("lib/") && n.endsWith(".so")) {
                    String[] parts = n.split("/");
                    if (parts.length >= 3) r.apkAbis.add(parts[1]);
                }
            }
        } catch (IOException e) {
            r.type = Type.ZIP;
            r.what = "壊れた zip";
            r.problems.add("zip (APK) として読めませんでした (" + e.getMessage() + ")。ファイルが途中で切れていないか確かめて、作り直してほしい");
            return;
        }
        if (!manifest && FApp.isFApp(f)) {
            r.type = Type.FAPP;
            try {
                FApp.Info i = FApp.read(f);
                r.kind = i.executable != null ? AiMake.Kind.SWIFT : AiMake.Kind.FAPP;
                r.what = "FApp「" + i.name + "」(" + (i.executable != null ? "実行ファイル: " + i.executable : "HTML") + ")";
                if (i.executable != null) {
                    File tmp = File.createTempFile("fappexe", null);
                    try (ZipFile z = new ZipFile(f);
                         java.io.InputStream in = z.getInputStream(z.getEntry(FApp.MACOS + i.executable))) {
                        java.nio.file.Files.copy(in, tmp.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                        ElfInfo ei = ElfInfo.read(tmp);
                        if (!ei.isElf()) {
                            r.problems.add("Contents/MacOS/" + i.executable + " が ELF ではありません (Android 用の " + abis[0] + " の ELF にしてほしい)");
                        } else if (!ei.cpuMatches(abis)) {
                            r.problems.add("Contents/MacOS/" + i.executable + " の CPU (" + ei.machineName() + ") が、この端末 ("
                                    + abis[0] + ") に合いません");
                        } else if (ei.kind == ElfInfo.Kind.FOREIGN_LIBC) {
                            r.problems.add("Contents/MacOS/" + i.executable + " が Android 用ではなく、Linux (glibc など) 用です。"
                                    + "Swift SDK for Android でビルドしてほしい (インタープリタが /system/bin/linker64 のもの)");
                        } else if (ei.kind == ElfInfo.Kind.STATIC) {
                            r.notes.add("実行ファイルが静的リンクでした。root の無い端末では動かないことがあります");
                        }
                    } finally {
                        tmp.delete();
                    }
                }
            } catch (IOException e) {
                r.kind = AiMake.Kind.FAPP;
                r.what = "FApp (読めない)";
                r.problems.add("FApp として読めませんでした: " + e.getMessage());
            }
            return;
        }
        if (!manifest) {
            r.type = Type.ZIP;
            r.what = "zip (圧縮ファイル・" + count + " 個のファイル)";
            return;
        }
        r.type = Type.APK;
        r.kind = AiMake.Kind.APK;
        r.what = "Android アプリ (APK" + (r.apkAbis.isEmpty() ? "" : "・" + String.join(" / ", r.apkAbis)) + ")";
        if (!r.apkAbis.isEmpty()) {
            boolean fits = false;
            for (String a : abis) if (r.apkAbis.contains(a)) fits = true;
            if (!fits) {
                r.problems.add("この端末の CPU (" + abis[0] + ") 用の部品 (lib/" + abis[0] + "/ の .so) が入っていません (入っているのは "
                        + String.join(" / ", r.apkAbis) + ")");
            }
        }
        if (!dex) r.notes.add("classes.dex がありません (プログラムの本体が無いと、開いてもすぐ止まります)");
        boolean v2 = AiApk.hasSigningBlock(f);
        if (!v2 && !v1) r.notes.add("署名がありませんでした。この端末の鍵で署名して入れます");
        else r.notes.add("この端末の鍵で署名し直して入れます (作り直しても、上書きで更新できるように)");
    }

    /** APK の中の設定を Android に読ませて確かめる (minSdk・targetSdk・パッケージ名・同じ名前のアプリ) */
    static void apkManifest(Context c, File apk, Result r, String expectedPackage) {
        PackageManager pm = c.getPackageManager();
        PackageInfo pi;
        try {
            pi = pm.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
        } catch (RuntimeException e) {
            pi = null;
        }
        if (pi == null || pi.applicationInfo == null) {
            r.problems.add("APK の中の設定 (AndroidManifest.xml) を Android が読めませんでした。作りが正しいか確かめて、作り直してほしい");
            return;
        }
        r.apkPackage = pi.packageName;
        ApplicationInfo ai = pi.applicationInfo;
        int sdk = Build.VERSION.SDK_INT;
        if (ai.minSdkVersion > sdk) {
            r.problems.add("この端末 (Android " + Build.VERSION.RELEASE + "・API " + sdk + ") より新しい Android 用でした (minSdkVersion "
                    + ai.minSdkVersion + ")。minSdkVersion を 24 にして作り直してほしい");
        }
        int lowest = sdk >= 35 ? 24 : sdk >= 34 ? 23 : 0;
        if (ai.targetSdkVersion < lowest) {
            r.problems.add("targetSdkVersion が " + ai.targetSdkVersion + " で古すぎて、この Android には入れられません。34 以上にして作り直してほしい");
        }
        if (pi.packageName.equals(c.getPackageName())) {
            r.problems.add("パッケージ名が Bionic Runner 自身と同じでした (" + pi.packageName + ")。指示のパッケージ名にして作り直してほしい");
            return;
        }
        if (expectedPackage != null && !expectedPackage.equals(pi.packageName)) {
            r.notes.add("パッケージ名が指示と違います (" + pi.packageName + "。指示は " + expectedPackage + ")");
        }
        try {
            PackageInfo installed = pm.getPackageInfo(pi.packageName, 0);
            CharSequence label = installed.applicationInfo == null ? null : installed.applicationInfo.loadLabel(pm);
            String name = label == null ? pi.packageName : label.toString();
            boolean ours = pi.packageName.equals(expectedPackage) || pi.packageName.startsWith("site.springcat.aiapp.");
            if (ours) {
                r.notes.add("前に入れた「" + name + "」を更新します (アプリのデータは残ります)");
            } else {
                r.problems.add("同じパッケージ名 (" + pi.packageName + ") のアプリ「" + name + "」がもう入っていて、入れると置き換わってしまいます。"
                        + "パッケージ名を " + (expectedPackage != null ? expectedPackage : "ほかと重ならない名前") + " にして作り直してほしい");
            }
        } catch (PackageManager.NameNotFoundException | RuntimeException ignored) {
            // まだ入っていない
        }
    }

    // ------------------------------------------------------------------ ELF

    private static void elf(File f, Result r, String[] abis, long pageSize, boolean root) throws IOException {
        r.type = Type.ELF;
        ElfInfo e = ElfInfo.read(f);
        String cpu = e.machineName();
        // Bionic Runner 独自の CPU (splibic・SPR32)。同梱の sprvm・sprvm32 で動かす
        if (e.isSpr64()) {
            r.kind = AiMake.Kind.SELF;
            r.what = "splibic (Bionic Runner 独自の CPU) の実行ファイル (.Self)";
            return;
        }
        if (e.isSpr32()) {
            r.kind = AiMake.Kind.SELF32;
            r.what = "SPR32 (Bionic Runner 独自の CPU、32bit) の実行ファイル (.Self32)";
            if (!AiMake.can32()) r.problems.add("この端末は 32bit のプログラムを動かせないので、SPR32 は動きません。splibic (Self) で作り直してほしい");
            return;
        }
        String abi = e.abi();
        boolean nativeCpu = abi != null && contains(abis, abi);
        String primary = abis.length > 0 ? abis[0] : "";
        switch (e.kind) {
            case SHARED_OBJECT:
                r.what = "共有ライブラリ (.so・" + cpu + ")";
                r.problems.add("実行ファイルではなく、共有ライブラリ (.so) でした。main のある実行ファイルとして作り直してほしい");
                return;
            case BIONIC_DYNAMIC:
                r.kind = AiMake.Kind.BELF;
                r.what = "Android 用の実行ファイル (" + cpu + ")";
                if (!nativeCpu) r.problems.add("この端末の CPU (" + primary + ") とは違う CPU (" + cpu + ") の Android 用でした。" + archHint(primary));
                break;
            case STATIC:
                r.kind = AiMake.Kind.BELF;
                r.what = "Linux の実行ファイル (" + cpu + "・静的リンク)";
                if (nativeCpu && !root) {
                    r.problems.add("静的リンクの実行ファイルは、root の無い端末では動かせません (Android の決まり)。"
                            + "Android NDK で作る (bionic に動的リンク) か、glibc に動的リンクして (Gelf) 作り直してほしい");
                }
                break;
            case FOREIGN_LIBC: {
                String in = e.interpreter == null ? "" : e.interpreter;
                if (in.contains("ld-linux")) {
                    r.kind = AiMake.Kind.GELF;
                    r.what = "Linux (glibc) 用の実行ファイル (" + cpu + ")";
                    if (!Glibc.supports(e)) {
                        r.problems.add("ローダ " + in + " の glibc は同梱していません。" + archHint(primary));
                        return;
                    }
                } else if (in.contains("ld-musl")) {
                    r.what = "Linux (musl) 用の実行ファイル (" + cpu + "・動的リンク)";
                    r.problems.add("musl に動的リンクされていて、この端末には musl のローダがありません。-static を付けて静的リンクにするか、"
                            + "glibc に動的リンクして作り直してほしい");
                    return;
                } else {
                    r.what = "Linux の実行ファイル (" + cpu + "・ローダ " + in + ")";
                    r.problems.add("ローダ " + in + " はこの端末にありません。glibc に動的リンクして作り直してほしい");
                    return;
                }
                break;
            }
            default:
                r.what = "ELF (" + cpu + ")";
                r.problems.add("実行できる ELF ではありませんでした");
                return;
        }
        if (!nativeCpu) {
            if (r.kind == AiMake.Kind.BELF && e.kind == ElfInfo.Kind.BIONIC_DYNAMIC) return; // 上で書いた
            boolean emulated = ("x86_64".equals(abi) || "armeabi-v7a".equals(abi)) && "arm64-v8a".equals(primary);
            if (emulated) {
                r.problems.add(cpu + " 用でした。CPU のエミュレータを通して動きますが、遅くなります。" + archHint(primary));
            } else {
                r.problems.add("この端末 (" + primary + ") では動かない CPU (" + cpu + ") 用でした。" + archHint(primary));
            }
            return;
        }
        if (!e.fitsPageSize(pageSize)) {
            r.problems.add("この端末はメモリのページが " + pageSize / 1024 + "KB ですが、" + Math.max(1, e.loadAlign / 1024)
                    + "KB の境界で作られていて読み込めません。リンクのときに -Wl,-z,max-page-size=" + pageSize + " を付けて作り直してほしい");
        }
    }

    private static String archHint(String primaryAbi) {
        String a = AiMake.arch(primaryAbi);
        return a == null ? "この端末の CPU 用に作り直してほしい" : a + " (" + primaryAbi + ") 用に作り直してほしい";
    }

    // ------------------------------------------------------------------ Mac の Mach-O

    private static void macho(File f, Result r) {
        r.type = Type.MACHO;
        MachORun.Info in = MachORun.probe(f);
        r.what = "Mac のプログラム (Mach-O・" + String.join("・", in.cpus) + (in.type.isEmpty() ? "" : "・" + in.type) + ")";
        if (in.problem != null) {
            r.problems.add(in.problem + "。Apple シリコン (arm64) 用の実行ファイルとして作り直してほしい (例: zig cc -target aarch64-macos)");
            return;
        }
        r.kind = AiMake.Kind.MACHO;
        if (in.x86Exe && !MachORun.nativeX86()) {
            r.notes.add("Intel Mac (x86_64) 用です。この端末では x86_64 の CPU エミュレータ (QEMU) の上で動くので遅くなります"
                    + " (Apple シリコン用 (zig cc -target aarch64-macos) のほうが速い)");
        }
        java.util.List<String> extra = MachORun.extraLibs(in);
        if (!extra.isEmpty()) {
            r.problems.add("Bionic Runner に入っていない Mac の部品 (" + String.join("・", extra) + ") を使っています。"
                    + "その部品の関数を呼ぶと止まります。libSystem・libc++・libz と、指示に書いた部品だけで作り直してほしい");
        }
        java.util.List<String> part = MachORun.partLibs(in);
        if (!part.isEmpty()) r.notes.add(String.join("・", part) + " は、よく使う関数の一部だけ入っています (入っていない関数を使うと止まります)");
    }

    // ------------------------------------------------------------------ Windows の exe

    private static void pe(File f, Result r) {
        r.type = Type.EXE;
        PeInfo p = PeInfo.read(f);
        if (!p.valid) {
            r.what = p.looksLikePe ? "壊れた Windows のプログラム" : "MZ で始まるファイル";
            r.problems.add("Windows のプログラムとして読めませんでした" + (p.error == null ? "" : " (" + p.error + ")"));
            return;
        }
        String cpu;
        switch (p.machine) {
            case 0x8664: cpu = "x86_64"; break;
            case 0x14c: cpu = "x86 (32bit)"; break;
            case 0xAA64: cpu = "ARM64"; break;
            case 0x1c4: cpu = "ARM (32bit)"; break;
            default: cpu = String.format(Locale.ROOT, "CPU 0x%x", p.machine);
        }
        if (p.isDll) {
            r.what = "Windows の DLL (" + cpu + ")";
            r.problems.add("exe ではなく DLL でした。exe として作り直してほしい");
            return;
        }
        r.kind = AiMake.Kind.EXE;
        r.what = "Windows のプログラム (" + cpu + ")";
        List<String> missing = new ArrayList<>();
        boolean dotnet = false;
        for (PeInfo.Import im : p.imports) {
            String d = im.dll.toLowerCase(Locale.ROOT);
            if (d.equals("mscoree.dll")) dotnet = true;
            else if (needsBundledDll(d) && !missing.contains(im.dll)) missing.add(im.dll);
        }
        if (dotnet) {
            // .NET の exe は、CPU を選ばない (AnyCPU) ものでも見出しは 32bit になっている
            r.what = "Windows の .NET のプログラム";
            r.notes.add(".NET (C# など) のプログラムです。動かすには、追加機能の「Wine Mono」が要ります");
        } else if (p.machine == 0xAA64 || p.machine == 0x1c4) {
            r.problems.add("ARM 用の Windows のプログラムでした。Wine で動かせるのは x86 用だけです。x86_64 (64bit) 用に作り直してほしい");
        } else if (p.machine == 0x14c) {
            r.notes.add("32bit (x86) のプログラムです (32bit は試験中。動かないときは x86_64 で作り直してもらってください)");
        } else if (p.machine != 0x8664) {
            r.problems.add("CPU の分からない Windows のプログラムでした。x86_64 (64bit) 用に作り直してほしい");
        }
        if (!missing.isEmpty()) {
            r.problems.add("一緒に要る DLL (" + String.join("・", missing) + ") が入っていません。-static を付けるなどして、"
                    + "exe 1 つだけで動くように作り直してほしい");
        }
    }

    /** Windows に初めから無く、プログラムと一緒に配る必要がある DLL か */
    static boolean needsBundledDll(String dll) {
        String d = dll.toLowerCase(Locale.ROOT);
        return d.startsWith("lib") || d.startsWith("qt") || d.startsWith("sdl") || d.startsWith("python")
                || d.startsWith("glfw") || d.startsWith("glew") || d.startsWith("msys-") || d.equals("cygwin1.dll")
                || d.startsWith("sfml") || d.startsWith("raylib") || d.startsWith("gtk") || d.startsWith("wx");
    }

    // ------------------------------------------------------------------ 文・ソース

    private static void text(File f, Result r) throws IOException {
        if (r.size > MAX_TEXT) {
            bigText(f, r);
            return;
        }
        String s;
        byte[] all = java.nio.file.Files.readAllBytes(f.toPath());
        try {
            s = StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                    .decode(java.nio.ByteBuffer.wrap(all)).toString();
        } catch (CharacterCodingException e) {
            s = new String(all, StandardCharsets.ISO_8859_1);
        }
        if (decompiledText(s.length() > 512 * 1024 ? s.substring(0, 512 * 1024) : s)) {
            r.type = Type.TEXT;
            r.what = "「ソースコードの復元」で作った読み物 (C に近い形。そのままではコンパイルできない)";
            r.decompiled = true;
            return;
        }
        String html = AiMake.extract(AiMake.Kind.APK, s);
        String lower = html.toLowerCase(Locale.ROOT);
        if (lower.contains("<html") || lower.contains("<!doctype html")) {
            r.type = Type.HTML;
            r.what = "HTML (画面のソース)";
            r.text = html;
            return;
        }
        String asm = AiMake.extract(AiMake.Kind.DOS, s);
        if (AiMake.isAsm(asm)) {
            r.type = Type.ASM_SOURCE;
            r.what = "アセンブリ (NASM) のソース";
            r.text = asm;
            return;
        }
        String c = AiMake.extract(AiMake.Kind.BELF, s);
        if (c.contains("#include") && (c.contains("main(") || c.contains("WinMain") || c.contains("wmain("))) {
            r.type = Type.C_SOURCE;
            r.what = "C のソース";
            r.text = c;
            return;
        }
        r.type = Type.TEXT;
        r.what = "文 (テキスト)";
    }

    /**
     * 大きな文 (4MB より大きい)。全部を文字列にすると端末のメモリが足りなくなるので、先頭と終わりだけを見て、
     * C のソース (画像や音などのデータを配列で書いた大きなもの) なら、ファイルのまま作るのに使う
     */
    private static void bigText(File f, Result r) throws IOException {
        r.type = Type.TEXT;
        r.what = "大きな文 (テキスト、" + mb(r.size) + ")";
        if (r.size > MAX_BIG_SOURCE) return;
        int headLen = 512 * 1024, tailLen = 256 * 1024;
        byte[] hb = head(f, headLen);
        byte[] tb = tail(f, tailLen);
        if (!looksText(hb) || !looksText(tb)) return;
        String h = new String(hb, StandardCharsets.UTF_8), t = new String(tb, StandardCharsets.UTF_8);
        if (decompiledText(h)) {
            r.what = "「ソースコードの復元」で作った読み物 (C に近い形、" + mb(r.size) + "。そのままではコンパイルできない)";
            r.decompiled = true;
            return;
        }
        // AI の答えをそのまま保存したもの (```c で始まる) は、ここでは扱わない (ソースだけのファイルにしてもらう)
        String start = h.trim();
        if (start.startsWith("```") || start.startsWith("<")) return;
        boolean include = h.contains("#include");
        boolean main = h.contains("main(") || t.contains("main(") || h.contains("WinMain") || t.contains("WinMain")
                || h.contains("wmain(") || t.contains("wmain(") || mainInside(f);
        if (include && main) {
            r.type = Type.C_SOURCE;
            r.what = "C のソース (大きい: " + mb(r.size) + ")";
            r.sourceFile = f;
        }
    }

    /**
     * 「ソースコードの復元」(radare2 の pdc) の出力か。Bionic Runner が先頭に書く印か、#include が無く
     * radare2 の名前 (fcn.番地・sym.…) と飛び先 (loc_0x…) が並ぶ形
     */
    static boolean decompiledText(String head) {
        if (head.contains("radare2 の pdc で作った")) return true;
        if (head.contains("#include")) return false;
        int fcn = count(head, "fcn.") + count(head, "sym."), loc = count(head, "loc_0x") + count(head, "goto loc_");
        return fcn >= 3 && loc >= 3;
    }

    private static int count(String s, String k) {
        int n = 0;
        for (int i = s.indexOf(k); i >= 0 && n < 100; i = s.indexOf(k, i + k.length())) n++;
        return n;
    }

    /** ファイルの中に main( などがあるか (先頭と終わりに無いとき、全体を少しずつ読んで探す) */
    private static boolean mainInside(File f) throws IOException {
        String[] keys = {"main(", "WinMain", "wmain("};
        try (InputStream in = new java.io.BufferedInputStream(new FileInputStream(f), 1 << 16)) {
            byte[] buf = new byte[1 << 16];
            String carry = "";
            int n;
            while ((n = in.read(buf)) > 0) {
                String s = carry + new String(buf, 0, n, StandardCharsets.ISO_8859_1);
                for (String k : keys) if (s.contains(k)) return true;
                carry = s.substring(Math.max(0, s.length() - 8));
            }
        }
        return false;
    }

    private static byte[] tail(File f, int max) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            long len = raf.length();
            byte[] b = new byte[(int) Math.min(max, len)];
            raf.seek(len - b.length);
            raf.readFully(b);
            return b;
        }
    }

    private static String mb(long n) {
        return String.format(Locale.ROOT, "%.1f MB", n / 1048576.0);
    }

    /** 先頭が文字だけか (NUL が無く、制御文字がほとんど無い) */
    static boolean looksText(byte[] h) {
        if (h.length == 0) return false;
        int bad = 0;
        for (byte b : h) {
            int v = b & 0xff;
            if (v == 0) return false;
            if (v < 0x20 && v != '\n' && v != '\r' && v != '\t' && v != 0x0c && v != 0x1b) bad++;
        }
        return bad * 50 < h.length;
    }

    // ------------------------------------------------------------------ 小さな道具

    private static boolean contains(String[] a, String v) {
        for (String s : a) if (s.equals(v)) return true;
        return false;
    }

    private static byte[] head(File f, int max) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            byte[] b = new byte[(int) Math.min(max, raf.length())];
            raf.readFully(b);
            return b;
        }
    }

    static String sha256(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format(Locale.ROOT, "%02x", b));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }
}
