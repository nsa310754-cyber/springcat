package site.springcat.bionicrunner;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * Windows と Mac の「標準のフォルダ」。アプリの作業領域 (/root) の中に置く:
 *   /root/Windows  Windows の C: ドライブ (Wine の C: はここ。Wine が無くても、形だけ作っておく)
 *                  Program Files・Program Files (x86)・ProgramData・users・windows (Windows 本体の場所)
 *                  例: Windows のプログラムが C:\download に保存すると /root/Windows/download に入る
 *   /root/Mac      Mac のフォルダ (Mac のプログラム (machorun) からは /Applications・/Users などに見える。
 *                  場所の書き換えは補助ライブラリ libbrpath.so。ホームは /Users/user)
 *
 * 標準のフォルダそのもの (と、その親) は、エクスプローラーなどから消したり名前を変えたりできないようにする。
 * 中に置いたファイルは消せる。Windows 本体の場所 (windows の中) と Mac の System の中は、中身も消せない。
 * Android の API は使っていない (FileOps と同じく、PC 上の JVM でも確かめられるように)。
 */
final class StdFolders {

    static final String WINDOWS = "Windows";
    static final String MAC = "Mac";
    /** Mac のプログラムに見せる利用者の名前 (ホームは /Users/user) */
    static final String MAC_USER = "user";

    /** Wine (と本物の Windows) が C: に作る一番上のフォルダ。名前は Wine と同じ (小文字の users・windows) */
    private static final String[] WIN_TOP = {"Program Files", "Program Files (x86)", "ProgramData", "users", "windows"};
    /** 利用者ごとのフォルダ (users/名前/…) の中の標準のフォルダ */
    private static final String[] WIN_USER = {"Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos",
            "AppData", "Favorites", "Links", "Saved Games", "Contacts", "Searches", "Templates"};
    /** 形だけ作るもの (Wine が入っていなくても見えるように) */
    private static final String[] WIN_MAKE = {"Program Files", "Program Files (x86)", "ProgramData",
            "users/Public/Desktop", "users/Public/Documents", "users/Public/Downloads", "users/Public/Music",
            "users/Public/Pictures", "users/Public/Videos", "windows/system32", "windows/temp", "windows/Fonts"};

    private static final String[] MAC_TOP = {"Applications", "Library", "System", "Users", "Volumes"};
    private static final String[] MAC_USER_DIRS = {"Desktop", "Documents", "Downloads", "Movies", "Music", "Pictures",
            "Public", "Library"};
    private static final String[] MAC_MAKE = {"Applications", "Library/Application Support", "Library/Fonts",
            "Library/Preferences", "System/Library", "Users/Shared", "Volumes"};

    /** 作業領域 (/root) の本当の場所。別名 (/root・/data/data/… と /data/user/0/…) も含む */
    private static volatile List<String> homes = new ArrayList<>();

    private StdFolders() {
    }

    static File windows(File home) {
        return new File(home, WINDOWS);
    }

    static File mac(File home) {
        return new File(home, MAC);
    }

    /** 標準のフォルダを作り (あるものはそのまま)、消せないようにする場所として覚える */
    static void ensure(File home) {
        List<String> h = new ArrayList<>();
        h.add("/root");
        h.add(home.getAbsolutePath());
        try {
            String canon = home.getCanonicalPath();
            if (!h.contains(canon)) h.add(canon);
        } catch (IOException ignored) {
            // 別名がわからなくても、わかる名前だけで確かめる
        }
        homes = h;
        for (String p : WIN_MAKE) mkdirs(new File(windows(home), p));
        for (String p : MAC_MAKE) mkdirs(new File(mac(home), p));
        for (String p : MAC_USER_DIRS) mkdirs(new File(mac(home), "Users/" + MAC_USER + "/" + p));
    }

    private static void mkdirs(File f) {
        //noinspection ResultOfMethodCallIgnored
        f.mkdirs();
    }

    /** path が作業領域の中なら、作業領域からの相対の場所 (作業領域そのものなら "")。外なら null */
    private static String relative(String path) {
        if (path == null) return null;
        String p = path;
        while (p.length() > 1 && p.endsWith("/")) p = p.substring(0, p.length() - 1);
        for (String h : homes) {
            if (p.equals(h)) return "";
            if (p.startsWith(h + "/")) return p.substring(h.length() + 1);
        }
        return null;
    }

    /** 消す・移す・名前を変えることができない場所なら、その理由。できるなら null */
    static String protectedReason(String path) {
        String r = relative(path);
        if (r == null) return null;
        if (r.isEmpty()) return "作業領域のいちばん上は消せません";
        String[] s = r.split("/");
        if (s[0].equals(WINDOWS)) {
            if (s.length == 1) return "Windows のフォルダ (C: ドライブ) は消せません";
            // 一時ファイルの場所 (C:\windows\temp) の中だけは消せる
            if (s[1].equals("windows") && !(s.length > 3 && s[2].equalsIgnoreCase("temp"))) {
                return "Windows 本体の場所 (C:\\windows) の中は消せません";
            }
            if (s.length == 2 && has(WIN_TOP, s[1])) return "Windows の標準のフォルダ (" + s[1] + ") は消せません";
            if (s[1].equals("users") && (s.length == 3 || (s.length == 4 && has(WIN_USER, s[3])))) {
                return "Windows の利用者の標準のフォルダは消せません";
            }
            return null;
        }
        if (s[0].equals(MAC)) {
            if (s.length == 1) return "Mac のフォルダは消せません";
            if (s[1].equals("System")) return "Mac の System の中は消せません";
            if (s.length == 2 && has(MAC_TOP, s[1])) return "Mac の標準のフォルダ (/" + s[1] + ") は消せません";
            if (s[1].equals("Users") && (s.length == 3 || (s.length == 4 && has(MAC_USER_DIRS, s[3])))) {
                return "Mac の利用者の標準のフォルダは消せません";
            }
            if (s[1].equals("Library") && s.length == 3) return "Mac の Library の標準のフォルダは消せません";
            return null;
        }
        return null;
    }

    /** 消せない場所なら IOException */
    static void check(String path) throws IOException {
        String why = protectedReason(path);
        if (why != null) throw new IOException(why);
    }

    private static boolean has(String[] list, String name) {
        for (String n : list) if (n.equalsIgnoreCase(name)) return true;
        return false;
    }
}
