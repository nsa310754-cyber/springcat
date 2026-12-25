package site.springcat.bionicrunner;

import java.util.regex.Pattern;

/**
 * コマンドプロンプトに打った (貼り付けた) 1 行が、端末やデータを壊すおそれのある命令かを調べる。
 * 設定「破損の恐れがあるコードは禁止する」がオンのとき、当てはまる行はシェルへ送らない。
 *
 * うっかり打つ・よく分からないまま貼り付けるのを防ぐためのもので、言い換えれば抜けられる
 * (スクリプトのファイルの中身は、別の検査 ExeScanner が見る)。
 * 調べた行の中身はどこにも残さない (パスワードを打つこともあるため)。
 */
final class CommandGuard {

    private CommandGuard() {
    }

    private static final class Rule {
        final String title;
        final Pattern pattern;

        Rule(String title, String regex) {
            this.title = title;
            this.pattern = Pattern.compile(regex);
        }
    }

    /** ストレージそのもの (パーティション) を表す装置の名前 */
    private static final String DISK = "/dev/(?:block/|mmcblk|sd[a-z]|nvme|mtd|dm-|vd[a-z]|hd[a-z]|loop|zram|ram\\d)";
    /** 命令の区切り (ここまでを 1 つの命令として見る) */
    private static final String ARGS = "[^;&|\\n]*";
    /** 消すと困る場所 (ルートそのもの、システム、利用者のデータ)。後ろは区切りか終わり */
    private static final String VITAL = "[\"']?/(?:\\*|(?:system|vendor|product|odm|boot|efs|persist|etc|bin|sbin|apex|data"
            + "|data/data|data/app|data/media(?:/0)?|data/user(?:/0)?|sdcard|storage|storage/emulated(?:/0)?|mnt|proc|sys|dev)"
            + "(?:/\\*?)?)?[\"']?(?=\\s|;|&|\\||$)";

    private static final Rule[] RULES = {
            // ---- フォーク爆弾: 自分自身を 2 つずつ増やし続け、端末を固まらせる
            new Rule("フォーク爆弾 (自分を増やし続けて端末を固まらせる)",
                    // :(){ :|:& };:   bomb(){ bomb|bomb& };bomb   function f { f|f& }
                    "(?:\\bfunction\\s+)?([\\w:.-]+)\\s*(?:\\(\\s*\\))?\\s*\\{[^}]*?(?<![\\w.-])\\1\\s*\\|\\s*\\1\\s*&"
                            // f(){ f & f & }
                            + "|([\\w:.-]+)\\s*\\(\\s*\\)\\s*\\{[^}]*?(?<![\\w.-])\\2\\s*&\\s*;?\\s*\\2\\s*&"
                            // スクリプトが自分を 2 つ起動する: $0|$0&   $0 & $0   (Windows の %0|%0)
                            + "|\\$0\\s*[|&]\\s*\\$0|%0\\s*\\|\\s*%0"
                            // perl -e 'fork while fork'、while(1) fork()、while True: os.fork()
                            + "|\\bfork\\s+while\\s+fork\\b"
                            + "|\\bwhile\\s*\\(?\\s*(?:1|true|True)\\s*\\)?\\s*:?\\s*\\{?\\s*(?:os\\.)?fork\\s*\\("),
            // ---- ストレージへ直に書く (中のファイルの仕組みごと壊れる。起動しなくなることもある)
            new Rule("ストレージ (パーティション) への直接書き込み",
                    "\\bof=/dev/(?!null\\b|zero\\b|stdout\\b|stderr\\b|tty\\b|fd/)"
                            + "|>\\s*" + DISK
                            + "|\\btee\\b" + ARGS + "\\s" + DISK
                            + "|\\b(?:cp|mv|install|pv)\\b" + ARGS + "\\s" + DISK + "\\S*\\s*(?:$|[;&|])"
                            + "|\\b(?:flash_image|flashcp|erase_image|nandwrite|flash_erase)\\b"),
            new Rule("ストレージの初期化 (フォーマット) や完全消去",
                    "\\b(?:mkfs(?:\\.\\w+)?|mke2fs|mkswap|make_ext4fs|make_f2fs|newfs_msdos|mkdosfs|mformat)\\b"
                            + ARGS + "/dev/"
                            + "|\\b(?:wipefs|blkdiscard)\\b"
                            + "|\\bshred\\b" + ARGS + "/dev/"),
            new Rule("パーティションの書き換え",
                    // 表示するだけ (-l・--list・print) は止めない
                    "\\b(?:sgdisk|sfdisk|gdisk|cfdisk|fdisk|parted)\\b(?!" + ARGS + "(?:\\s-l\\b|\\s--list\\b|\\s-p\\b|\\sprint\\b))"
                            + ARGS + "/dev/"),
            // ---- 大事な場所をまとめて消す・壊す
            new Rule("システムや保存データの一括削除",
                    "\\brm\\s+(?:-[\\w-]+\\s+)*-[\\w-]*[rR][\\w-]*\\s+(?:-[\\w-]+\\s+)*" + VITAL
                            + "|\\brm\\s+(?:-[\\w-]+\\s+)*--recursive\\s+(?:-[\\w-]+\\s+)*" + VITAL
                            + "|\\bfind\\s+" + VITAL + ARGS + "(?:\\s-delete\\b|-exec\\s+rm\\b)"
                            + "|\\bmv\\s+" + ARGS + "\\s/dev/null\\s*(?:$|[;&|])"),
            new Rule("システムの権限のまとめての書き換え",
                    "\\b(?:chmod|chown|chgrp)\\s+(?:-[\\w-]+\\s+)*-[\\w-]*R[\\w-]*\\s+(?:-[\\w-]+\\s+)*\\S+\\s+(?:-[\\w-]+\\s+)*" + VITAL
                            + "|\\bchmod\\s+(?:-[\\w-]+\\s+)*0*00?0\\s+" + VITAL),
            // ---- 端末の動きを止める
            new Rule("すべてのプログラムの強制終了",
                    "\\bkill\\s+(?:-[\\w-]+\\s+)*-1\\b(?!\\d)"
                            + "|\\bkill\\s+(?:-[\\w-]+\\s+)*1\\s*(?:$|[;&|])"
                            + "|\\bkillall5\\b"),
            new Rule("カーネルやメモリへの直接書き込み (すぐに止まる・再起動する)",
                    "/proc/sysrq-trigger|>\\s*/dev/(?:mem|kmem|port)\\b|>\\s*/proc/sys/kernel/panic"),
            new Rule("端末の初期化 (全データ消去)",
                    "--wipe[_-]data|\\bwipe\\s+(?:data|all)\\b|MASTER_CLEAR|FACTORY_RESET"),
            new Rule("Android が動くのに欠かせないアプリの削除・無効化",
                    "\\bpm\\s+(?:uninstall|disable|disable-user|hide|clear)\\b" + ARGS
                            + "\\s(?:android|com\\.android\\.(?:systemui|settings|phone|shell|launcher3?|packageinstaller"
                            + "|permissioncontroller|server\\.telecom|providers\\.[\\w.]+|inputmethod\\.[\\w.]+)"
                            + "|com\\.google\\.android\\.(?:gms|gsf|permissioncontroller|packageinstaller))(?=\\s|;|&|\\||$)"),
            // ---- ストレージを使い切る (Android が動かなくなることがある)
            new Rule("ストレージを使い切る書き込み",
                    "\\bdd\\b(?![^;&|\\n]*\\bcount=)" + ARGS + "\\bif=/dev/(?:zero|u?random)\\b" + ARGS + "\\bof="
                            + "|\\bcat\\s+/dev/(?:zero|u?random)\\s*>\\s*(?!/dev/null\\b)\\S"
                            + "|\\byes\\b" + ARGS + ">\\s*(?!/dev/null\\b)\\S"),
    };

    /** 壊すおそれのある命令なら、その説明を返す。無ければ null */
    static String check(String line) {
        if (line == null || line.isEmpty()) return null;
        for (Rule r : RULES) {
            if (r.pattern.matcher(line).find()) return r.title;
        }
        return null;
    }
}
