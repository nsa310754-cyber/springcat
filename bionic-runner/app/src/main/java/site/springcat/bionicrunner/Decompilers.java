package site.springcat.bionicrunner;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.util.Locale;
import java.util.zip.ZipFile;

/**
 * 「ソースコードの復元」(逆コンパイル): 実行の形のファイルから、読めるソースコードの形を作る。
 *
 *   Java (APK・dex・jar・class・分割 APK)  → jadx 1.5.6 で Java のソース (Kotlin のアプリも Java の形になる)
 *   .NET の exe・dll (C#・VB で作ったもの)  → ILSpy (ilspycmd 11.2) で C# のソースとプロジェクト
 *   ネイティブの exe・ELF・.so (C・C++ など) → radare2 6.1 の pdc で、C に近い形の読み物
 *
 * 道具は Linux 環境の「追加機能」から入れる (アプリには同梱しない)。radare2 と Java・.NET の実行環境は
 * Alpine の公式の配布元から apk で (署名を apk が確かめる)。jadx と ILSpy の本体は Maven Central・
 * Google Maven・NuGet から取り、下に書いた SHA-256 と 1 つずつ照合する (合わないものは使わない)。
 *
 * どれも「元のソースそのもの」は戻らない: コメント・変数の名前・書いた形は失われていて、
 * ネイティブのものは C に近いだけで、そのままではコンパイルできない。
 */
final class Decompilers {

    enum Kind {
        JAVA("Java のソース", "APK・dex・jar・class (Android や Java のプログラム)", "jadx"),
        DOTNET("C# のソース", ".NET の exe・dll (C#・VB.NET で作ったもの)", "ilspy"),
        NATIVE("C に近い形 (読み物)", "ネイティブの exe・ELF・.so (C・C++・Rust・Go などで作ったもの)", "radare2");

        final String output, input, addon;

        Kind(String output, String input, String addon) {
            this.output = output;
            this.input = input;
            this.addon = addon;
        }
    }

    private Decompilers() {
    }

    // ------------------------------------------------------------------ 追加機能 (道具の入れ方)

    /** jadx を置く場所 (Linux 環境の中) */
    static final String JADX_DIR = "/opt/jadx";
    static final String ILSPY_DIR = "/opt/ilspy";

    /** jadx 1.5.6 とそれが使う部品 (jadx-cli の実行に要るもの全部)。場所と SHA-256 */
    private static final String[][] JADX_FILES = {
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-cli/1.5.6/jadx-cli-1.5.6.jar",
                    "98006010cf577e90615ad6fd769840a90ba4f91351563c1f08190e727a84f360"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-plugins-tools/1.5.6/jadx-plugins-tools-1.5.6.jar",
                    "526855edaed632ad7597c35fc35669f1edc30dd00949abf88a69b5f2497187c8"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-analysis/1.5.6/jadx-analysis-1.5.6.jar",
                    "daa6247c0e1f41bced5f93c572a8346cd00d3348b4f9e41c1f3ebc9a36ec909b"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-java-convert/1.5.6/jadx-java-convert-1.5.6.jar",
                    "8a15af67ad4c6f1707d70fdae912499cd08f71434d21872ef2eedb85135e04f7"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-smali-input/1.5.6/jadx-smali-input-1.5.6.jar",
                    "b568d47c8cb7daec2fc8b5387623c3e68ebefc4961c4f63c79fb843da49f0ce4"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-xapk-input/1.5.6/jadx-xapk-input-1.5.6.jar",
                    "7140085fc77c338fdf1c3041208b2b2efd813d1ef30fdb065c5441137f52e079"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-apkm-input/1.5.6/jadx-apkm-input-1.5.6.jar",
                    "0974067cce045bd029ddd53e71f1057b20b16da48d07f78ddc72f267aa3338e2"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-apks-input/1.5.6/jadx-apks-input-1.5.6.jar",
                    "effd60416d485111a2caafabe5b3561fba417c00504e378901a6591c5a7fbef2"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-dex-input/1.5.6/jadx-dex-input-1.5.6.jar",
                    "3b6adf6a38a9db2b480a28d8675124907073fb22d691556e96afde12a864c627"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-java-input/1.5.6/jadx-java-input-1.5.6.jar",
                    "66af48ff1fad9febd19f945a8c11a077df99ce1e7f2ec2ffec1a797d06ab7584"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-rename-mappings/1.5.6/jadx-rename-mappings-1.5.6.jar",
                    "c1a314abc00461fa618948f7511fed46289a3511eaff3678565771166ea22033"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-kotlin-metadata/1.5.6/jadx-kotlin-metadata-1.5.6.jar",
                    "11ceb5f417f002d267a4db000f6dc058dfae2dde078e2da693e7e6f731abb058"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-kotlin-source-debug-extension/1.5.6/jadx-kotlin-source-debug-extension-1.5.6.jar",
                    "2ecafe67bbb8f79855b8722690c35484834442c913c1f8f813d17afaab52f798"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-core/1.5.6/jadx-core-1.5.6.jar",
                    "81237e3cc6eff6265643a08fa24caabb1ce614e4ed05daf8cfc18c906229c048"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-app-commons/1.5.6/jadx-app-commons-1.5.6.jar",
                    "55ab4d117feeefc53496fe998b5ee8a7d01efcb67590c63809424522ce670925"},
            {"https://repo1.maven.org/maven2/ch/qos/logback/logback-classic/1.5.38/logback-classic-1.5.38.jar",
                    "afb439c61fa287c9e1925523b13baab03617e724406a389d48b61c2c3e46b700"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-aab-input/1.5.6/jadx-aab-input-1.5.6.jar",
                    "0b57accea3f68074446e8cf3fe4b1a9eaad218080b08423b71f45d06abd1cecb"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-input-api/1.5.6/jadx-input-api-1.5.6.jar",
                    "3fbb2e70c6dcc4f02a39d9185560f779fd1042e053af903eb4b764baf58173ef"},
            {"https://repo1.maven.org/maven2/io/github/skylot/jadx-zip/1.5.6/jadx-zip-1.5.6.jar",
                    "5bd0967715c6502cd5c0a75d732358e9469796d402a928f8852b504cc16f9cef"},
            {"https://repo1.maven.org/maven2/io/github/skylot/raung-disasm/0.1.1/raung-disasm-0.1.1.jar",
                    "f26401bc7159c301ebfd818699ea104d3affba79d2397e882d0fba29bcfbd2f3"},
            {"https://repo1.maven.org/maven2/io/github/skylot/raung-common/0.1.1/raung-common-0.1.1.jar",
                    "6edf3a349db9fdebb5fbb67560be1f70497666c350ec3eaf54d7fcb00de7a481"},
            {"https://repo1.maven.org/maven2/org/slf4j/slf4j-api/2.0.18/slf4j-api-2.0.18.jar",
                    "44508fd1576500688c790b190acdd16fec4f8c79a3e0b900afd70503cf055f55"},
            {"https://repo1.maven.org/maven2/org/jcommander/jcommander/2.0/jcommander-2.0.jar",
                    "62fc1edc0ac44b033d70698443750e36ffeb87386cb1d7b294b0ea34384e122c"},
            {"https://repo1.maven.org/maven2/com/google/code/gson/gson/2.14.0/gson-2.14.0.jar",
                    "2cbd119bf1961c28788310963dc80ba65f58cdeec1dd139c8bdb1240faa2c36f"},
            {"https://repo1.maven.org/maven2/commons-io/commons-io/2.22.0/commons-io-2.22.0.jar",
                    "2b9a7b1f726fb86216dbd2c8321eabe0221dbd5b1be81c18e1cb53811b104758"},
            {"https://repo1.maven.org/maven2/io/get-coursier/util/directories-jni/0.1.4/directories-jni-0.1.4.jar",
                    "d42a03703e94c17518ef0c36a295a4aef03e977b5b4d8d7c276fe4ab17387c76"},
            {"https://repo1.maven.org/maven2/ch/qos/logback/logback-core/1.5.38/logback-core-1.5.38.jar",
                    "a855a0fc97b1d06f4efb1c3bba5ebd0eb508d8b58e68e89e4bbc23a85135c883"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/smali/smali-baksmali/3.0.9/smali-baksmali-3.0.9.jar",
                    "e7d0166945565a87f3997d1aea8779202dbb6cb0585a39ee20bab8a2f5ba87f6"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/smali/smali/3.0.9/smali-3.0.9.jar",
                    "98e917b1b1e4f5aa48e74c97fee786645725e9b79e9842e3d7e50f65896553f1"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/smali/smali-util/3.0.9/smali-util-3.0.9.jar",
                    "4673762894ba4156081fc5c642f74d6e78aef8b1a9c7702d691e3171d8cc1153"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/smali/smali-dexlib2/3.0.9/smali-dexlib2-3.0.9.jar",
                    "8b547506f62f91d74b70f4beb4989b99e1ff61fc50b2525e9796ca35f0a351dc"},
            {"https://repo1.maven.org/maven2/com/google/guava/guava/33.6.0-jre/guava-33.6.0-jre.jar",
                    "dc573e1fca4fd5454f4a5fd3d7da2df03002876a4175bafc14a95980dd7713b3"},
            {"https://repo1.maven.org/maven2/com/google/errorprone/error_prone_annotations/2.48.0/error_prone_annotations-2.48.0.jar",
                    "b49c5c958316ed67a09c699dda9aa749caf434d51d863dea599ef36a49b9c855"},
            {"https://repo1.maven.org/maven2/com/jakewharton/android/repackaged/dalvik-dx/16.0.1/dalvik-dx-16.0.1.jar",
                    "1e4b645628e3bdb097b5331d669e177ef235a551582a8c646dbe36865e541907"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/r8/9.1.31/r8-9.1.31.jar",
                    "3b4de3053885da105e39c15212261d22653d6d1b5eb92323dd04ae913cc8286f"},
            {"https://repo1.maven.org/maven2/org/ow2/asm/asm/9.10.1/asm-9.10.1.jar",
                    "ed825d10ab1399c8c0cb669e688cf0c8c82629b4c8399b58352b68e92ca10fcb"},
            {"https://repo1.maven.org/maven2/net/fabricmc/mapping-io/0.8.0/mapping-io-0.8.0.jar",
                    "cf137c7f9049a8d4c0ada8e765180462bf1cda42172300821229ac2d46b6548c"},
            {"https://repo1.maven.org/maven2/org/jetbrains/kotlin/kotlin-reflect/2.3.10/kotlin-reflect-2.3.10.jar",
                    "10b4a1b5e3957efe90f474bd04a747249a259b2615a6f0504507d323c2be350b"},
            {"https://repo1.maven.org/maven2/org/jetbrains/kotlin/kotlin-metadata-jvm/2.3.10/kotlin-metadata-jvm-2.3.10.jar",
                    "c1df5bc6530b4c744b13788dbf8540a469898fdfbcde6abca9119184f5d3707c"},
            {"https://repo1.maven.org/maven2/org/jetbrains/kotlin/kotlin-stdlib/2.3.10/kotlin-stdlib-2.3.10.jar",
                    "f61662c6d3a2f8ef5bd34362a02d877772c39f393cd394feb259dfaf7f4d8437"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/build/aapt2-proto/9.2.1-15009934/aapt2-proto-9.2.1-15009934.jar",
                    "2335bab7fd8269ee98d3843410c4a5553d31dd71f9a22f49b21a676d3139c882"},
            {"https://repo1.maven.org/maven2/com/google/protobuf/protobuf-java/3.25.5/protobuf-java-3.25.5.jar",
                    "8540247fad9e06baefa8fb45eb313802d019f485f14300e0f9d6b556ed88e753"},
            {"https://dl.google.com/dl/android/maven2/com/android/tools/build/bundletool/1.18.3/bundletool-1.18.3.jar",
                    "ccad18514fd97db010856b2bbed40f481f8ba9349368c97ae54d72e3567d0171"},
            {"https://repo1.maven.org/maven2/io/get-coursier/jniutils/windows-jni-utils/0.3.3/windows-jni-utils-0.3.3.jar",
                    "ab68efcf162355e20007b238d8108b7ffec0c06b467ee44cbb44ec3f8ac3a7e6"},
            {"https://repo1.maven.org/maven2/io/get-coursier/util/directories/0.1.4/directories-0.1.4.jar",
                    "8fcced97ce6a4126841bbfe3fd1905c0857df17a8261606477ded16404ecb218"},
            {"https://repo1.maven.org/maven2/com/google/guava/failureaccess/1.0.3/failureaccess-1.0.3.jar",
                    "cbfc3906b19b8f55dd7cfd6dfe0aa4532e834250d7f080bd8d211a3e246b59cb"},
            {"https://repo1.maven.org/maven2/com/google/guava/listenablefuture/9999.0-empty-to-avoid-conflict-with-guava/listenablefuture-9999.0-empty-to-avoid-conflict-with-guava.jar",
                    "b372a037d4230aa57fbeffdef30fd6123f9c0c2db85d0aced00c91b974f33f99"},
            {"https://repo1.maven.org/maven2/org/jspecify/jspecify/1.0.0/jspecify-1.0.0.jar",
                    "1fad6e6be7557781e4d33729d49ae1cdc8fdda6fe477bb0cc68ce351eafdfbab"},
            {"https://repo1.maven.org/maven2/com/google/j2objc/j2objc-annotations/3.1/j2objc-annotations-3.1.jar",
                    "84d3a150518485f8140ea99b8a985656749629f6433c92b80c75b36aba3b099b"},
            {"https://repo1.maven.org/maven2/org/antlr/antlr/3.5.2/antlr-3.5.2.jar",
                    "5ac36c2acfb0a0f3d37dafe20b5b570f2643e2d000c648d44503c2738be643df"},
            {"https://repo1.maven.org/maven2/org/antlr/ST4/4.0.8/ST4-4.0.8.jar",
                    "58caabc40c9f74b0b5993fd868e0f64a50c0759094e6a251aaafad98edfc7a3b"},
            {"https://repo1.maven.org/maven2/org/antlr/antlr-runtime/3.5.2/antlr-runtime-3.5.2.jar",
                    "ce3fc8ecb10f39e9a3cddcbb2ce350d272d9cd3d0b1e18e6fe73c3b9389c8734"},
            {"https://repo1.maven.org/maven2/org/antlr/stringtemplate/3.2.1/stringtemplate-3.2.1.jar",
                    "f66ce72e965e5301cb0f020e54d2ba6ad76feb91b3cbfc30dbbf00c06a6df6d7"},
            {"https://repo1.maven.org/maven2/org/jetbrains/annotations/13.0/annotations-13.0.jar",
                    "ace2a10dc8e2d5fd34925ecac03e4988b2c0f851650c94b8cef49ba1bd111478"},
            {"https://repo1.maven.org/maven2/javax/inject/javax.inject/1/javax.inject-1.jar",
                    "91c77044a50c481636c32d916fd89c9118a72195390452c81065080f957de7ff"},
            {"https://repo1.maven.org/maven2/com/google/code/findbugs/jsr305/3.0.2/jsr305-3.0.2.jar",
                    "766ad2a0783f2687962c8ad74ceecc38a28b9f72a2d085ee438b7813e928d0c7"},
            {"https://repo1.maven.org/maven2/antlr/antlr/2.7.7/antlr-2.7.7.jar",
                    "88fbda4b912596b9f56e8e12e580cc954bacfb51776ecfddd3e18fc1cf56dc4c"}
    };

    /** ILSpy のコマンド版 (ilspycmd 11.2.0。.NET 10 で動く「any」の版) */
    private static final String ILSPY_URL =
            "https://api.nuget.org/v3-flatcontainer/ilspycmd.any/11.2.0.10050/ilspycmd.any.11.2.0.10050.nupkg";
    private static final String ILSPY_SHA256 = "d4015f1c63aa2211c1c692321ecc28f3c241ae586d441f50c5ac50383ad00388";

    /** 取ってきて、SHA-256 を照合する関数 (合わなければ消して止まる) */
    private static final String DL = "br_dl() { curl -fL --retry 3 -o \"$3\" \"$1\" && "
            + "if ! echo \"$2  $3\" | sha256sum -c - >/dev/null; then echo \"SHA-256 が合いません: $1\" >&2; "
            + "rm -f \"$3\"; return 1; fi; }";

    static String jadxInstall() {
        StringBuilder sb = new StringBuilder();
        sb.append(DL).append("\nrm -rf ").append(JADX_DIR).append(".new && mkdir -p ").append(JADX_DIR).append(".new/lib\n")
                .append("echo '>>> jadx の部品を取ってきて、SHA-256 を照合します (").append(JADX_FILES.length).append(" 個)'\n");
        for (String[] f : JADX_FILES) {
            String name = f[0].substring(f[0].lastIndexOf('/') + 1);
            sb.append("br_dl '").append(f[0]).append("' ").append(f[1]).append(" ").append(JADX_DIR)
                    .append(".new/lib/").append(name).append("\n");
        }
        sb.append("rm -rf ").append(JADX_DIR).append(" && mv ").append(JADX_DIR).append(".new ").append(JADX_DIR).append("\n")
                .append("mkdir -p /usr/local/bin && printf '%s\\n' '#!/bin/sh' "
                        + "'exec java -XX:MaxRAMPercentage=45 -cp \"" + JADX_DIR + "/lib/*\" jadx.cli.JadxCLI \"$@\"' "
                        + "> /usr/local/bin/jadx && chmod 755 /usr/local/bin/jadx");
        return sb.toString();
    }

    static String ilspyInstall() {
        return DL + "\nrm -rf " + ILSPY_DIR + " /tmp/ilspy.nupkg && mkdir -p " + ILSPY_DIR + "\n"
                + "echo '>>> ILSpy (ilspycmd) を取ってきて、SHA-256 を照合します'\n"
                + "br_dl '" + ILSPY_URL + "' " + ILSPY_SHA256 + " /tmp/ilspy.nupkg\n"
                + "unzip -q -o /tmp/ilspy.nupkg 'tools/net10.0/any/*' -d /tmp/ilspy.x && mv /tmp/ilspy.x/tools/net10.0/any/* "
                + ILSPY_DIR + "/ && rm -rf /tmp/ilspy.x /tmp/ilspy.nupkg\n"
                // .NET が使った情報を送る仕組み (テレメトリ) を切って起動する
                + "mkdir -p /usr/local/bin && printf '%s\\n' '#!/bin/sh' "
                + "'export DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1' "
                + "'exec /usr/bin/dotnet " + ILSPY_DIR + "/ilspycmd.dll \"$@\"' > /usr/local/bin/ilspycmd "
                + "&& chmod 755 /usr/local/bin/ilspycmd";
    }

    // ------------------------------------------------------------------ 見分け

    /** ファイルの中身 (と名前) から、どの道具で復元するか決める。復元できない形なら null */
    static Kind kind(File f, String name) {
        String n = name.toLowerCase(Locale.ROOT);
        byte[] h = head(f, 64);
        if (h.length >= 4 && h[0] == 'd' && h[1] == 'e' && h[2] == 'x' && h[3] == '\n') return Kind.JAVA;
        if (h.length >= 4 && (h[0] & 255) == 0xCA && (h[1] & 255) == 0xFE && (h[2] & 255) == 0xBA && (h[3] & 255) == 0xBE
                && n.endsWith(".class")) {
            return Kind.JAVA;
        }
        if (h.length >= 4 && h[0] == 'P' && h[1] == 'K') {
            if (n.endsWith(".apk") || n.endsWith(".apks") || n.endsWith(".xapk") || n.endsWith(".apkm")
                    || n.endsWith(".aab") || n.endsWith(".jar")) {
                return Kind.JAVA;
            }
            try (ZipFile z = new ZipFile(f)) {
                if (z.getEntry("AndroidManifest.xml") != null || z.getEntry("classes.dex") != null
                        || z.getEntry("META-INF/MANIFEST.MF") != null) {
                    return Kind.JAVA;
                }
            } catch (IOException ignored) {
                // zip ではない
            }
            return null;
        }
        if (h.length >= 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') return Kind.NATIVE;
        if (h.length >= 2 && h[0] == 'M' && h[1] == 'Z') return isDotNet(f) ? Kind.DOTNET : Kind.NATIVE;
        // Mach-O (macOS のプログラム)
        if (h.length >= 4) {
            int m = ((h[0] & 255) << 24) | ((h[1] & 255) << 16) | ((h[2] & 255) << 8) | (h[3] & 255);
            if (m == 0xFEEDFACE || m == 0xFEEDFACF || m == 0xCEFAEDFE || m == 0xCFFAEDFE) return Kind.NATIVE;
        }
        return null;
    }

    /** PE で、.NET の見出し (CLI ヘッダー。データディレクトリの 15 番目) があるか */
    static boolean isDotNet(File f) {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            if (raf.length() < 0x40) return false;
            raf.seek(0x3c);
            long pe = Integer.reverseBytes(raf.readInt()) & 0xffffffffL;
            if (pe + 24 + 0x70 + 15 * 8 > raf.length()) return false;
            raf.seek(pe);
            if (Integer.reverseBytes(raf.readInt()) != 0x00004550) return false;
            long opt = pe + 24;
            raf.seek(opt);
            int magic = Short.reverseBytes(raf.readShort()) & 0xffff;
            long dirs = opt + (magic == 0x20b ? 112 : 96);
            raf.seek(opt + (magic == 0x20b ? 108 : 92));
            long count = Integer.reverseBytes(raf.readInt()) & 0xffffffffL;
            if (count < 15) return false;
            raf.seek(dirs + 14 * 8);
            long rva = Integer.reverseBytes(raf.readInt()) & 0xffffffffL;
            long size = Integer.reverseBytes(raf.readInt()) & 0xffffffffL;
            return rva != 0 && size != 0;
        } catch (IOException e) {
            return false;
        }
    }

    // ------------------------------------------------------------------ 動かすコマンド

    /** Linux 環境の中で動かすコマンド (in は入力のファイル、out は出力のフォルダ。どちらも中から見た場所) */
    static String command(Kind k, String in, String out, String baseName) {
        String q = MainActivity.sq(in), o = MainActivity.sq(out);
        switch (k) {
            case JAVA:
                // 失敗したクラスがあっても、ほかは出す (直せなかったところは、元の命令の形で残す)
                return "jadx -j 2 --show-bad-code -d " + o + " " + q + "; ls " + o + " >/dev/null 2>&1";
            case DOTNET:
                return "ilspycmd -p -o " + o + " " + q;
            case NATIVE:
            default: {
                String c = MainActivity.sq(out + "/" + baseName + ".c");
                String info = MainActivity.sq(out + "/" + baseName + ".情報.txt");
                return "mkdir -p " + o
                        + " && { echo '/* radare2 の pdc で作った「C に近い形」の読み物です。元のソースではありません。'; "
                        + "echo '   関数の名前が無いものは fcn.番地 になります。そのままではコンパイルできません。 */'; echo; } > " + c
                        + " && echo '>>> 関数を調べています (大きいファイルは時間がかかります)'"
                        + " && r2 -q -e scr.color=0 -e asm.bytes=false -e bin.relocs.apply=true -e scr.interactive=false"
                        + " -c 'aaa' -c 'pdc @@F' " + q + " >> " + c
                        + " && r2 -q -e scr.color=0 -e scr.interactive=false -c 'iI' -c 'echo' -c 'echo [取り込む関数]' -c 'ii'"
                        + " -c 'echo' -c 'echo [外に見せる関数]' -c 'iE' -c 'echo' -c 'echo [文字列]' -c 'iz' "
                        + q + " > " + info;
            }
        }
    }

    // ------------------------------------------------------------------ 道具

    private static byte[] head(File f, int n) {
        byte[] b = new byte[n];
        try (InputStream in = new FileInputStream(f)) {
            int got = 0;
            while (got < n) {
                int r = in.read(b, got, n - got);
                if (r < 0) break;
                got += r;
            }
            if (got == n) return b;
            byte[] s = new byte[got];
            System.arraycopy(b, 0, s, 0, got);
            return s;
        } catch (IOException e) {
            return new byte[0];
        }
    }
}
