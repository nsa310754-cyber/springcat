package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.util.Locale;
import java.util.Set;

/**
 * 「実行ファイル」で選んだ、ELF・exe 以外のファイルを、何で動かすか決める表。
 *
 *   Windows のもの (Wine で):   .msi (インストーラー)・.bat / .cmd (バッチ)・.vbs (VBScript)・.reg (レジストリ)
 *   MS-DOS のもの (DOSBox で):   .com と、PE の見出しが無い (16bit の) .exe
 *   ソースとスクリプト (Linux 環境で): Ruby・Perl・PHP・Java (.java / .jar)・C・C++・Rust・Haskell・Elixir・Nim・
 *     Zig・Scheme・Common Lisp・Racket・Raku・Fortran・COBOL・D・Ada・OCaml・Hare・Tcl・R
 *
 * どれも、要る追加機能 (Wine・Linux の追加機能の言語・DOSBox) が入っていれば動かし、無ければ入れ方を案内する。
 * ファイルは、それぞれが読める場所 (Wine の D: ドライブ・Linux 環境の /root/run・/root/dos) に写してから動かす。
 */
final class ExtraRunners {

    enum Needs { WINE, LINUX, DOSBOX }

    static final class Runner {
        final String label;
        final Needs needs;
        /** Linux の追加機能の番号 (needs が LINUX・DOSBOX のとき) */
        final String addon;
        /** 動かすコマンド。%f はファイル (写した先の、中から見た場所)。Wine は D:\名前 */
        final String command;
        /** 実行する前に確かめるか (レジストリの書き換えなど) */
        final String caution;

        Runner(String label, Needs needs, String addon, String command, String caution) {
            this.label = label;
            this.needs = needs;
            this.addon = addon;
            this.command = command;
            this.caution = caution;
        }
    }

    private static final String[][] LINUX = {
            // 拡張子, 名前, 追加機能の番号, コマンド
            {".rb", "Ruby", "ruby", "ruby %f"},
            {".pl", "Perl", "perl", "perl %f"},
            {".php", "PHP", "php", "php85 %f"},
            {".java", "Java (ソース 1 つ)", "openjdk", "java %f"},
            {".jar", "Java のプログラム (.jar)", "openjdk", "java -jar %f"},
            {".c", "C (コンパイルして実行)", "devtools", "gcc -O2 -o /var/tmp/br-a.out %f -lm && /var/tmp/br-a.out"},
            {".cpp", "C++ (コンパイルして実行)", "devtools", "g++ -O2 -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".cc", "C++ (コンパイルして実行)", "devtools", "g++ -O2 -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".cxx", "C++ (コンパイルして実行)", "devtools", "g++ -O2 -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".rs", "Rust (コンパイルして実行)", "rust", "rustc -O -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".hs", "Haskell", "haskell", "runghc %f"},
            {".exs", "Elixir", "elixir", "elixir %f"},
            {".ex", "Elixir", "elixir", "elixir %f"},
            {".nim", "Nim (コンパイルして実行)", "nim", "nim c -r --hints:off --outdir:/var/tmp %f"},
            {".zig", "Zig", "zig", "zig run %f"},
            {".scm", "Scheme (Guile)", "scheme", "guile %f"},
            {".lisp", "Common Lisp (SBCL)", "sbcl", "sbcl --script %f"},
            {".lsp", "Common Lisp (SBCL)", "sbcl", "sbcl --script %f"},
            {".rkt", "Racket", "racket", "racket %f"},
            {".raku", "Raku", "raku", "raku %f"},
            {".p6", "Raku", "raku", "raku %f"},
            {".f90", "Fortran (コンパイルして実行)", "fortran", "gfortran -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".f95", "Fortran (コンパイルして実行)", "fortran", "gfortran -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".f", "Fortran (コンパイルして実行)", "fortran", "gfortran -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".cob", "COBOL (コンパイルして実行)", "cobol", "cobc -x -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".cbl", "COBOL (コンパイルして実行)", "cobol", "cobc -x -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".d", "D (LDC)", "dlang", "ldc2 -run %f"},
            {".adb", "Ada (コンパイルして実行)", "ada", "cd /var/tmp && gnatmake -q -o /var/tmp/br-a.out %f && /var/tmp/br-a.out"},
            {".ml", "OCaml", "ocaml", "ocaml %f"},
            {".ha", "Hare", "hare", "hare run %f"},
            {".tcl", "Tcl", "tcl", "tclsh %f"},
            {".r", "R", "r", "Rscript %f"},
    };

    private ExtraRunners() {
    }

    /** 名前と中身から、動かし方を決める (当てはまらなければ null) */
    static Runner of(File f, String name) {
        String n = name.toLowerCase(Locale.ROOT);
        if (n.endsWith(".msi") || n.endsWith(".msp")) {
            return new Runner("Windows のインストーラー (.msi)", Needs.WINE, null, "msiexec /i %f", null);
        }
        if (n.endsWith(".bat") || n.endsWith(".cmd")) {
            return new Runner("Windows のバッチファイル (.bat / .cmd)", Needs.WINE, null, "cmd /c %f", null);
        }
        if (n.endsWith(".vbs")) {
            return new Runner("VBScript (.vbs。Windows Script Host)", Needs.WINE, null, "cscript //nologo %f", null);
        }
        if (n.endsWith(".reg")) {
            return new Runner("Windows のレジストリのファイル (.reg)", Needs.WINE, null, "regedit %f",
                    "Wine の Windows の環境のレジストリに、このファイルの中身を書き込みます (端末の Android には影響しません)。"
                            + "中身が分からないファイルは入れないでください。");
        }
        if (n.endsWith(".com") && f.length() <= 65280 && !startsWithMz(f)) {
            return new Runner("MS-DOS のプログラム (.com)", Needs.DOSBOX, "dosbox", null, null);
        }
        if (isDosExe(f)) {
            return new Runner("MS-DOS のプログラム (16bit の .exe)", Needs.DOSBOX, "dosbox", null, null);
        }
        for (String[] r : LINUX) {
            if (n.endsWith(r[0])) return new Runner(r[1], Needs.LINUX, r[2], r[3], null);
        }
        return null;
    }

    private static boolean startsWithMz(File f) {
        try (InputStream in = new FileInputStream(f)) {
            return in.read() == 'M' && in.read() == 'Z';
        } catch (IOException e) {
            return false;
        }
    }

    /** MZ で始まるが、PE (Windows の 32 / 64bit) の見出しが無い = MS-DOS のプログラム */
    static boolean isDosExe(File f) {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            if (raf.length() < 64) return false;
            byte[] h = new byte[64];
            raf.readFully(h);
            if (h[0] != 'M' || h[1] != 'Z') return false;
            long lfanew = (h[0x3c] & 255) | ((h[0x3d] & 255) << 8) | ((h[0x3e] & 255) << 16) | ((long) (h[0x3f] & 255) << 24);
            if (lfanew <= 0 || lfanew + 4 > raf.length()) return true;
            raf.seek(lfanew);
            byte[] sig = new byte[4];
            raf.readFully(sig);
            // PE\0\0 なら Windows のプログラム。NE (16bit の Windows) や LE (DOS の拡張) は DOSBox の方が近い
            return !(sig[0] == 'P' && sig[1] == 'E' && sig[2] == 0 && sig[3] == 0);
        } catch (IOException e) {
            return false;
        }
    }

    /** 要るものが入っているか */
    static boolean ready(Context c, Runner r, Set<String> linuxPackages) {
        switch (r.needs) {
            case WINE:
                return Wine.installed(c);
            case LINUX:
            case DOSBOX:
                if (!Linux.ready(c)) return false;
                for (LinuxAddons.Addon a : LinuxAddons.ALL) {
                    if (a.id.equals(r.addon)) return LinuxAddons.installed(a, linuxPackages);
                }
                return false;
            default:
                return false;
        }
    }

    /** 要るものの名前 (案内に使う) */
    static String needsLabel(Runner r) {
        switch (r.needs) {
            case WINE:
                return "Wine (Windows のプログラム)";
            default:
                for (LinuxAddons.Addon a : LinuxAddons.ALL) if (a.id.equals(r.addon)) return a.title;
                return r.addon;
        }
    }

    /** DOS の 8.3 の名前 (DOSBox は長い名前を扱えないので、写すときに短くする) */
    static String dosName(String name) {
        String n = name.toUpperCase(Locale.ROOT);
        int dot = n.lastIndexOf('.');
        String base = dot > 0 ? n.substring(0, dot) : n, ext = dot > 0 ? n.substring(dot + 1) : "EXE";
        base = base.replaceAll("[^A-Z0-9_-]", "");
        ext = ext.replaceAll("[^A-Z0-9]", "");
        if (base.isEmpty()) base = "PROGRAM";
        if (base.length() > 8) base = base.substring(0, 8);
        if (ext.length() > 3) ext = ext.substring(0, 3);
        return base + "." + ext;
    }

    /** ファイルの名前を、シェルとコマンドの中で安全に使える形にする (引用符などを外す) */
    static String safeFileName(String name) {
        String s = name.replaceAll("[\\x00-\\x1f'\"`$\\\\/]", "_").trim();
        return s.isEmpty() ? "file" : s;
    }
}
