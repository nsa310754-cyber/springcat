package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;

/**
 * 端末の CPU では直接動かないプログラムを動かすための CPU エミュレータ (QEMU のユーザーモード) の呼び出し。
 * Termux が Android 用にビルドしている、ユーザーモードのエミュレータをすべて同梱している:
 *  - 32bit の ARM (armeabi / armeabi-v7a): qemu-arm。最近の端末は 32bit のプログラムを OS がまったく
 *    実行できない (対応 CPU が arm64-v8a だけ)
 *  - PC 用の x86_64 と 32bit の x86 (i386): qemu-x86_64・qemu-i386
 *  - RISC-V (64bit / 32bit): qemu-riscv64・qemu-riscv32
 *  - PowerPC (32bit / 64bit。どちらもビッグエンディアン): qemu-ppc・qemu-ppc64
 *  - m68k (68000 系): qemu-m68k
 *  - splibic (Bionic Runner 独自の CPU): sprvm (native/spr)。QEMU ではない。splibic のプログラムは
 *    端末の bionic の関数をそのまま呼ぶので、Android の上でしか動かない (「完全 bionic」)
 *  - MIPS (32bit / 64bit / n32、ビッグ・リトルエンディアン): qemu-mips など 6 つ。Termux には無いので、
 *    Termux の Android 向けの手直しを当てて自分でビルドしたもの (native/build-qemu-mips.sh)
 *  - そのほか Termux に無いもの (1.94): ppc64le・LoongArch64・s390x・SPARC (32bit / v8plus / 64bit)・Alpha・
 *    HP PA-RISC・SuperH (SH-4)・MicroBlaze・OpenRISC・Xtensa・Hexagon・ビッグエンディアンの ARM。
 *    MIPS と同じ作り方 (native/build-qemu-extra.sh)
 * 命令を 1 つずつ端末の CPU の命令に置き換えながら実行する。本体が使う共有ライブラリは
 * assets/qemu/arm64-v8a.zip (fetch-qemu.sh が用意する)。エミュレータは 64bit の ARM 端末用だけを同梱している。
 * ほかの端末 (x86_64 など) では、追加機能の「CPU エミュレータ」でダウンロードしたもの ({@link CpuPacks}) を使う。
 *
 * 動かせるのは、OS の部品に頼らないもの:
 *  - 静的リンクの ELF
 *  - glibc を動的リンクした ELF (アプリ同梱のその CPU 用の glibc を使う。SDL2 のゲームも動く)
 * その CPU 用の Android 向け (bionic を動的リンクしたもの) は動かせない。それが読み込む
 * システムライブラリ (その CPU 用の /system/lib など) が端末に入っていないため。
 *
 * x86_64 だけは、Box64 ({@link Box64}。QEMU より速い) が入っていれば、まずそちらで動かす。
 * Box64 が使えないときや、設定で QEMU を選んだときは QEMU。
 */
final class Emu {

    /**
     * /root と /opt を中のプログラムからも使えるようにする QEMU の引数 ({@link LinuxPaths})。
     * 補助ライブラリ (LD_PRELOAD) は QEMU 自身にだけ効かせ、中のプログラム (別の CPU 用) には渡さない
     */
    static final String QEMU_PATHS = "-U LD_PRELOAD ${BR_EMU_ROOT:+-L \"$BR_EMU_ROOT\"} ";

    /** エミュレータ本体は 64bit の ARM 用だけを同梱している */
    private static final String HOST_ABI = "arm64-v8a";

    private Emu() {
    }

    /** {ELF の e_machine, 64bit か, ビッグエンディアンか, エミュレータの名前 (lib/ の中), 人に見せる名前} */
    private static final Object[][] TABLE = {
            {183, true, false, "libqemuaarch64.so", "64bit の ARM (arm64)"},
            {40, false, false, "libqemuarm.so", "32bit の ARM"},
            {62, true, false, "libqemux8664.so", "PC 用の 64bit (x86_64)"},
            {3, false, false, "libqemui386.so", "PC 用の 32bit (x86 / i386)"},
            {243, true, false, "libqemuriscv64.so", "RISC-V (64bit)"},
            {243, false, false, "libqemuriscv32.so", "RISC-V (32bit)"},
            {20, false, true, "libqemuppc.so", "PowerPC (32bit)"},
            {21, true, true, "libqemuppc64.so", "PowerPC64 (ビッグエンディアン)"},
            {4, false, true, "libqemum68k.so", "m68k (68000 系)"},
            {8, false, true, "libqemumips.so", "MIPS (32bit)"},
            {8, false, false, "libqemumipsel.so", "MIPS (32bit、リトルエンディアン)"},
            {8, true, true, "libqemumips64.so", "MIPS64"},
            {8, true, false, "libqemumips64el.so", "MIPS64 (リトルエンディアン)"},
            // 1.94: Termux に無い CPU も、MIPS と同じように自分でビルドしたもの (native/build-qemu-extra.sh)
            {21, true, false, "libqemuppc64le.so", "PowerPC64 (リトルエンディアン、ppc64le)"},
            {258, true, false, "libqemuloongarch64.so", "LoongArch64 (Loongson)"},
            {22, true, true, "libqemus390x.so", "IBM の s390x"},
            {2, false, true, "libqemusparc.so", "SPARC (32bit)"},
            {18, false, true, "libqemusparc32plus.so", "SPARC (32bit、v8plus)"},
            {43, true, true, "libqemusparc64.so", "SPARC64"},
            {0x9026, true, false, "libqemualpha.so", "Alpha"},
            {15, false, true, "libqemuhppa.so", "HP PA-RISC"},
            {42, false, false, "libqemush4.so", "SuperH (SH-4)"},
            {42, false, true, "libqemush4eb.so", "SuperH (SH-4、ビッグエンディアン)"},
            {189, false, true, "libqemumicroblaze.so", "MicroBlaze"},
            {189, false, false, "libqemumicroblazeel.so", "MicroBlaze (リトルエンディアン)"},
            {92, false, true, "libqemuor1k.so", "OpenRISC (or1k)"},
            {94, false, false, "libqemuxtensa.so", "Xtensa"},
            {94, false, true, "libqemuxtensaeb.so", "Xtensa (ビッグエンディアン)"},
            {164, false, false, "libqemuhexagon.so", "Qualcomm Hexagon"},
            {40, false, true, "libqemuarmeb.so", "32bit の ARM (ビッグエンディアン)"},
            {183, true, true, "libqemuaarch64be.so", "64bit の ARM (ビッグエンディアン)"},
            {ElfInfo.EM_SPR64, true, false, "libsprvm.so", "splibic (Bionic Runner 独自の CPU)"},
            {ElfInfo.EM_SPR32, false, false, "libsprvm32.so", "SPR32 (Bionic Runner 独自の CPU、32bit)"},
    };
    /** MIPS の n32 (e_flags で見分ける。表は 32bit の MIPS と同じ形なので別に持つ) */
    private static final Object[] MIPS_N32 = {8, false, true, "libqemumipsn32.so", "MIPS (n32)"};
    private static final Object[] MIPS_N32_EL = {8, false, false, "libqemumipsn32el.so", "MIPS (n32、リトルエンディアン)"};

    private static Object[] row(ElfInfo info) {
        if (info.isMipsN32()) return info.bigEndian ? MIPS_N32 : MIPS_N32_EL;
        for (Object[] r : TABLE) {
            if ((Integer) r[0] == info.machine && (Boolean) r[1] == info.is64
                    && (Boolean) r[2] == info.bigEndian) {
                return r;
            }
        }
        return null;
    }

    /** そのプログラムの CPU 用のエミュレータの名前 (lib/ の中)。用意していない CPU なら null */
    private static String tool(ElfInfo info) {
        Object[] r = row(info);
        return r == null ? null : (String) r[3];
    }

    /** その CPU 用のエミュレータを追加機能で入れられるなら、その案内 (無ければ "") */
    static String downloadHint(ElfInfo info) {
        String t = tool(info);
        CpuExtra.Pack pk = t == null ? null : CpuExtra.packOf(t);
        if (pk != null && "arm64-v8a".equals(android.os.Build.SUPPORTED_ABIS[0])) {
            return "\n追加機能 →「CPU エミュレータ」→「" + pk.title + "」を入れると、"
                    + "エミュレータを通して動かせます。";
        }
        if (t == null || CpuPacks.termuxArch() == null) return "";
        for (CpuPacks.Pack p : CpuPacks.ALL) {
            if (p.tool.equals(t)) {
                return "\n追加機能 →「CPU エミュレータ」で " + p.title + " のエミュレータを入れると、"
                        + "エミュレータを通して動かせます (静的リンクか glibc 用のもの)。";
            }
        }
        return "";
    }

    /** そのプログラムの CPU の、人に見せる名前 */
    static String cpuLabel(ElfInfo info) {
        Object[] r = row(info);
        return r == null ? info.machineName() : (String) r[4];
    }

    /** 対応している CPU の一覧 (案内用) */
    static String supportedList() {
        StringBuilder sb = new StringBuilder();
        for (Object[] r : TABLE) sb.append(sb.length() > 0 ? "・" : "").append(r[4]);
        return sb.toString();
    }

    /** そのプログラムの CPU 用の glibc のローダの名前 (案内用) */
    static String glibcLoader(ElfInfo info) {
        return Glibc.loaderName(info.abi());
    }

    /** この端末が直接は実行できず、エミュレータの対象になる CPU のプログラムか */
    static boolean isForeign(ElfInfo info, String[] supportedAbis) {
        return info.isElf() && tool(info) != null && !info.cpuMatches(supportedAbis);
    }

    /** そのプログラム用のエミュレータが入っているか (x86_64 は Box64 でもよい) */
    static boolean available(Context c, ElfInfo info) {
        if (Box64.isX8664(info) && Box64.available(c)) return true;
        return qemuAvailable(c, info);
    }

    /** そのプログラム用の QEMU が入っているか */
    static boolean qemuAvailable(Context c, ElfInfo info) {
        return toolFile(c, tool(info)) != null;
    }

    /** エミュレータの本体。同梱のものが無ければ、追加機能でダウンロードしたもの。どちらも無ければ null */
    static File toolFile(Context c, String t) {
        if (t == null) return null;
        File f = new File(c.getApplicationInfo().nativeLibraryDir, t);
        if (f.isFile()) return f;
        f = CpuExtra.tool(c, t);
        if (f != null) return f;
        f = CpuPacks.tool(c, t);
        return f.isFile() ? f : null;
    }

    /** そのプログラム用の QEMU が、追加機能でダウンロードしたものか */
    private static boolean downloaded(Context c, ElfInfo info) {
        return CpuPacks.isDownloaded(c, toolFile(c, tool(info)));
    }

    /** エミュレータ経由なら実行できるか */
    static boolean supports(Context c, ElfInfo info, String[] supportedAbis) {
        return isForeign(info, supportedAbis) && available(c, info)
                && (info.isSpr64() || (info.isSpr32() && has32Bit())
                    || info.kind == ElfInfo.Kind.STATIC || Glibc.supports(info));
    }

    /** 32bit の Android のプログラムを動かせる端末か (SPR32 は端末の 32bit の bionic を使う) */
    static boolean has32Bit() {
        return android.os.Build.SUPPORTED_32_BIT_ABIS.length > 0 && new File("/system/bin/linker").exists();
    }

    /** エミュレータで動かすプログラムの本体の置き場所 (bin には起動スクリプトを置く) */
    static File binDir(Context c) {
        return new File(c.getFilesDir(), "emu-bin");
    }

    static File libDir(Context c) {
        return new File(new File(c.getFilesDir(), "qemu"), HOST_ABI + "/lib");
    }

    /** QEMU 自身が使うライブラリを展開する (amd64 の Linux 環境から使う)。UI スレッド以外で呼ぶ */
    static void installQemuLibs(Context c) throws IOException {
        Glibc.installAsset(c, "qemu", HOST_ABI, new File(libDir(c), "libglib-2.0.so.0"));
    }

    /** エミュレータのライブラリと、(glibc 用なら) 32bit 用の glibc を展開する。UI スレッド以外で呼ぶ */
    static void ensureInstalled(Context c, ElfInfo info) throws IOException {
        if (info.isSpr()) return; // sprvm・sprvm32 は lib/ にあるものだけで動く
        if (qemuAvailable(c, info) && !downloaded(c, info)) {
            Glibc.installAsset(c, "qemu", HOST_ABI, new File(libDir(c), "libglib-2.0.so.0"));
        }
        if (Glibc.supports(info)) Glibc.ensureInstalled(c, info.abi());
        // x86_64 は Box64 (入っていれば) と、それが使う arm64 用・x86_64 用の glibc も
        if (Box64.isX8664(info) && Box64.available(c)) Box64.ensureInstalled(c);
    }

    /**
     * 登録済みのエミュレータ用プログラムの起動スクリプトを作り直す (Box64 を入れた版に更新したときなど)。
     * 作り直した数を返す。UI スレッド以外で呼ぶ (Box64 の準備で展開をすることがある)
     */
    static int rewriteWrappers(Context c) {
        File[] reals = binDir(c).listFiles();
        if (reals == null) return 0;
        File bin = new File(c.getFilesDir(), "bin");
        int n = 0;
        for (File real : reals) {
            try {
                ElfInfo info = ElfInfo.read(real);
                if (tool(info) == null) continue;
                File wrapper = new File(bin, real.getName());
                if (!wrapper.isFile()) continue;
                String script = wrapperScript(c, info, real);
                String old = new String(Icons.readAll(new java.io.FileInputStream(wrapper)),
                        java.nio.charset.StandardCharsets.UTF_8);
                if (old.equals(script)) continue;
                ensureInstalled(c, info);
                Glibc.writeText(wrapper, script);
                wrapper.setReadable(true, false);
                wrapper.setExecutable(true, false);
                n++;
            } catch (IOException e) {
                // その 1 つは古いまま
            }
        }
        return n;
    }

    /** bin に置く起動スクリプト。登録名をコマンドとして打つと、エミュレータ経由で本体が起動する */
    static String wrapperScript(Context c, ElfInfo info, File realBinary) {
        return "#!/system/bin/sh\n"
                + "# Bionic Runner: エミュレータで動かすプログラムの起動スクリプト (自動生成)\n"
                + launchLines(c, info, realBinary);
    }

    /**
     * 起動スクリプトのうち、エミュレータ経由で本体を起動する部分。
     * LD_LIBRARY_PATH はエミュレータ自身のライブラリ探し用。中で動くプログラムには渡さない
     * (-U で外す)。渡すと、そのプログラムが呼び出す端末のコマンドまで別のライブラリを読んでしまう。
     */
    static String launchLines(Context c, ElfInfo info, File realBinary) {
        String real = MainActivity.sq(realBinary.getAbsolutePath());
        StringBuilder sb = new StringBuilder();
        if (info.isSpr()) {
            // splibic・SPR32: sprvm・sprvm32 が読んで動かす。中のプログラムは端末の bionic をそのまま使う
            if (info.isSpr32()) {
                // sprvm32 は 32bit。読み込ませる補助 (/root・/opt 用の libbrpath) も 32bit 版にする
                sb.append("case \"${LD_PRELOAD:-}\" in *libbrpath.so*)\n")
                        .append("  if [ -e \"$BR_NATIVE/libbrpath32.so\" ]; then export LD_PRELOAD=\"$BR_NATIVE/libbrpath32.so\";"
                                + " else unset LD_PRELOAD; fi;;\n")
                        .append("esac\n");
            }
            return sb.append("V=\"$BR_NATIVE/").append(tool(info)).append("\"\n")
                    .append("if [ ! -x \"$V\" ]; then\n")
                    .append("  echo 'このプログラムは Bionic Runner のコマンドプロンプトから実行してください' >&2\n")
                    .append("  exit 126\n")
                    .append("fi\n")
                    .append("exec \"$V\" ").append(real).append(" \"$@\"\n").toString();
        }
        // x86_64 は、まず Box64 で (使えなければ、下の QEMU へ進む)
        if (Box64.isX8664(info)) sb.append(Box64.launchLines(c, real));
        boolean extra = CpuExtra.tool(c, tool(info)) != null;
        if (extra || downloaded(c, info)) {
            // 追加機能で入れたもの。Android 10 以降は Android のローダに読み込ませる (CpuPacks.runPrefix)。
            // Termux に無い CPU 用 (CpuExtra) は、同梱の QEMU と同じライブラリを使う
            String pre = CpuPacks.runPrefix();
            sb.append("Q=").append(MainActivity.sq(toolFile(c, tool(info)).getAbsolutePath())).append("\n")
                    .append("if [ ! -f \"$Q\" ]; then\n")
                    .append("  echo 'この CPU 用のエミュレータが削除されています。追加機能の「CPU エミュレータ」で入れ直してください' >&2\n")
                    .append("  exit 126\n")
                    .append("fi\n")
                    .append("export LD_LIBRARY_PATH=").append(MainActivity.sq(
                            (extra ? libDir(c) : CpuPacks.libDir(c)).getAbsolutePath()))
                    .append("\n");
            sb.append("R=").append(pre.isEmpty() ? "" : MainActivity.sq(pre)).append("\n");
        } else {
            sb.append("Q=\"$BR_NATIVE/").append(tool(info)).append("\"\n")
                    .append("if [ ! -x \"$Q\" ]; then\n")
                    .append("  echo 'このプログラムは Bionic Runner のコマンドプロンプトから実行してください' >&2\n")
                    .append("  exit 126\n")
                    .append("fi\n")
                    .append("export LD_LIBRARY_PATH=").append(MainActivity.sq(libDir(c).getAbsolutePath()))
                    .append("\nR=\n");
        }
        if (!Glibc.supports(info)) {
            sb.append("exec ${R:+\"$R\"} \"$Q\" -U LD_LIBRARY_PATH ").append(QEMU_PATHS).append(real).append(" \"$@\"\n");
            return sb.toString();
        }
        // glibc 用: 32bit 用の glibc のローダに本体を読み込ませる (Glibc.launchLines と同じ形)。
        // root が無いときは、禁止されたシステムコールで強制終了されないよう補助ライブラリを先に読ませる
        String abi = info.abi();
        String loader = "\"$L/" + Glibc.loaderName(abi) + "\"";
        sb.append("L=").append(MainActivity.sq(Glibc.libDir(c, abi).getAbsolutePath())).append("\n")
                .append("if [ \"$(id -u)\" = 0 ]; then\n")
                .append("  exec ${R:+\"$R\"} \"$Q\" -U LD_LIBRARY_PATH ").append(QEMU_PATHS).append(loader)
                .append(" --library-path \"$L\" ").append(real).append(" \"$@\"\n")
                .append("fi\n")
                .append("exec ${R:+\"$R\"} \"$Q\" -U LD_LIBRARY_PATH ").append(QEMU_PATHS).append(loader)
                .append(" --preload \"$L/libbrshim.so\" --library-path \"$L\" ").append(real)
                .append(" \"$@\"\n");
        return sb.toString();
    }
}
