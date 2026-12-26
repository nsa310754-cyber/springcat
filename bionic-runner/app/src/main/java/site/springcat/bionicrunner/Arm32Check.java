package site.springcat.bionicrunner;

import android.content.Context;
import android.os.Build;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/**
 * 「32bit のアプリ (APK) を入れられるか」を調べる。最近の端末の多くは 32bit のアプリを入れられない。
 * 入れるのに要るものは 3 つで、どれが欠けているかで、できることが変わる:
 * <ol>
 *   <li>CPU が 32bit の命令 (AArch32) を持っていること。Cortex-X2・A715・X3・A520・A720 などの新しいコアは
 *       持っていない。CPU に無ければ、ブートローダーを解除しても、どうやっても動かない</li>
 *   <li>kernel が 32bit のプログラムに対応していること (CONFIG_COMPAT)</li>
 *   <li>Android に 32bit の部品 (/system/lib・32bit の zygote) が入っていること</li>
 * </ol>
 * 1 と 2 は、小さな 32bit のプログラム (lib/arm64-v8a/libarm32check.so、native/arm32check.S) を実際に
 * 動かして確かめる。2 と 3 は、ブートローダーを解除して、それを含む kernel・ROM を入れれば足せることがある
 * (端末ごとに違う)。このアプリは、システムを書き換えることはしない (起動しなくなるおそれがあるため)。
 */
final class Arm32Check {

    private Arm32Check() {
    }

    /** コアの番号 (CPU implementer と CPU part) → {名前, 32bit の命令があるか ("yes"/"no")} */
    private static final Map<String, String[]> CORES = new LinkedHashMap<>();

    static {
        // Arm の設計 (implementer 0x41)
        core("0x41", "0xd03", "Cortex-A53", true);
        core("0x41", "0xd04", "Cortex-A35", true);
        core("0x41", "0xd05", "Cortex-A55", true);
        core("0x41", "0xd07", "Cortex-A57", true);
        core("0x41", "0xd08", "Cortex-A72", true);
        core("0x41", "0xd09", "Cortex-A73", true);
        core("0x41", "0xd0a", "Cortex-A75", true);
        core("0x41", "0xd0b", "Cortex-A76", true);
        core("0x41", "0xd0d", "Cortex-A77", true);
        core("0x41", "0xd41", "Cortex-A78", true);
        core("0x41", "0xd44", "Cortex-X1", true);
        core("0x41", "0xd46", "Cortex-A510", true);
        core("0x41", "0xd47", "Cortex-A710", true);
        core("0x41", "0xd48", "Cortex-X2", false);
        core("0x41", "0xd4d", "Cortex-A715", false);
        core("0x41", "0xd4e", "Cortex-X3", false);
        core("0x41", "0xd80", "Cortex-A520", false);
        core("0x41", "0xd81", "Cortex-A720", false);
        core("0x41", "0xd82", "Cortex-X4", false);
        core("0x41", "0xd85", "Cortex-X925", false);
        core("0x41", "0xd87", "Cortex-A725", false);
        // Qualcomm の Kryo (中身は Arm のコア)
        core("0x51", "0x800", "Kryo 2xx Gold", true);
        core("0x51", "0x801", "Kryo 2xx Silver", true);
        core("0x51", "0x802", "Kryo 3xx/4xx Gold", true);
        core("0x51", "0x803", "Kryo 3xx/4xx Silver", true);
        core("0x51", "0x804", "Kryo 4xx Gold", true);
        core("0x51", "0x805", "Kryo 4xx/5xx Silver", true);
        core("0x51", "0x001", "Oryon", false);
    }

    private static void core(String impl, String part, String name, boolean aarch32) {
        CORES.put(impl + "/" + part, new String[]{name, aarch32 ? "yes" : "no"});
    }

    /** 調べた結果の文章。UI スレッド以外で呼ぶ (プログラムを実行するため) */
    static String report(Context c) {
        StringBuilder sb = new StringBuilder();
        String[] abi32 = Build.SUPPORTED_32_BIT_ABIS;
        boolean androidSays = abi32.length > 0;
        int run = runTest(c);
        boolean linker = new File("/system/bin/linker").exists();
        boolean libc32 = new File("/system/lib/libc.so").exists();
        String zygote = prop("ro.zygote");

        if (androidSays) {
            sb.append("✔ この端末は、32bit のアプリ (APK) をそのまま入れられます (")
                    .append(String.join("・", abi32)).append(")。\n\n");
        } else if (run == 1) {
            sb.append("△ CPU と kernel は 32bit のプログラムを動かせますが、Android に 32bit の部品が入っていないので、"
                    + "32bit のアプリは入れられません。\n"
                    + "ブートローダーを解除して、32bit の部品を含む ROM (その端末用のカスタム ROM など) を入れれば、"
                    + "入れられるようになることがあります。端末ごとにやり方が違い、間違えると起動しなくなる"
                    + "おそれがあります (このアプリはシステムを書き換えません)。\n\n");
        } else if (run == 0) {
            sb.append("✖ この端末では、32bit のプログラムそのものが動きません (試しに動かしたら断られました)。\n");
            Boolean cpu = cpuHas32();
            if (Boolean.FALSE.equals(cpu)) {
                sb.append("CPU に 32bit の命令が無いコアがあるためです。これは部品 (CPU) の作りなので、"
                        + "ブートローダーを解除しても、32bit のアプリは動かせません。\n");
            } else if (Boolean.TRUE.equals(cpu)) {
                sb.append("CPU は 32bit の命令を持っているので、kernel が対応していないためと考えられます。"
                        + "ブートローダーを解除して、32bit に対応した kernel と、32bit の部品を含む ROM を入れれば、"
                        + "動くようになることがあります (端末ごとに違い、間違えると起動しなくなるおそれがあります)。\n");
            } else {
                sb.append("CPU が 32bit の命令を持っているかは、下の表から分かりませんでした。"
                        + "CPU に無ければ、ブートローダーを解除しても動かせません。\n");
            }
            sb.append('\n');
        } else {
            sb.append("? 試しのプログラムを動かせなかったため、はっきりとは分かりませんでした。\n\n");
        }
        sb.append("32bit のプログラムの試し: ").append(run == 1 ? "動いた" : run == 0 ? "断られた" : "確かめられない").append('\n');
        sb.append("Android の 32bit 対応 (ABI): ").append(androidSays ? String.join("・", abi32) : "なし").append('\n');
        sb.append("32bit のローダ (/system/bin/linker): ").append(linker ? "ある" : "ない").append('\n');
        sb.append("32bit の libc (/system/lib/libc.so): ").append(libc32 ? "ある" : "ない").append('\n');
        sb.append("zygote: ").append(zygote.isEmpty() ? "?" : zygote)
                .append(zygote.contains("_32") || zygote.equals("zygote32") ? " (32bit あり)" : " (64bit だけ)")
                .append('\n');
        sb.append("CPU のコア:\n").append(coreList());
        sb.append("\n32bit の Linux のプログラム (アプリではないもの) は、アプリ同梱の QEMU で、"
                + "どの端末でも動かせます (エクスプローラーで長押し →「実行ファイル」)。");
        return sb.toString();
    }

    /** 試しのプログラムを動かす。1 = 動いた、0 = 断られた (Exec format error など)、-1 = 確かめられない */
    private static int runTest(Context c) {
        File f = new File(c.getApplicationInfo().nativeLibraryDir, "libarm32check.so");
        if (!f.isFile()) return -1;
        try {
            Process p = new ProcessBuilder(f.getAbsolutePath()).redirectErrorStream(true).start();
            p.getOutputStream().close();
            if (!p.waitFor(10, TimeUnit.SECONDS)) {
                p.destroy();
                return -1;
            }
            return p.exitValue() == 42 ? 1 : 0;
        } catch (IOException e) {
            // 32bit に対応していなければ、ここで「Exec format error」などになる
            return 0;
        } catch (InterruptedException e) {
            return -1;
        }
    }

    private static String prop(String name) {
        try {
            Process p = new ProcessBuilder("/system/bin/getprop", name).redirectErrorStream(true).start();
            p.getOutputStream().close();
            String s;
            try (InputStream in = p.getInputStream()) {
                s = new String(Icons.readAll(in), StandardCharsets.UTF_8).trim();
            }
            p.waitFor(5, TimeUnit.SECONDS);
            return s;
        } catch (IOException | InterruptedException e) {
            return "";
        }
    }

    /** /proc/cpuinfo のコアの番号 (implementer/part) → 数 */
    private static Map<String, Integer> cores() {
        Map<String, Integer> m = new LinkedHashMap<>();
        String text;
        try (InputStream in = new FileInputStream("/proc/cpuinfo")) {
            text = new String(Icons.readAll(in), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return m;
        }
        String impl = null;
        for (String line : text.split("\n")) {
            int colon = line.indexOf(':');
            if (colon < 0) continue;
            String k = line.substring(0, colon).trim(), v = line.substring(colon + 1).trim().toLowerCase(Locale.ROOT);
            if (k.equals("CPU implementer")) impl = v;
            else if (k.equals("CPU part") && impl != null) {
                String key = impl + "/" + v;
                Integer n = m.get(key);
                m.put(key, n == null ? 1 : n + 1);
                impl = null;
            }
        }
        return m;
    }

    /** すべてのコアが 32bit の命令を持つなら真、持たないコアがあれば偽、分からなければ null */
    private static Boolean cpuHas32() {
        Map<String, Integer> m = cores();
        if (m.isEmpty()) return null;
        boolean unknown = false;
        for (String k : m.keySet()) {
            String[] e = CORES.get(k);
            if (e == null) unknown = true;
            else if (e[1].equals("no")) return false;
        }
        return unknown ? null : true;
    }

    private static String coreList() {
        Map<String, Integer> m = cores();
        if (m.isEmpty()) return "  (読めませんでした)\n";
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, Integer> e : m.entrySet()) {
            String[] info = CORES.get(e.getKey());
            sb.append("  ").append(info == null ? "不明なコア (" + e.getKey() + ")" : info[0])
                    .append(" × ").append(e.getValue()).append(": 32bit の命令 ")
                    .append(info == null ? "?" : info[1].equals("yes") ? "あり" : "なし").append('\n');
        }
        return sb.toString();
    }
}
