package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;

/**
 * 同梱のコマンド (br・7z・7zz・yara・curl・wget・busybox など) を、どこからでも呼べる本物のコマンドにする。
 *
 * files/tools/ に、APK の lib/ にある本体 (libbr.so など) を指すシンボリックリンクを置き、
 * その場所を PATH に入れる。シェルの関数や別名 (alias) にしておくと、コマンドプロンプトに直接打った
 * ときは動くが、スクリプトや別のプログラムからは見えない (別のプロセスには引き継がれない) ため。
 *
 * リンクにするのは、root が無いとアプリのデータ領域にあるファイルは実行できないが、リンクの先
 * (APK の lib/) なら実行できるから。lib/ の場所はアプリを更新するたびに変わるので、毎回作り直す。
 */
final class Tools {

    /** {コマンド名, lib/ の中の本体の名前} */
    private static final String[][] LINKS = {
            {"br", "libbr.so"},
            {"7z", "lib7zz.so"},
            {"7zz", "lib7zz.so"},
            {"yara", "libyara.so"},
            // スクリプトの 1 行目 (#!) から呼べるよう、同梱の処理系もコマンドにする
            {"bash", "libbash.so"},
            {"curl", "libcurl.so"},
            // GNU wget (OpenSSL で証明書を確かめる)。証明書の束は cacert.pem (下で作る)
            {"wget", "libwget.so"},
            // BusyBox は「busybox ls」のように使う。ls などの名前でリンクを作ると Android 本来の
            // コマンド (toybox) を隠してしまうので、busybox という名前だけにする
            {"busybox", "libbusybox.so"},
            {"python3", "libmpy.so"},
            {"python", "libmpy.so"},
            {"lua", "liblua.so"},
            {"swift", "libswift.so"},
            // 本物の Swift を入れたあとも、内蔵の小さな Swift の処理系を使うための名前
            {"swiftrun", "libswift.so"},
            {"gorun", "libgorun.so"},
            // Mac のコマンドのプログラム (Mach-O) を動かすローダー。arm64 の端末では Apple シリコン用
            // (Intel Mac 用は、その中から QEMU の上の x86_64 用のローダーに切り替える)。x86_64 の端末では Intel Mac 用
            {"macho", "libmachorun.so"},
    };

    private Tools() {
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "tools");
    }

    /** リンクを作り直し、その場所を返す。作れなかったものは飛ばす (本体が無い CPU 用など) */
    static File install(Context c) {
        File d = dir(c);
        d.mkdirs();
        // root のシェル (別の利用者) からもたどれるようにする
        d.setReadable(true, false);
        d.setExecutable(true, false);
        String lib = c.getApplicationInfo().nativeLibraryDir;
        for (String[] l : LINKS) {
            File link = new File(d, l[0]);
            File target = new File(lib, l[1]);
            link.delete(); // 前の版の lib/ を指したままのリンクを消す
            if (!target.isFile()) continue;
            try {
                android.system.Os.symlink(target.getAbsolutePath(), link.getAbsolutePath());
            } catch (android.system.ErrnoException e) {
                // 作れなかった: そのコマンドは使えないが、ほかは続ける
            }
        }
        try {
            caBundle(d);
        } catch (Exception e) {
            // 作れなかった: wget の https が使えないだけ。ほかは続ける
        }
        return d;
    }

    /** wget (OpenSSL) が読む証明書の束。無いときは null */
    static File caFile(Context c) {
        File f = new File(dir(c), "cacert.pem");
        return f.isFile() && f.length() > 0 ? f : null;
    }

    /**
     * 端末が信頼する CA 証明書 (システムの証明書) を 1 つの PEM ファイルにまとめる。
     * Android の証明書フォルダのファイル名は OpenSSL の今の決まり (ハッシュ値) と違うので、
     * フォルダのままでは OpenSSL が見つけられない。中身はどれも PEM なので、そのままつなげる。
     * 証明書が更新されたとき (数・日付が変わったとき) だけ作り直す
     */
    private static void caBundle(File d) throws java.io.IOException {
        File src = new File("/apex/com.android.conscrypt/cacerts"); // Android 14 からはここが最新
        File[] certs = src.listFiles();
        if (certs == null || certs.length == 0) {
            src = new File("/system/etc/security/cacerts");
            certs = src.listFiles();
        }
        if (certs == null || certs.length == 0) return;
        java.util.Arrays.sort(certs);
        long newest = 0;
        for (File f : certs) newest = Math.max(newest, f.lastModified());
        String stamp = src.getPath() + " " + certs.length + " " + newest;
        File out = new File(d, "cacert.pem");
        File stampFile = new File(d, ".cacert.stamp");
        if (out.isFile() && stampFile.isFile()) {
            byte[] old = java.nio.file.Files.readAllBytes(stampFile.toPath());
            if (new String(old, java.nio.charset.StandardCharsets.UTF_8).equals(stamp)) return;
        }
        StringBuilder sb = new StringBuilder();
        for (File f : certs) {
            if (!f.isFile() || f.length() > 64 * 1024) continue;
            String t = new String(java.nio.file.Files.readAllBytes(f.toPath()),
                    java.nio.charset.StandardCharsets.US_ASCII);
            // 説明の文 (証明書の中身を文字にしたもの) は外し、BEGIN〜END の部分だけを使う
            int a = t.indexOf("-----BEGIN CERTIFICATE-----");
            int b = t.indexOf("-----END CERTIFICATE-----", Math.max(a, 0));
            if (a < 0 || b < 0) continue;
            sb.append(t, a, b + "-----END CERTIFICATE-----".length()).append('\n');
        }
        if (sb.length() == 0) return;
        File tmp = new File(d, ".cacert.pem.tmp");
        java.nio.file.Files.write(tmp.toPath(), sb.toString().getBytes(java.nio.charset.StandardCharsets.US_ASCII));
        tmp.setReadable(true, false); // root のシェルからも読めるように (公開の証明書だけなので問題ない)
        if (!tmp.renameTo(out)) {
            tmp.delete();
            return;
        }
        java.nio.file.Files.write(stampFile.toPath(), stamp.getBytes(java.nio.charset.StandardCharsets.UTF_8));
    }
}
