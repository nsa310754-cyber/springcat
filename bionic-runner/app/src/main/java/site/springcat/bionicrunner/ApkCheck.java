package site.springcat.bionicrunner;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.content.pm.Signature;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * 「実行ファイル」から選んだ APK を、インストールの前に調べる。調べるのは端末の中だけで、どこにも送らない。
 *
 *   - アプリの名前・パッケージ名・版・署名 (発行元)・求める権限 (注意が必要なものを目立たせる)
 *   - 同じアプリが同じ署名で入っていれば「認識済み (同じ発行元の更新)」とみなす
 *   - 中の実行できる部分 (classes.dex・lib の .so・スクリプト) を取り出し、ほかのファイルと同じ検査
 *     (危険な操作の記述・YARA ルール) をする。APK 全体はウイルスの定義 (ClamAV のハッシュ値) とも照合する
 */
final class ApkCheck {

    static final class Info {
        String label = "";
        String packageName = "";
        String versionName = "";
        long versionCode;
        /** 署名の証明書の持ち主の名前 (CN や O)。読めなければ空 */
        String signer = "";
        /** 署名の証明書の SHA-256 (16 進) */
        String signerSha256 = "";
        /** 求める権限 (短い名前) */
        final List<String> permissions = new ArrayList<>();
        /** そのうち注意が必要なもの (説明付き) */
        final List<String> risky = new ArrayList<>();
        /** 求める権限 (完全な名前。スコアの計算に使う) */
        final Set<String> fullPermissions = new HashSet<>();
        /** 署名が無い (読めない) */
        boolean unsigned;
        /** 開発用の署名 (Android Debug) */
        boolean debugSigned;
        /** 同じパッケージが同じ署名で入っている (同じ発行元の更新) */
        boolean sameSignerInstalled;
        /** 同じパッケージが入っているが署名が違う (別の発行元。インストールは失敗する) */
        boolean otherSignerInstalled;
        String installedVersion = "";
        /** 端末管理 (デバイス管理アプリ) になろうとする (BIND_DEVICE_ADMIN の受け手がある) */
        boolean deviceAdmin;
        /** 端末管理で求める力 (wipe-data など、device_admin の XML の uses-policies) */
        final List<String> adminPolicies = new ArrayList<>();
        /** 端末の持ち主 (Device Owner)・仕事用のプロファイルの管理になろうとする */
        boolean deviceOwner;
        /** root の記述 ({@link #rootScan})。それぞれ「場所: 見つかった文字」 */
        final List<String> rootUse = new ArrayList<>(), rootExploit = new ArrayList<>(), rootCheck = new ArrayList<>(),
                remount = new ArrayList<>();
        /** Bionic Runner の擬似 root を求める記述 (PSEUDO_SU のインテント) */
        final List<String> pseudoUse = new ArrayList<>();
        /** 同じパッケージ名のアプリに、もう擬似 root を許可している */
        boolean pseudoAllowed;
    }

    /** 注意が必要な権限と、その説明 */
    private static final String[][] RISKY = {
            {"android.permission.BIND_ACCESSIBILITY_SERVICE", "画面の内容を読み、ほかのアプリを操作できる (ユーザー補助)"},
            {"android.permission.BIND_DEVICE_ADMIN", "端末の管理 (画面のロック・データの消去など)"},
            {"android.permission.BIND_NOTIFICATION_LISTENER_SERVICE", "すべての通知を読める"},
            {"android.permission.SEND_SMS", "SMS を送る (有料の宛先へ送られることがある)"},
            {"android.permission.READ_SMS", "SMS を読む (認証コードを含む)"},
            {"android.permission.RECEIVE_SMS", "届いた SMS を受け取る"},
            {"android.permission.READ_CALL_LOG", "通話の記録を読む"},
            {"android.permission.CALL_PHONE", "電話をかける"},
            {"android.permission.READ_CONTACTS", "連絡先を読む"},
            {"android.permission.RECORD_AUDIO", "マイクで録音する"},
            {"android.permission.CAMERA", "カメラで撮影する"},
            {"android.permission.ACCESS_FINE_LOCATION", "正確な位置情報"},
            {"android.permission.ACCESS_BACKGROUND_LOCATION", "使っていないときも位置情報を取る"},
            {"android.permission.READ_PHONE_STATE", "電話番号や端末の識別番号を読む"},
            {"android.permission.SYSTEM_ALERT_WINDOW", "ほかのアプリの上に重ねて表示する"},
            {"android.permission.REQUEST_INSTALL_PACKAGES", "ほかのアプリをインストールする"},
            {"android.permission.MANAGE_EXTERNAL_STORAGE", "すべてのファイルの読み書き"},
            {"android.permission.QUERY_ALL_PACKAGES", "入っているアプリの一覧を読む"},
    };

    private ApkCheck() {
    }

    // ------------------------------------------------------------------ リスクのスコア

    /**
     * 権限などから見た「注意の度合い」。危険と決まるわけではなく (カメラのアプリはカメラを、電話のアプリは電話の
     * 権限を使う)、どれだけ多くのことができるアプリかの目安。0〜100 で、高いほど注意が要る
     */
    static final class Score {
        int points;
        /** 理由 (「・ユーザー補助 +25」など) */
        final List<String> reasons = new ArrayList<>();
        /** ウイルスの定義に一致した (決まって危険) */
        boolean virus;

        String level() {
            if (virus) return "🔴 危険 (ウイルスの定義に一致)";
            if (points >= 70) return "🔴 とても高い";
            if (points >= 40) return "🟠 高い";
            if (points >= 15) return "🟡 中くらい";
            return "🟢 低い";
        }

        /** 確認の画面に出す文 */
        String text() {
            StringBuilder sb = new StringBuilder("リスクのスコア: ").append(points).append(" / 100  ").append(level());
            if (reasons.isEmpty()) {
                sb.append("\n(注意が必要な権限はありません)");
            } else {
                sb.append("\n理由:");
                for (String r : reasons) sb.append("\n・").append(r);
            }
            sb.append("\n※ スコアは権限などから見た目安で、高くても危険とは限りません。そのアプリに本当に必要な権限か"
                    + "を考えて決めてください");
            return sb.toString();
        }
    }

    /** {権限, 点, 説明} */
    private static final Object[][] WEIGHTS = {
            {"android.permission.BIND_ACCESSIBILITY_SERVICE", 25, "ユーザー補助 (画面を読み、ほかのアプリを操作できる)"},
            {"android.permission.BIND_DEVICE_ADMIN", 25, "端末の管理 (ロック・データの消去)"},
            {"android.permission.WRITE_SECURE_SETTINGS", 15, "安全に関わるシステムの設定を変える"},
            {"android.permission.BIND_NOTIFICATION_LISTENER_SERVICE", 15, "すべての通知を読む"},
            {"android.permission.SEND_SMS", 20, "SMS を送る"},
            {"android.permission.READ_SMS", 15, "SMS を読む"},
            {"android.permission.RECEIVE_SMS", 10, "届いた SMS を受け取る"},
            {"android.permission.REQUEST_INSTALL_PACKAGES", 12, "ほかのアプリをインストールする"},
            {"android.permission.READ_CALL_LOG", 10, "通話の記録を読む"},
            {"android.permission.CALL_PHONE", 10, "電話をかける"},
            {"android.permission.SYSTEM_ALERT_WINDOW", 10, "ほかのアプリの上に重ねて表示する"},
            {"android.permission.ACCESS_BACKGROUND_LOCATION", 10, "使っていないときも位置情報を取る"},
            {"android.permission.MANAGE_EXTERNAL_STORAGE", 10, "すべてのファイルの読み書き"},
            {"android.permission.BIND_VPN_SERVICE", 10, "VPN (通信をすべて通す)"},
            {"android.permission.READ_CONTACTS", 8, "連絡先を読む"},
            {"android.permission.RECORD_AUDIO", 8, "マイクで録音する"},
            {"android.permission.PACKAGE_USAGE_STATS", 8, "アプリの使い方の記録を読む"},
            {"android.permission.CAMERA", 5, "カメラ"},
            {"android.permission.ACCESS_FINE_LOCATION", 5, "正確な位置情報"},
            {"android.permission.READ_PHONE_STATE", 5, "電話番号・端末の識別番号"},
            {"android.permission.QUERY_ALL_PACKAGES", 5, "入っているアプリの一覧を読む"},
            {"android.permission.WRITE_SETTINGS", 5, "システムの設定を変える"},
            {"android.permission.READ_EXTERNAL_STORAGE", 2, "ファイルを読む"},
            {"android.permission.RECEIVE_BOOT_COMPLETED", 2, "端末の起動と同時に動く"},
            {"android.permission.REQUEST_IGNORE_BATTERY_OPTIMIZATIONS", 2, "電池の最適化から外れるよう求める"},
    };

    /**
     * スコアを出す。report は中身の検査の結果 (無ければ null)、selfUpdate はこのアプリ自身の同じ署名の更新
     * (検査の見本を持っているので、記述の検査の結果は数えない)
     */
    static Score score(Info info, ExeScanner.Report report, boolean selfUpdate) {
        Score s = new Score();
        Set<String> p = info.fullPermissions;
        for (Object[] w : WEIGHTS) {
            if (p.contains((String) w[0])) add(s, (Integer) w[1], (String) w[2]);
        }
        // 悪いアプリによくある組み合わせ
        if (p.contains("android.permission.BIND_ACCESSIBILITY_SERVICE") && p.contains("android.permission.SYSTEM_ALERT_WINDOW")) {
            add(s, 15, "組み合わせ: ユーザー補助 + 上に重ねて表示 (偽の画面でパスワードを盗む手口に使われる)");
        }
        if ((p.contains("android.permission.READ_SMS") || p.contains("android.permission.RECEIVE_SMS"))
                && p.contains("android.permission.INTERNET")) {
            add(s, 10, "組み合わせ: SMS を読む + インターネット (認証コードを外へ送れる)");
        }
        if (p.contains("android.permission.REQUEST_INSTALL_PACKAGES") && p.contains("android.permission.BIND_ACCESSIBILITY_SERVICE")) {
            add(s, 10, "組み合わせ: ほかのアプリを入れる + ユーザー補助 (自分で別のアプリを入れて操作できる)");
        }
        // 端末管理 (admin)
        if (info.deviceOwner) add(s, 20, "端末の持ち主 (Device Owner)・仕事用のプロファイルの管理になろうとする (端末をまるごと管理できる)");
        for (String pol : info.adminPolicies) {
            switch (pol) {
                case "wipe-data": add(s, 20, "端末管理: 端末のデータをすべて消せる (wipe-data)"); break;
                case "reset-password": add(s, 20, "端末管理: 画面ロックのパスワードを変えられる (身代金を求める手口に使われる)"); break;
                case "force-lock": add(s, 5, "端末管理: 画面をすぐにロックできる"); break;
                case "disable-keyguard-features": add(s, 5, "端末管理: ロック画面の機能を止められる"); break;
                case "disable-camera": add(s, 5, "端末管理: カメラを使えなくできる"); break;
                case "limit-password": case "watch-login": add(s, 2, "端末管理: パスワードの決まり・ログインの見張り (" + pol + ")"); break;
                default: break;
            }
        }
        if (info.deviceAdmin && p.contains("android.permission.BIND_ACCESSIBILITY_SERVICE")) {
            add(s, 10, "組み合わせ: 端末管理 + ユーザー補助 (自分を消されないようにする手口に使われる)");
        }
        for (String x : p) {
            if (x.startsWith("android.permission.MANAGE_DEVICE_POLICY_")) {
                add(s, 15, "端末のポリシーを管理する権限 (MANAGE_DEVICE_POLICY_…)");
                break;
            }
        }
        // root
        if (!selfUpdate) {
            if (p.contains("android.permission.ACCESS_SUPERUSER")) add(s, 20, "root 権限を求める (ACCESS_SUPERUSER)");
            if (!info.rootExploit.isEmpty()) add(s, 50, "root を取る攻撃 (Android の脆弱性を突く) の記述: " + first(info.rootExploit));
            if (!info.rootUse.isEmpty()) add(s, 30, "root 権限を使う (su でコマンドを動かす) 記述: " + first(info.rootUse));
            if (!info.remount.isEmpty()) add(s, 20, "システムの領域を書き込めるようにする (remount) 記述: " + first(info.remount));
            // Bionic Runner の擬似 root
            if (!info.pseudoUse.isEmpty()) {
                add(s, 25, "Bionic Runner の擬似 root を求める記述 (許可すると、このアプリが Bionic Runner の権限 "
                        + "(全ファイルへのアクセス・Bionic Runner の中のファイル・設定) でコマンドを動かせる): " + first(info.pseudoUse));
            }
            if (info.pseudoAllowed) {
                add(s, 15, "同じパッケージ名のアプリに、もう擬似 root を許可している (入れると、確認なしで擬似 root を使える。"
                        + "偽物なら設定 →「擬似 root」から外してください)");
            }
            if (info.rootUse.isEmpty() && info.rootExploit.isEmpty() && !info.rootCheck.isEmpty()) {
                add(s, 5, "root の有無を調べる記述 (銀行・ゲームのアプリにもあり、使うとは限らない): " + first(info.rootCheck));
            }
        }
        if (info.otherSignerInstalled) add(s, 30, "同じパッケージのアプリが別の署名で入っている (偽物の可能性)");
        if (info.unsigned) add(s, 10, "署名を読めない");
        else if (info.debugSigned) add(s, 5, "開発用の署名 (Android Debug)");
        if (report != null) {
            for (ExeScanner.Finding f : report.findings) {
                if (f.title.startsWith("ウイルスの定義")) {
                    s.virus = true;
                    add(s, 100, f.title);
                } else if (!selfUpdate) {
                    add(s, 25, "中身の検査: " + f.title);
                }
            }
        }
        if (info.sameSignerInstalled && !s.virus && s.points > 0) {
            int minus = Math.min(20, s.points);
            s.points -= minus;
            s.reasons.add("同じ発行元の更新 (入っている版と同じ署名) −" + minus);
        }
        if (s.points > 100) s.points = 100;
        return s;
    }

    private static String first(List<String> l) {
        return l.get(0) + (l.size() > 1 ? " ほか " + (l.size() - 1) + " 件" : "");
    }

    private static void add(Score s, int points, String why) {
        s.points += points;
        s.reasons.add(why + " +" + points);
    }

    @SuppressWarnings("deprecation")
    static Info inspect(Context c, File apk) {
        Info info = new Info();
        PackageManager pm = c.getPackageManager();
        int flags = PackageManager.GET_PERMISSIONS | PackageManager.GET_SERVICES | PackageManager.GET_SIGNATURES
                | PackageManager.GET_RECEIVERS | PackageManager.GET_META_DATA;
        PackageInfo pi = null;
        try {
            pi = pm.getPackageArchiveInfo(apk.getAbsolutePath(), flags);
        } catch (RuntimeException ignored) {
            // 読めない APK
        }
        if (pi == null) return info;
        info.packageName = pi.packageName == null ? "" : pi.packageName;
        info.versionName = pi.versionName == null ? "" : pi.versionName;
        info.versionCode = android.os.Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode;
        if (pi.applicationInfo != null) {
            pi.applicationInfo.sourceDir = apk.getAbsolutePath();
            pi.applicationInfo.publicSourceDir = apk.getAbsolutePath();
            try {
                CharSequence l = pi.applicationInfo.loadLabel(pm);
                info.label = l == null ? "" : l.toString();
            } catch (RuntimeException ignored) {
                // 名前が読めなくても続ける
            }
        }
        Set<String> perms = new HashSet<>();
        if (pi.requestedPermissions != null) {
            for (String p : pi.requestedPermissions) if (p != null) perms.add(p);
        }
        // ユーザー補助・端末管理などは、サービスに付く権限として書かれる
        if (pi.services != null) {
            for (ServiceInfo s : pi.services) if (s.permission != null) perms.add(s.permission);
        }
        // 端末管理は、受け手 (receiver) に付く権限として書かれる。求める力は device_admin の XML にある
        if (pi.receivers != null) {
            for (android.content.pm.ActivityInfo r : pi.receivers) {
                if (!"android.permission.BIND_DEVICE_ADMIN".equals(r.permission)) continue;
                info.deviceAdmin = true;
                perms.add(r.permission);
                int id = r.metaData != null ? r.metaData.getInt("android.app.device_admin", 0) : 0;
                if (id != 0 && pi.applicationInfo != null) readAdminPolicies(pm, pi.applicationInfo, id, info.adminPolicies);
            }
        }
        info.deviceOwner = hasProvisioning(apk);
        for (String p : perms) info.permissions.add(p.startsWith("android.permission.") ? p.substring(19) : p);
        java.util.Collections.sort(info.permissions);
        for (String[] r : RISKY) if (perms.contains(r[0])) info.risky.add(r[1]);
        for (String pol : info.adminPolicies) {
            if (pol.equals("wipe-data")) info.risky.add("端末管理: 端末のデータをすべて消せる");
            if (pol.equals("reset-password")) info.risky.add("端末管理: 画面ロックのパスワードを変えられる");
        }
        if (info.deviceOwner) info.risky.add("端末の持ち主 (Device Owner) として端末をまるごと管理しようとする");
        if (perms.contains("android.permission.ACCESS_SUPERUSER")) info.risky.add("root 権限を求める (ACCESS_SUPERUSER)");
        info.fullPermissions.addAll(perms);

        byte[] cert = pi.signatures != null && pi.signatures.length > 0 ? pi.signatures[0].toByteArray() : null;
        if (cert != null) {
            info.signerSha256 = sha256(cert);
            info.signer = subject(cert);
            info.debugSigned = info.signer.contains("Android Debug");
        } else {
            info.unsigned = true;
        }
        // 同じアプリが入っているか、署名が同じか
        try {
            PackageInfo installed = pm.getPackageInfo(info.packageName, PackageManager.GET_SIGNATURES);
            info.installedVersion = installed.versionName == null ? "" : installed.versionName;
            boolean same = false;
            if (cert != null && installed.signatures != null) {
                for (Signature s : installed.signatures) if (sha256(s.toByteArray()).equals(info.signerSha256)) same = true;
            }
            info.sameSignerInstalled = same;
            info.otherSignerInstalled = !same;
        } catch (PackageManager.NameNotFoundException | RuntimeException ignored) {
            // 入っていない
        }
        return info;
    }

    /** device_admin の XML の uses-policies の中の名前 (wipe-data など) */
    private static void readAdminPolicies(PackageManager pm, android.content.pm.ApplicationInfo ai, int id, List<String> out) {
        try {
            android.content.res.Resources res = pm.getResourcesForApplication(ai);
            try (android.content.res.XmlResourceParser x = res.getXml(id)) {
                boolean in = false;
                for (int ev = x.getEventType(); ev != org.xmlpull.v1.XmlPullParser.END_DOCUMENT && out.size() < 32; ev = x.next()) {
                    if (ev == org.xmlpull.v1.XmlPullParser.START_TAG) {
                        if ("uses-policies".equals(x.getName())) in = true;
                        else if (in && !out.contains(x.getName())) out.add(x.getName());
                    } else if (ev == org.xmlpull.v1.XmlPullParser.END_TAG && "uses-policies".equals(x.getName())) {
                        in = false;
                    }
                }
            }
        } catch (Exception ignored) {
            // 読めなければ、端末管理になろうとすることだけを数える
        }
    }

    /** 端末の持ち主・仕事用のプロファイルの管理になる受け手を持つか (AndroidManifest.xml の中の文字で見る) */
    private static boolean hasProvisioning(File apk) {
        try (ZipFile z = new ZipFile(apk)) {
            ZipEntry e = z.getEntry("AndroidManifest.xml");
            if (e == null || e.getSize() > 8L * 1024 * 1024) return false;
            byte[] d;
            try (InputStream in = z.getInputStream(e)) {
                d = AiApk.readAll(in);
            }
            // バイナリの XML の文字列は UTF-16 (英字なら「文字, 0」) か UTF-8
            String u16 = new String(d, java.nio.charset.StandardCharsets.UTF_16LE), u8 = new String(d, java.nio.charset.StandardCharsets.ISO_8859_1);
            for (String k : new String[]{"android.app.action.PROFILE_PROVISIONING_COMPLETE", "android.app.action.PROVISION_MANAGED_DEVICE",
                    "android.app.action.GET_PROVISIONING_MODE"}) {
                if (u16.contains(k) || u8.contains(k)) return true;
            }
        } catch (IOException | RuntimeException ignored) {
            // 読めなければ調べない
        }
        return false;
    }

    // ------------------------------------------------------------ root の記述

    /** root 権限を使う (su を呼ぶ・root 用の部品) */
    static final String[] ROOT_USE = {"com/topjohnwu/superuser", "eu/chainfire/libsuperuser", "com/stericson/RootTools",
            "com/stericson/RootShell", "su -c ", "su --mount-master"};
    /** root を取る攻撃 (よく知られた Android・Linux の脆弱性) */
    static final String[] ROOT_EXPLOIT = {"CVE-2016-5195", "dirtycow", "dirty_cow", "CVE-2022-0847", "dirtypipe", "dirty_pipe",
            "CVE-2019-2215", "CVE-2015-1805", "CVE-2014-3153", "CVE-2020-0041", "CVE-2021-1048", "CVE-2021-0920", "CVE-2023-0266",
            "towelroot", "rageagainstthecage", "zergRush", "GingerBreak", "psneuter", "mempodroid", "framaroot", "kingroot", "KingoRoot"};
    /** システムの領域を書き込めるようにする */
    static final String[] REMOUNT = {"remount,rw", "-o rw,remount", "mount -o rw"};
    /** Bionic Runner の擬似 root を求める (PseudoSuActivity のインテント) */
    static final String[] PSEUDO_USE = {"site.springcat.bionicrunner.action.PSEUDO_SU", "site.springcat.bionicrunner.PseudoSuActivity"};
    /** root の有無を調べるだけ (銀行アプリなどにもある) */
    static final String[] ROOT_CHECK = {"/system/xbin/su", "/system/bin/su", "/sbin/su", "/su/bin/su", "com.topjohnwu.magisk",
            "eu.chainfire.supersu", "com.noshufou.android.su", "com.koushikdutta.superuser", "Superuser.apk", "com/scottyab/rootbeer"};

    /**
     * APK の中の実行できる部分 (dex・.so・スクリプト) から、root の記述を探して info に入れる。
     * 端末の中だけで調べる。大きすぎる部分は先頭から上限までにする
     */
    static void rootScan(File apk, Info info) {
        String[][] groups = {ROOT_USE, ROOT_EXPLOIT, REMOUNT, ROOT_CHECK, PSEUDO_USE};
        @SuppressWarnings("unchecked")
        List<String>[] outs = new List[]{info.rootUse, info.rootExploit, info.remount, info.rootCheck, info.pseudoUse};
        int maxLen = 0;
        for (String[] g : groups) for (String k : g) maxLen = Math.max(maxLen, k.length());
        long total = 0;
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            byte[] buf = new byte[1 << 20];
            while (es.hasMoreElements() && total < MAX_TOTAL) {
                ZipEntry e = es.nextElement();
                String name = e.getName();
                if (e.isDirectory() || !executablePart(name)) continue;
                String tail = "";
                long done = 0;
                try (InputStream in = z.getInputStream(e)) {
                    int n;
                    while ((n = in.read(buf)) > 0 && done < MAX_ENTRY) {
                        done += n;
                        String t = tail + new String(buf, 0, n, java.nio.charset.StandardCharsets.ISO_8859_1);
                        for (int g = 0; g < groups.length; g++) {
                            for (String k : groups[g]) {
                                String hit = name + ": " + k;
                                if (outs[g].size() < 20 && !outs[g].contains(hit) && t.contains(k)) outs[g].add(hit);
                            }
                        }
                        tail = t.substring(Math.max(0, t.length() - maxLen + 1));
                    }
                }
                total += done;
            }
        } catch (IOException | RuntimeException ignored) {
            // 読めなければ調べない
        }
    }

    /** 証明書の持ち主の名前 (CN と O) */
    private static String subject(byte[] der) {
        try {
            java.security.cert.X509Certificate x = (java.security.cert.X509Certificate)
                    java.security.cert.CertificateFactory.getInstance("X.509")
                            .generateCertificate(new java.io.ByteArrayInputStream(der));
            String dn = x.getSubjectX500Principal().getName();
            StringBuilder sb = new StringBuilder();
            for (String part : dn.split(",(?=(?:[^\"]*\"[^\"]*\")*[^\"]*$)")) {
                String p = part.trim();
                if (p.startsWith("CN=") || p.startsWith("O=")) {
                    if (sb.length() > 0) sb.append(" / ");
                    sb.append(p.substring(p.indexOf('=') + 1));
                }
            }
            return sb.length() > 0 ? sb.toString() : dn;
        } catch (Exception e) {
            return "";
        }
    }

    static String sha256(byte[] b) {
        try {
            byte[] d = MessageDigest.getInstance("SHA-256").digest(b);
            StringBuilder sb = new StringBuilder();
            for (byte x : d) sb.append(String.format("%02x", x & 0xff));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            return "";
        }
    }

    // ------------------------------------------------------------ 中身の検査

    /** 取り出して調べる上限 (1 個・合計・個数)。巨大な APK や zip 爆弾で端末を埋めないため */
    private static final long MAX_ENTRY = 64L * 1024 * 1024;
    private static final long MAX_TOTAL = 256L * 1024 * 1024;
    private static final int MAX_COUNT = 400;

    /** 実行できる部分か (名前で判断する) */
    static boolean executablePart(String name) {
        String n = name.toLowerCase(Locale.ROOT);
        if (n.matches("classes\\d*\\.dex")) return true;
        if (n.startsWith("lib/") && n.endsWith(".so")) return true;
        if ((n.startsWith("assets/") || n.startsWith("res/raw/") || !n.contains("/"))
                && n.matches(".*\\.(sh|bash|js|py|lua|pl|rb|bin|elf|so|dex|jar|apk|exe|dll|bat|cmd|ps1|vbs|wsf)$")) {
            return true;
        }
        return false;
    }

    /**
     * APK の中の実行できる部分を work に取り出して調べ、見つかった危険な記述をまとめる
     * (どの部分のものかが分かる形で)。APK 全体はウイルスの定義とも照合する
     */
    static ExeScanner.Report scan(Context c, File apk, File work) {
        ExeScanner.Report all = new ExeScanner.Report();
        // ウイルスの定義 (ハッシュ値) との照合
        try {
            if (AvDefs.ready(c) && apk.length() <= 200L * 1024 * 1024) {
                String hit = AvDefs.lookup(c, AvDefs.hashes(apk), apk.length());
                if (hit != null) {
                    all.findings.add(new ExeScanner.Finding("ウイルスの定義 (ClamAV) に一致: " + hit,
                            "APK 全体が既知の脅威と同じファイルです"));
                }
            }
        } catch (IOException ignored) {
            // 照合できなければ省く
        }
        Set<String> seen = new HashSet<>();
        long total = 0;
        int count = 0;
        work.mkdirs();
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                ZipEntry e = es.nextElement();
                String name = e.getName();
                if (e.isDirectory() || name.contains("..") || name.startsWith("/") || !executablePart(name)) continue;
                long size = e.getSize();
                if (size > MAX_ENTRY || count >= MAX_COUNT || total + Math.max(size, 0) > MAX_TOTAL) {
                    all.truncated = true;
                    continue;
                }
                File out = new File(work, (count++) + "-" + name.replaceAll("[^A-Za-z0-9._-]", "_"));
                long wrote = copyLimited(z.getInputStream(e), out, MAX_ENTRY);
                if (wrote < 0) {
                    out.delete();
                    all.truncated = true;
                    continue;
                }
                total += wrote;
                try {
                    ExeScanner.Report one = ExeScanner.scan(out);
                    all.truncated |= one.truncated;
                    for (ExeScanner.Finding f : one.findings) {
                        if (seen.add(f.title)) all.findings.add(new ExeScanner.Finding(f.title, name + ": " + f.evidence));
                    }
                } catch (IOException ignored) {
                    // 読めなかった部分は検査なし
                }
            }
        } catch (IOException ignored) {
            // zip として読めなければ、中身の検査は省く (インストールも失敗する)
        }
        // 追加してある YARA ルールでも調べる (取り出した部分を対象に)
        Yara.addFindings(c, all, work, work);
        return all;
    }

    /** 上限までだけ写す。上限を超えたら -1 */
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
}
