package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Mac の実行ファイル (Mach-O) を、この端末で本当に動かすための見分けと準備。
 * 中身を動かすのは、アプリに入れた小さなローダー libmachorun.so (native/machorun.c)。
 * Apple シリコン (arm64) の Mac と、この端末は CPU が同じなので、機械語はそのまま動く。Mac の部品
 * (libSystem の printf・malloc・open など) は、ローダーが Android の同じ働きの関数につなぐ。
 * C++ の部品 (libc++.1.dylib) は Mac と同じ形に作った libc++ を入れてあり、例外も使える。
 * Security・CommonCrypto・CoreGraphics・CoreFoundation・CoreText・ImageIO・zlib は、よく使う関数の一部を自作して入れてある。
 * 文字は端末のフォントで描き、画像は PNG・JPEG・GIF・BMP・TIFF を自作の仕組みで読み書きする。
 * AppKit の窓は一部だけ (自作)。nib・storyboard・Swift・iPhone のアプリは動かせない (正直にそう知らせる)。
 *
 * Intel Mac (x86_64) 用は、同じローダーを x86_64 用に作ったもの (libmachorun_x86_64.so、静的にリンクした
 * x86_64 の実行ファイル) を、x86_64 の CPU エミュレータ (QEMU) の上で動かす。x86_64 の端末では、そのまま動かす
 * (jniLibs/x86_64/libmachorun.so)。arm64 のローダーが Intel Mac 用を渡されると、下の環境変数 (BR_MACHO_X86…) を見て
 * 自分で QEMU に切り替えるので、macho コマンド・ファイルを開く・FApp のどれからでも同じように動く。
 * 32bit (i386・PowerPC) の Mac のプログラムは動かせない (古い Objective-C の仕組みで、作って試す道具も無い)。
 */
final class MachORun {
    static final String LOADER = "libmachorun.so";
    /** Intel Mac (x86_64) 用のローダー (arm64 の端末の中で、QEMU の上で動かす) */
    static final String LOADER_X86 = "libmachorun_x86_64.so";
    private static final String QEMU_X86 = "libqemux8664.so";

    static final int CPU_ARM64 = 0x0100000c;
    static final int CPU_X86_64 = 0x01000007;

    /** 調べた結果 */
    static final class Info {
        /** Mach-O か */
        boolean macho;
        /** 中にある CPU の名前 (例: 「Apple シリコン (arm64)」) */
        final List<String> cpus = new ArrayList<>();
        /** arm64 の実行ファイルの部分があるか */
        boolean arm64Exe;
        /** Intel Mac (x86_64) の実行ファイル (arm64 の部分は無い) か */
        boolean x86Exe;
        /** 種類 (実行ファイル・ライブラリなど) */
        String type = "";
        /** 使う Mac の部品 (/usr/lib/libSystem.B.dylib など) */
        final List<String> dylibs = new ArrayList<>();
        /** 動かせない理由 (動かせそうなら null) */
        String problem;
    }

    private MachORun() {
    }

    /** Mach-O かを、最初の 8 バイトだけで見る (Java の .class と同じ 0xcafebabe は、数の大きさで分ける) */
    static boolean looksLike(File f) {
        byte[] h = new byte[8];
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            if (r.read(h) < 8) return false;
        } catch (IOException e) {
            return false;
        }
        int le = le32(h, 0);
        if (le == 0xfeedfacf || le == 0xfeedface) return true;
        int be = be32(h, 0);
        // ユニバーサル: 2 つめの 4 バイトは CPU の数 (Java の .class では版の数で、45 以上)
        return (be == 0xcafebabe || be == 0xcafebabf) && be32(h, 4) > 0 && be32(h, 4) < 20;
    }

    static Info probe(File f) {
        Info in = new Info();
        byte[] all;
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            int n = (int) Math.min(r.length(), 1 << 16);
            all = new byte[n];
            r.readFully(all);
            if (!looksLike(f)) return in;
            in.macho = true;
            int be = be32(all, 0);
            if (be == 0xcafebabe || be == 0xcafebabf) {
                boolean b64 = be == 0xcafebabf;
                int count = be32(all, 4);
                long armOff = -1, x86Off = -1;
                for (int i = 0; i < count && i < 16; i++) {
                    int o = 8 + i * (b64 ? 32 : 20);
                    if (o + 20 > all.length) break;
                    int ct = be32(all, o);
                    int sub = be32(all, o + 4) & 0xffffff;
                    in.cpus.add(cpuName(ct, sub));
                    long off = b64 ? ((long) be32(all, o + 8) << 32 | (be32(all, o + 12) & 0xffffffffL)) : (be32(all, o + 8) & 0xffffffffL);
                    if (ct == CPU_ARM64 && sub != 2 && armOff < 0) armOff = off;
                    if (ct == CPU_X86_64 && x86Off < 0) x86Off = off;
                }
                // x86_64 の端末では Intel Mac 用を、ほかでは Apple シリコン用を先に使う (どちらも無ければ、ある方)
                boolean x86First = nativeX86();
                long use = x86First ? (x86Off >= 0 ? x86Off : armOff) : (armOff >= 0 ? armOff : x86Off);
                if (use < 0) {
                    in.problem = "Apple シリコン (arm64) と Intel Mac (x86_64) の部分がありません。ほかの CPU 用だけです";
                    return in;
                }
                long armOffUse = use;
                byte[] h = new byte[1 << 16];
                r.seek(armOffUse);
                int got = r.read(h);
                if (got < 32) {
                    in.problem = "壊れています";
                    return in;
                }
                all = h;
                in.cpus.clear();
                in.cpus.add(cpuName(le32(all, 4), 0) + " (ユニバーサルの中)");
            }
        } catch (IOException e) {
            in.problem = "読めません: " + e.getMessage();
            return in;
        }
        int magic = le32(all, 0);
        if (magic == 0xfeedface) {
            if (in.cpus.isEmpty()) in.cpus.add(cpuName(le32(all, 4), 0) + " (32bit)");
            in.problem = "32bit の古い Mac のプログラム (Intel の 32bit・PowerPC) です。動かせるのは 64bit "
                    + "(Apple シリコン・Intel Mac の x86_64) だけです (32bit 用は古い Objective-C の仕組みで、Apple も 2019 年の macOS で動かせなくしました)";
            return in;
        }
        if (magic != 0xfeedfacf) {
            in.problem = "壊れています";
            return in;
        }
        int ct = le32(all, 4);
        int sub = le32(all, 8) & 0xffffff;
        int ft = le32(all, 12);
        int ncmds = le32(all, 16);
        if (in.cpus.isEmpty()) in.cpus.add(cpuName(ct, sub));
        switch (ft) {
            case 2: in.type = "実行ファイル"; break;
            case 6: in.type = "ライブラリ (.dylib)"; break;
            case 8: in.type = "部品 (bundle)"; break;
            case 1: in.type = "ビルドの途中のファイル (.o)"; break;
            default: in.type = "種類 " + ft; break;
        }
        int o = 32;
        for (int i = 0; i < ncmds && o + 8 <= all.length; i++) {
            int cmd = le32(all, o);
            int cs = le32(all, o + 4);
            if (cs < 8 || o + cs > all.length) break;
            if (cmd == 0xc || cmd == 0x80000018 || cmd == 0x8000001f || cmd == 0x20) {
                int no = le32(all, o + 8);
                if (no > 0 && no < cs) {
                    int e = o + no;
                    while (e < o + cs && all[e] != 0) e++;
                    in.dylibs.add(new String(all, o + no, e - o - no, StandardCharsets.UTF_8));
                }
            }
            o += cs;
        }
        if (ct != CPU_ARM64 && ct != CPU_X86_64) {
            in.problem = "この CPU 用の Mac のプログラムは動かせません";
        } else if (sub == 2) {
            in.problem = "arm64e (Apple のシステムのプログラムの形) です。動かせません";
        } else if (ft != 2) {
            in.problem = in.type + "なので、それだけでは動かせません (動かせるのは実行ファイル)";
        } else {
            if (ct == CPU_X86_64) in.x86Exe = true;
            else in.arm64Exe = true;
            for (String d : in.dylibs) {
                if (d.contains("UIKit") || d.contains("SwiftUI")) {
                    in.problem = "iPhone・SwiftUI のアプリです (" + shortName(d) + " を使います)。動かせるのは、コマンドのプログラムと、AppKit の一部を使うアプリだけです";
                    break;
                }
            }
        }
        return in;
    }

    /** 入っている部品 (ほぼ全部の関数がある) */
    static boolean fullLib(String d) {
        return d.startsWith("/usr/lib/libSystem") || d.startsWith("/usr/lib/libc++") || d.startsWith("/usr/lib/libz.");
    }

    /** 関数の一部だけ入っている部品 */
    static boolean partLib(String d) {
        return d.contains("/Security.framework/") || d.contains("/CoreGraphics.framework/")
                || d.contains("/CoreFoundation.framework/") || d.startsWith("/usr/lib/libobjc")
                || d.contains("/CoreText.framework/") || d.contains("/ImageIO.framework/")
                || d.contains("/CoreServices.framework/") || d.contains("/ApplicationServices.framework/")
                || d.contains("/Foundation.framework/") || d.contains("/AppKit.framework/")
                || d.contains("/Cocoa.framework/") || d.contains("/QuartzCore.framework/");
    }

    /** 一部だけ入っている部品の名前 */
    static List<String> partLibs(Info in) {
        List<String> r = new ArrayList<>();
        for (String d : in.dylibs) if (partLib(d)) r.add(shortName(d));
        return r;
    }

    /** 入っていない部品 (この部品の関数を使うと止まる) */
    static List<String> extraLibs(Info in) {
        List<String> r = new ArrayList<>();
        for (String d : in.dylibs) {
            if (!fullLib(d) && !partLib(d)) r.add(shortName(d));
        }
        return r;
    }

    /** 部品のようすの知らせ (空なら、全部入っている) */
    static String libNote(Info in) {
        StringBuilder sb = new StringBuilder();
        List<String> part = partLibs(in), extra = extraLibs(in);
        if (!part.isEmpty()) {
            sb.append("△ ").append(String.join("・", part))
                    .append(" は、よく使う関数の一部だけ入っています (乱数・ハッシュ・図形の計算・画像に描く・文字を描く・画像ファイルの読み書き・"
                            + "Objective-C・Foundation・GCD・AppKit の窓やボタンなど)。入っていない関数を使うと止まります。"
                            + "AppKit の窓は Bionic Runner の画面に出ます (nib・storyboard は読めません)。");
        }
        if (!extra.isEmpty()) {
            if (sb.length() > 0) sb.append("\n");
            sb.append("⚠ ").append(String.join("・", extra))
                    .append(" は入っていない部品です。この部品の関数を使うと止まります。");
        }
        return sb.toString();
    }

    static String shortName(String d) {
        int s = d.lastIndexOf('/');
        return s >= 0 ? d.substring(s + 1) : d;
    }

    /** この端末が x86_64 か (それなら Intel Mac 用のローダーが、そのまま動く) */
    static boolean nativeX86() {
        return "x86_64".equals(android.os.Build.SUPPORTED_ABIS[0]);
    }

    /** この端末でローダーが使えるか (arm64 と x86_64 の端末。アプリに入っている) */
    static boolean available(Context c) {
        return new File(c.getApplicationInfo().nativeLibraryDir, LOADER).isFile();
    }

    /** 調べたプログラムを、この端末で動かせるか */
    static boolean canRun(Context c, Info in) {
        if (in.problem != null) return false;
        if (nativeX86()) return in.x86Exe && available(c);
        if (in.x86Exe) return x86Ready(c);
        return in.arm64Exe && available(c);
    }

    /** arm64 の端末で Intel Mac 用を動かせるか (x86_64 用のローダーと、x86_64 の QEMU がある) */
    static boolean x86Ready(Context c) {
        if (nativeX86()) return available(c);
        return new File(c.getApplicationInfo().nativeLibraryDir, LOADER_X86).isFile() && Emu.toolFile(c, QEMU_X86) != null;
    }

    /** 動かせないときの理由 (動かせるなら null) */
    static String whyNot(Context c, Info in) {
        if (in.problem != null) return in.problem;
        if (nativeX86()) {
            return in.x86Exe ? (available(c) ? null : "ローダーが入っていません")
                    : "Apple シリコン (arm64) 用のプログラムです。この端末 (x86_64) で動かせるのは、Intel Mac (x86_64) 用だけです";
        }
        if (in.x86Exe) {
            if (!new File(c.getApplicationInfo().nativeLibraryDir, LOADER_X86).isFile()) return "この端末では、Intel Mac 用を動かせません (64bit の ARM の端末だけです)";
            if (Emu.toolFile(c, QEMU_X86) == null) {
                return "Intel Mac (x86_64) 用を動かすには、x86_64 の CPU エミュレータ (QEMU) が要ります。"
                        + "追加機能の「CPU エミュレータ」で、PC 用の 64bit (x86_64) を入れてください";
            }
            return null;
        }
        return available(c) ? null : "この端末の CPU では、Mac のプログラムを動かせません";
    }

    /**
     * arm64 のローダーが Intel Mac 用を QEMU の上で動かすための環境変数 (シェルの export の形。先頭は "; ")。
     * 使えなければ空
     */
    static String x86Exports(Context c) {
        java.util.Map<String, String> m = x86Env(c);
        StringBuilder sb = new StringBuilder();
        for (java.util.Map.Entry<String, String> e : m.entrySet()) {
            sb.append("; export ").append(e.getKey()).append('=').append(MainActivity.sq(e.getValue()));
        }
        return sb.toString();
    }

    /** 上と同じものを、ProcessBuilder の環境に入れる形で */
    static java.util.Map<String, String> x86Env(Context c) {
        java.util.Map<String, String> m = new java.util.LinkedHashMap<>();
        if (nativeX86()) return m;
        File ld = new File(c.getApplicationInfo().nativeLibraryDir, LOADER_X86);
        if (!ld.isFile()) return m;
        m.put("BR_MACHO_X86", ld.getAbsolutePath());
        File q = Emu.toolFile(c, QEMU_X86);
        if (q == null) return m;
        boolean bundled = q.getParentFile() != null
                && q.getParentFile().getAbsolutePath().equals(c.getApplicationInfo().nativeLibraryDir);
        m.put("BR_MACHO_X86_Q", String.join(" ", bundled ? java.util.Collections.singletonList(q.getAbsolutePath()) : CpuExtra.command(q)));
        // QEMU 自身のライブラリ: 追加機能でダウンロードしたもの (CpuPacks) は、その横の lib。ほかは同梱のもの
        m.put("BR_MACHO_X86_LIB", (CpuPacks.isDownloaded(c, q) ? CpuPacks.libDir(c) : Emu.libDir(c)).getAbsolutePath());
        return m;
    }

    /** QEMU 自身のライブラリを広げておく (同梱・CPU エミュレータのものだけ)。UI スレッド以外で呼ぶ */
    static void prepareX86(Context c) {
        File q = Emu.toolFile(c, QEMU_X86);
        if (q == null || nativeX86() || CpuPacks.isDownloaded(c, q)) return;
        try {
            Emu.installQemuLibs(c); // 版が同じなら何もしない
        } catch (IOException ignored) {
            // 無ければ QEMU が「ライブラリが無い」と出す
        }
    }

    /** 動かすコマンド。Mach-O のファイルは読むだけなので、実行の許しは要らない */
    static List<String> command(Context c, File macho) {
        List<String> a = new ArrayList<>();
        a.add(new File(c.getApplicationInfo().nativeLibraryDir, LOADER).getAbsolutePath());
        a.add(macho.getAbsolutePath());
        return a;
    }

    /** 説明の文 */
    static String describe(Info in) {
        StringBuilder sb = new StringBuilder();
        sb.append("CPU: ").append(String.join("・", in.cpus));
        if (!in.type.isEmpty()) sb.append("\n種類: ").append(in.type);
        if (!in.dylibs.isEmpty()) {
            sb.append("\n使う Mac の部品: ");
            List<String> names = new ArrayList<>();
            for (String d : in.dylibs) names.add(shortName(d) + (fullLib(d) ? " ✔" : partLib(d) ? " △" : " ✖"));
            sb.append(String.join("・", names));
        }
        return sb.toString();
    }

    static String cpuName(int t, int sub) {
        switch (t) {
            case CPU_ARM64: return sub == 2 ? "Apple シリコン (arm64e)" : "Apple シリコン (arm64)";
            case CPU_X86_64: return "Intel (x86_64)";
            case 7: return "Intel (32bit)";
            case 18: return "PowerPC";
            case 0x01000012: return "PowerPC64";
            case 12: return "ARM (32bit)";
            default: return "CPU 0x" + Integer.toHexString(t);
        }
    }

    private static int le32(byte[] b, int o) {
        if (o + 4 > b.length) return 0;
        return (b[o] & 0xff) | (b[o + 1] & 0xff) << 8 | (b[o + 2] & 0xff) << 16 | (b[o + 3] & 0xff) << 24;
    }

    private static int be32(byte[] b, int o) {
        if (o + 4 > b.length) return 0;
        return (b[o] & 0xff) << 24 | (b[o + 1] & 0xff) << 16 | (b[o + 2] & 0xff) << 8 | (b[o + 3] & 0xff);
    }
}
