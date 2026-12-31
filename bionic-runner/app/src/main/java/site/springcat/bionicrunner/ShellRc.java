package site.springcat.bionicrunner;

/**
 * シェルの起動時に読み込ませる設定。Windows のコマンドプロンプトと同じ名前の命令を、
 * 対応する Linux コマンドを呼ぶ関数として定義する。
 */
final class ShellRc {

    private ShellRc() {
    }

    static String text() {
        return text(true);
    }

    /**
     * rm -rf を止める部分。root として動いているとき (root のシェル・sudo・asroot) に、
     * 中身ごと (-r・-R・--recursive) と強制 (-f・--force) を一緒に付けた rm を断る。
     * うっかり消すのを防ぐためのもので、/system/bin/rm のように場所を書いて呼ぶと止まらない
     */
    private static String rmRfGuard(boolean on) {
        if (!on)
            return "unset -f rm busybox toybox _br_rmrf 2>/dev/null\n";
        return "unalias rm busybox toybox 2>/dev/null\n"
                + "_br_rmrf() {\n"
                + "  [ \"$(id -u 2>/dev/null)\" = 0 ] || return 1\n"
                + "  _brr=0; _brf=0\n"
                + "  for _bra in \"$@\"; do\n"
                + "    case \"$_bra\" in\n"
                + "      --) break;;\n"
                + "      --recursive) _brr=1;;\n"
                + "      --force) _brf=1;;\n"
                + "      --*) ;;\n"
                + "      -*) case \"$_bra\" in *[rR]*) _brr=1;; esac; case \"$_bra\" in *f*) _brf=1;; esac;;\n"
                + "    esac\n"
                + "  done\n"
                + "  [ $_brr = 1 ] && [ $_brf = 1 ] || return 1\n"
                + "  echo 'rm: root のシェルでは rm -rf (フォルダを中身ごと、確認なしで消す) を止めています。' >&2\n"
                + "  echo '    消すときは -f を外すか (rm -r)、設定の「破損の恐れがあるコードは禁止する」をオフにしてください' >&2\n"
                + "  return 0\n"
                + "}\n"
                + "rm() { if _br_rmrf \"$@\"; then return 1; fi; command rm \"$@\"; }\n"
                + "busybox() { if [ \"$1\" = rm ]; then shift; if _br_rmrf \"$@\"; then return 1; fi; set -- rm \"$@\"; fi; command busybox \"$@\"; }\n"
                + "toybox() { if [ \"$1\" = rm ]; then shift; if _br_rmrf \"$@\"; then return 1; fi; set -- rm \"$@\"; fi; command toybox \"$@\"; }\n";
    }

    /**
     * top が落ちたとき (Segmentation fault などで止まったとき) に、別の方法で開き直す。
     * 端末によっては Android の top (toybox) が落ちることがあるため。
     *  1. 補助ライブラリ (LD_PRELOAD の libbrpath.so) を外して、もう一度 Android の top
     *  2. それでも落ちたら、アプリ同梱の BusyBox の top
     * どれで動いたかを表示する (原因を知る手がかりになるように)
     */
    private static String topFallback() {
        return "unalias top 2>/dev/null\n"
                + "top() {\n"
                + "  command top \"$@\"; _brt=$?\n"
                + "  case $_brt in 134|135|139) ;; *) return $_brt;; esac\n"
                + "  echo '' >&2\n"
                + "  echo \"top が落ちました (終了コード $_brt)。別の方法で開き直します\" >&2\n"
                + "  if [ -n \"$LD_PRELOAD\" ]; then\n"
                + "    (unset LD_PRELOAD; exec top \"$@\"); _brt=$?\n"
                + "    case $_brt in 134|135|139) ;; *)\n"
                + "      echo '(補助ライブラリ libbrpath.so を外すと動きました。設定の「プログラムからも /root と /opt を使う」が関係しています)' >&2\n"
                + "      return $_brt;; esac\n"
                + "  fi\n"
                + "  if command -v busybox >/dev/null 2>&1; then\n"
                + "    echo 'BusyBox の top で開きます (終わるときは q)' >&2\n"
                + "    (unset LD_PRELOAD; exec \"$(command -v busybox)\" top \"$@\"); return\n"
                + "  fi\n"
                + "  return $_brt\n"
                + "}\n";
    }

    static String text(boolean rmGuard) {
        return rmRfGuard(rmGuard)
                // シェルが同じ名前の別名 (alias) を持っていると関数の定義が壊れるので、先に外す
                + "unalias dir cls copy move ren del erase md rd type ver help 7z 7zz wine rundll32 2>/dev/null\n"
                // 前の版はこれらを関数にしていた。残っていると PATH の本物より優先されるので消す
                + "unset -f br yara 2>/dev/null\n"
                + "dir() { ls -la \"$@\"; }\n"
                // 画面を消す。ログ表示を消す合図 (AnsiLog.CLEAR、U+E001 の UTF-8) を出す。
                // ESC[2J を出すと、全画面で描くプログラムと見分けがつかないため
                + "cls() { printf '\\356\\200\\201'; }\n"
                + "copy() { cp -R \"$@\"; }\n"
                + "move() { mv \"$@\"; }\n"
                + "ren() { mv \"$@\"; }\n"
                + "del() { rm \"$@\"; }\n"
                + "erase() { rm \"$@\"; }\n"
                + "md() { mkdir -p \"$@\"; }\n"
                + "rd() { rmdir \"$@\"; }\n"
                + "type() { cat \"$@\"; }\n"
                + "ver() { echo 'Bionic Runner コマンドプロンプト'; uname -srm; }\n"
                + topFallback()
                // root でコマンドを実行する。シェル自体が root なら、そのまま実行するだけ。
                // asroot は 1 行のコマンド文字列を、sudo は「コマンド 引数...」を受け取る。
                // BR_SU は su の場所、BR_SUDO_PRE は root 側のシェルに同じ環境を作るための前置き。
                // 引数を単一引用符で囲み直すための部品 (' を '\'' に置き換える)。置き換えの式の中に
                // 引用符を直接書くとシェルによって解釈が違うので、変数に入れて使う
                + "_BRQ=\"'\"; _BRR=\"'\\\\''\"\n"
                + "asroot() {\n"
                + "  if [ \"$(id -u)\" = 0 ]; then eval \"$1\"; return; fi\n"
                // 擬似 root (設定でオン): su が無ければ、proot で uid 0 に見せて動かす。書き込みは専用領域へ入り、
                // 本物の Android のファイルは変わらない
                + "  if [ -n \"$BR_PSEUDO_DIR\" ] && { [ -n \"$BR_PSEUDO_ONLY\" ] || ! command -v \"${BR_SU:-su}\" >/dev/null 2>&1; } \\\n"
                + "     && [ -x \"$BR_NATIVE/libproot.so\" ]; then\n"
                + "    echo '(擬似 root で実行します。変更は専用領域に入り、本物の Android のファイルは変わりません)' >&2\n"
                + "    (export BR_PSEUDO_ALL=1 PROOT_LOADER=\"$BR_NATIVE/libproot-loader.so\" PROOT_TMP_DIR=\"${PROOT_TMP_DIR:-$TMPDIR}\"\n"
                + "     [ -f \"$BR_NATIVE/libproot-loader32.so\" ] && export PROOT_LOADER_32=\"$BR_NATIVE/libproot-loader32.so\"\n"
                + "     exec \"$BR_NATIVE/libproot.so\" -0 --kill-on-exit -w \"$PWD\" /system/bin/sh -c \"$BR_SUDO_PRE\n"
                + "export BR_PSEUDO_ALL=1\n$1\")\n"
                + "    return\n"
                + "  fi\n"
                + "  if ! command -v \"${BR_SU:-su}\" >/dev/null 2>&1; then\n"
                + "    echo 'root を使えません (su が見つかりません)。「root 確認」で原因を表示できます。' >&2\n"
                + "    echo 'root が無い端末では、設定 →「擬似 root」をオンにすると、sudo が擬似 root で動きます (新しいコマンドプロンプトから)' >&2\n"
                + "    return 126\n"
                + "  fi\n"
                + "  \"${BR_SU:-su}\" -c \"$BR_SUDO_PRE\n"
                + "cd '${PWD//$_BRQ/$_BRR}' 2>/dev/null\n"
                + "$1\"\n"
                + "}\n"
                + "sudo() {\n"
                + "  if [ $# -eq 0 ]; then echo '使い方: sudo コマンド [引数...]'; return 2; fi\n"
                // 別名で定義している同梱ツールは、root 側のシェルでも見つかるよう場所に直す
                + "  case \"$1\" in\n"
                + "    7z|7zz) shift; set -- \"$BR_NATIVE/lib7zz.so\" \"$@\";;\n"
                + "    yara) shift; set -- \"$BR_NATIVE/libyara.so\" \"$@\";;\n"
                + "    macho) shift; set -- \"$BR_NATIVE/libmachorun.so\" \"$@\";;\n"
                + "  esac\n"
                + "  if [ \"$(id -u)\" = 0 ]; then \"$@\"; return; fi\n"
                + "  _c=\n"
                + "  for _a in \"$@\"; do _c=\"$_c '${_a//$_BRQ/$_BRR}'\"; done\n"
                + "  asroot \"$_c\"\n"
                + "}\n"
                // /run 用: ファイルの本当の場所を調べ、アプリが読める一時置き場へ写してから、アプリへ
                // 「これを実行して」と合図を送る (合図は画面には出ない制御文字で挟んである)。
                // $1 = モード (game / run / 空なら選んでもらう)、$2 = ファイル
                + "__br_run() {\n"
                + "  if [ ! -f \"$2\" ]; then echo \"見つかりません: $2\" >&2; return 1; fi\n"
                + "  _d=$(cd \"$(dirname \"$2\")\" 2>/dev/null && pwd -P) || return 1\n"
                + "  _f=\"$_d/$(basename \"$2\")\"\n"
                + "  mkdir -p \"$TMPDIR/br-run\" 2>/dev/null\n"
                + "  if ! cp \"$_f\" \"$TMPDIR/br-run/src\" 2>/dev/null; then\n"
                + "    echo \"読み込めませんでした: $_f\" >&2; return 1\n"
                + "  fi\n"
                + "  chmod 644 \"$TMPDIR/br-run/src\" 2>/dev/null\n"
                + "  printf '\\036BRRUN|%s|%s\\037' \"$1\" \"$_f\"\n"
                + "}\n"
                // 設定で /tmp を実行禁止にしたとき (BR_TMP_NOEXEC=1) の、proot に足す引数を決める。
                // $1 = rootfs。_bt に足す引数、_btd に TMPDIR を入れる。root のシェルからなら、先に
                // 自分の名前空間で実行禁止の tmpfs をマウントする。できていなければ /tmp を使えなくする
                + "__br_tmp() {\n"
                + "  _bt=; _btd=/tmp\n"
                + "  [ \"$BR_TMP_NOEXEC\" = 1 ] || return 0\n"
                + "  _d=$(readlink -f \"$1/tmp\")\n"
                + "  __br_tmpok() { \"$BR_BUSYBOX\" awk -v d=\"$_d\" '$2==d{t=$3;o=\",\"$4\",\"} END{exit !(t==\"tmpfs\" && o~/,noexec,/ && o~/,nosuid,/ && o~/,nodev,/)}' /proc/self/mounts; }\n"
                + "  if ! __br_tmpok && [ \"$(id -u)\" = 0 ] && [ -r \"$BR_TMP_SCRIPT\" ]; then\n"
                + "    sh \"$BR_TMP_SCRIPT\" mount \"$BR_APP_UID\" $$ \"$BR_BUSYBOX\" \"$_d\" >/dev/null 2>&1\n"
                + "  fi\n"
                + "  __br_tmpok && return 0\n"
                + "  _bt='-b /dev/null:/tmp'; _btd=/var/tmp\n"
                + "  echo '(設定で /tmp を実行禁止にしていますが、root で実行禁止にできないので /tmp は使えません)' >&2\n"
                + "}\n"
                // Linux 環境 (Alpine Linux) に入る。引数があれば、そのコマンドを中で動かす。
                // 中身は proot (root 不要)。BR_LINUX などの場所はアプリが起動時に設定する。
                // root のシェルからは、アプリの権限に戻して動かす (中のファイルの持ち主を揃えるため)
                + "linux() {\n"
                + "  if [ ! -e \"$BR_LINUX/bin/busybox\" ]; then\n"
                + "    echo 'Linux 環境がまだありません。x11 と打つか、デスクトップの「X11」を開くと準備します' >&2\n"
                + "    return 1\n"
                + "  fi\n"
                + "  if [ \"$(id -u)\" = 0 ] && [ -n \"$BR_APP_UID\" ] && [ \"$BR_APP_UID\" != 0 ]; then\n"
                + "    __br_tmp \"$BR_LINUX\" 2>/dev/null\n"
                + "    _c=\n"
                + "    for _a in \"$@\"; do _c=\"$_c '${_a//$_BRQ/$_BRR}'\"; done\n"
                + "    \"${BR_SU:-su}\" \"$BR_APP_UID\" -c \"$BR_SUDO_PRE; linux $_c\"\n"
                + "    return\n"
                + "  fi\n"
                + "  __br_tmp \"$BR_LINUX\"\n"
                + "  [ $# -eq 0 ] && set -- /bin/sh -l\n"
                // env は使わない (アプリの場所 /data/app/~~…==/ に「=」があり、env が変数の代入と読んでしまう)。
                // サブシェルの中で LD_PRELOAD を外して exec する。終了コードはそのまま返る
                + "  (unset LD_PRELOAD\n"
                + "  exec \"$BR_NATIVE/libproot.so\" --kill-on-exit --link2symlink --sysvipc -0 \\\n"
                + "    -r \"$BR_LINUX\" -w /root -b /dev -b /proc -b /sys -b /proc/self/fd:/dev/fd -b /:/root/Androidsysfile \\\n"
                + "    $_bt \\\n"
                + "    ${BR_LINUX_SD:+-b \"$BR_LINUX_SD:/sdcard\"} \\\n"
                + "    /usr/bin/env -i HOME=/root USER=root LOGNAME=root TERM=\"${TERM:-xterm-256color}\" \\\n"
                + "    LANG=C.UTF-8 TMPDIR=\"$_btd\" DISPLAY=:1 \\\n"
                + "    PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \\\n"
                + "    \"$@\")\n"
                + "}\n"
                // amd64 (x86_64・PC 用) の Linux 環境 (追加機能) に入る。中のプログラムは proot -q で
                // すべて QEMU (x86_64 用) を通る。LD_LIBRARY_PATH は QEMU 自身のライブラリ探し用 (proot が QEMU にだけ渡す)
                + "amd64() {\n"
                + "  if [ ! -e \"$BR_AMD64/bin/busybox\" ]; then\n"
                + "    echo 'amd64 の Linux 環境はまだありません。x11 addons (Linux の追加機能) の「amd64 (x86_64) の Linux 環境」から入れてください' >&2\n"
                + "    return 1\n"
                + "  fi\n"
                + "  if [ ! -f \"${BR_AMD64_Q##* }\" ]; then\n"
                + "    echo 'x86_64 用の QEMU が入っていません。x11 addons (Linux の追加機能) の「CPU エミュレータ」→「よく使う CPU (QEMU)」を入れてください' >&2\n"
                + "    return 1\n"
                + "  fi\n"
                + "  if [ \"$(id -u)\" = 0 ] && [ -n \"$BR_APP_UID\" ] && [ \"$BR_APP_UID\" != 0 ]; then\n"
                + "    __br_tmp \"$BR_AMD64\" 2>/dev/null\n"
                + "    _c=\n"
                + "    for _a in \"$@\"; do _c=\"$_c '${_a//$_BRQ/$_BRR}'\"; done\n"
                + "    \"${BR_SU:-su}\" \"$BR_APP_UID\" -c \"$BR_SUDO_PRE; amd64 $_c\"\n"
                + "    return\n"
                + "  fi\n"
                + "  __br_tmp \"$BR_AMD64\"\n"
                + "  [ $# -eq 0 ] && set -- /bin/sh -l\n"
                + "  mkdir -p \"$BR_AMD64_TMP\" 2>/dev/null\n"
                + "  (unset LD_PRELOAD\n"
                + "  export LD_LIBRARY_PATH=\"$BR_QEMU_LIB\" PROOT_TMP_DIR=\"$BR_AMD64_TMP\"\n"
                + "  exec \"$BR_NATIVE/libproot.so\" -q \"$BR_AMD64_Q\" --kill-on-exit --link2symlink --sysvipc -0 \\\n"
                + "    -r \"$BR_AMD64\" -w /root -b /dev -b /proc -b /sys -b /proc/self/fd:/dev/fd \\\n"
                + "    $_bt \\\n"
                + "    ${BR_LINUX_SD:+-b \"$BR_LINUX_SD:/sdcard\"} \\\n"
                + "    /usr/bin/env -i HOME=/root USER=root LOGNAME=root TERM=\"${TERM:-xterm-256color}\" \\\n"
                + "    LANG=C.UTF-8 TMPDIR=\"$_btd\" DISPLAY=:1 \\\n"
                + "    PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \\\n"
                + "    \"$@\")\n"
                + "}\n"
                // X11 の画面を開く (初回は Linux 環境と X サーバーを用意する)。x11 stop で X を終了
                + "x11() {\n"
                + "  case \"$1\" in\n"
                + "    stop) printf '\\036BRX11|stop\\037'; echo 'X サーバーを終了しました' ;;\n"
                + "    addons) printf '\\036BRX11|addons\\037'; echo 'Linux の追加機能の画面を開きます' ;;\n"
                + "    '') printf '\\036BRX11|open\\037'; echo 'X11 の画面を開きます。X のアプリは linux で中に入ってから起動します (例: linux xterm &)' ;;\n"
                + "    *) echo '使い方: x11 (画面を開く) / x11 addons (追加機能) / x11 stop (X を終了)' >&2; return 2 ;;\n"
                + "  esac\n"
                + "}\n"
                // Windows のプログラム (64bit の exe) を Wine で動かす。本体は files/wine/wine.sh。
                // root のシェルからは、アプリに合図 (BRWINE|今の場所 GS 引数) を送り、アプリ自身が普通の権限で動かす
                // (su でアプリの番号に戻すだけだと、作ったファイルの SELinux の印が普通のアプリと違ってしまい、
                //  あとで普通のモードから消したり書き換えたりできなくなるため)。
                // wine --reset は、壊れた Windows の環境を消す (root なら root で消すので、前の版が残したものも消せる)
                + "wine() {\n"
                + "  if [ -z \"$BR_WINE\" ] || [ ! -f \"$BR_WINE\" ]; then\n"
                + "    echo 'Wine は使えません (アプリの準備ができていません)' >&2; return 1\n"
                + "  fi\n"
                + "  if [ \"$(id -u)\" = 0 ]; then\n"
                + "    if [ \"$1\" = --reset ]; then\n"
                + "      rm -rf \"${BR_WINE%/*}/prefix\" \"${BR_WINE%/*}/run\" \"${BR_WINE%/*}/../box64/probe\" && echo 'Windows の環境を消しました (次に動かすときに作り直します。D: の中身は残っています)'\n"
                + "      return\n"
                + "    fi\n"
                + "    _c=\n"
                + "    for _a in \"$@\"; do _c=\"$_c '${_a//$_BRQ/$_BRR}'\"; done\n"
                + "    printf '\\036BRWINE|%s\\035%s\\037' \"$PWD\" \"$_c\"\n"
                + "    echo 'Wine はアプリの普通の権限で動かします (root モードでは、Windows のプログラムへの文字の入力はできません)'\n"
                + "    return\n"
                + "  fi\n"
                + "  /system/bin/sh \"$BR_WINE\" \"$@\"\n"
                + "}\n"
                // 擬似 root のシェルに入る (設定の「擬似 root」がオンのとき)。本物の root があっても擬似 root を使う
                + "psu() {\n"
                + "  if [ -z \"$BR_PSEUDO_DIR\" ]; then\n"
                + "    echo '擬似 root はオフです。設定 →「擬似 root」をオンにして、新しいコマンドプロンプトを開いてください' >&2; return 1\n"
                + "  fi\n"
                + "  BR_PSEUDO_ONLY=1 asroot \"${*:-/system/bin/sh}\"\n"
                + "}\n"
                // 設定「本物の root の代わりに擬似 root を使う」: su と打っても擬似 root にする
                + "if [ -n \"$BR_PSEUDO_ONLY\" ] && [ -n \"$BR_PSEUDO_DIR\" ]; then\n"
                + "su() {\n"
                + "  case \"$1\" in\n"
                + "    -c) shift; psu \"$*\";;\n"
                + "    ''|-|root|-l|--login) psu;;\n"
                + "    *) echo '擬似 root にしているので、ほかの利用者にはなれません (設定 →「擬似 root」)' >&2; return 1;;\n"
                + "  esac\n"
                + "}\n"
                + "fi\n"
                // PowerShell (「追加機能」から入れる Linux 版の PowerShell 7)。本体は files/powershell/pwsh.sh
                + "pwsh() {\n"
                + "  if [ -z \"$BR_PWSH\" ] || [ ! -f \"$BR_PWSH\" ]; then\n"
                + "    echo 'PowerShell は入っていません。「追加機能」(Linux の追加機能の画面) から入れてください' >&2; return 1\n"
                + "  fi\n"
                + "  /system/bin/sh \"$BR_PWSH\" \"$@\"\n"
                + "}\n"
                + "powershell() {\n"
                + "  pwsh \"$@\"\n"
                + "}\n"
                // Windows の DLL の中の関数を呼ぶ (Wine に付いている rundll32.exe。Wine は追加機能から入れる)
                + "rundll32() {\n"
                + "  wine rundll32 \"$@\"\n"
                + "}\n"
                // C のソースから bionic 用・glibc 用の実行ファイルを作る (中身は bash のスクリプト)
                + "mkexe() {\n"
                + "  if [ -z \"$BR_MKEXE\" ] || [ ! -f \"$BR_MKEXE\" ]; then\n"
                + "    echo 'mkexe は 64bit の ARM 端末だけで使えます' >&2; return 1\n"
                + "  fi\n"
                + "  \"$BR_NATIVE/libbash.so\" \"$BR_MKEXE\" \"$@\"\n"
                + "}\n"
                // どんなプログラムでも、proot (root 不要) を通して動かす。-l は Linux 環境の中、-a は amd64 の Linux 環境の中。
                // 端末の場所 (/data・/storage・/system) は、環境の中でも同じ場所に見せる。
                // root のシェルからは、linux と同じくアプリの権限に戻して動かす
                + "prun() {\n"
                + "  _m=\n"
                + "  case \"$1\" in\n"
                + "    -l) _m=l; shift;;\n"
                + "    -a) _m=a; shift;;\n"
                + "    ''|-h|--help)\n"
                + "      echo '使い方: prun [-l|-a] プログラム [引数...]'\n"
                + "      echo '  proot を通して動かす (root 不要)。静的リンクのものなど、そのままでは動かないときに'\n"
                + "      echo '  -l  Linux 環境 (Alpine) の中で動かす (musl 用など)'\n"
                + "      echo '  -a  amd64 の Linux 環境の中で、QEMU を通して動かす (PC 用の x86_64)'\n"
                + "      [ -n \"$1\" ]; return 2;;\n"
                + "  esac\n"
                + "  _p=\"$1\"; _pn=\"$1\"; shift\n"
                + "  case \"$_p\" in\n"
                + "    */*) ;;\n"
                + "    *) _p=$(command -v -- \"$_p\" 2>/dev/null); case \"$_p\" in /*) ;; *) _p=;; esac;;\n"
                + "  esac\n"
                + "  if [ -z \"$_p\" ] || [ ! -f \"$_p\" ]; then echo \"prun: 見つかりません: $_pn\" >&2; return 127; fi\n"
                + "  _p=\"$(cd \"$(dirname \"$_p\")\" 2>/dev/null && pwd -P)/${_p##*/}\"\n"
                + "  if [ ! -x \"$BR_NATIVE/libproot.so\" ]; then echo 'prun: proot が見つかりません' >&2; return 126; fi\n"
                + "  case $_m in\n"
                + "    l) _r=\"$BR_LINUX\"; [ -e \"$_r/bin/busybox\" ] || { echo 'prun: Linux 環境がまだありません (x11 と打つと準備します)' >&2; return 126; };;\n"
                + "    a) _r=\"$BR_AMD64\"; [ -e \"$_r/bin/busybox\" ] || { echo 'prun: amd64 の Linux 環境がありません (x11 addons から入れてください)' >&2; return 126; }\n"
                + "       [ -f \"${BR_AMD64_Q##* }\" ] || { echo 'prun: x86_64 用の QEMU がありません (x11 addons の「CPU エミュレータ」)' >&2; return 126; };;\n"
                + "  esac\n"
                + "  if [ -n \"$_m\" ] && [ \"$(id -u)\" = 0 ] && [ -n \"$BR_APP_UID\" ] && [ \"$BR_APP_UID\" != 0 ]; then\n"
                + "    _c=\"prun -$_m '${_p//$_BRQ/$_BRR}'\"\n"
                + "    for _a in \"$@\"; do _c=\"$_c '${_a//$_BRQ/$_BRR}'\"; done\n"
                + "    \"${BR_SU:-su}\" \"$BR_APP_UID\" -c \"$BR_SUDO_PRE; cd '${PWD//$_BRQ/$_BRR}' 2>/dev/null; $_c\"\n"
                + "    return\n"
                + "  fi\n"
                + "  (unset LD_PRELOAD\n"
                + "  export PROOT_LOADER=\"$BR_NATIVE/libproot-loader.so\"\n"
                + "  [ -f \"$BR_NATIVE/libproot-loader32.so\" ] && export PROOT_LOADER_32=\"$BR_NATIVE/libproot-loader32.so\"\n"
                + "  export PROOT_TMP_DIR=\"${PROOT_TMP_DIR:-$TMPDIR}\"\n"
                + "  _q=\n"
                + "  if [ \"$_m\" = a ]; then export LD_LIBRARY_PATH=\"$BR_QEMU_LIB\" PROOT_TMP_DIR=\"$BR_AMD64_TMP\"; _q=\"$BR_AMD64_Q\"; fi\n"
                + "  mkdir -p \"$PROOT_TMP_DIR\" 2>/dev/null\n"
                + "  if [ -z \"$_m\" ]; then exec \"$BR_NATIVE/libproot.so\" --kill-on-exit -w \"$PWD\" \"$_p\" \"$@\"; fi\n"
                + "  exec \"$BR_NATIVE/libproot.so\" ${_q:+-q \"$_q\"} --kill-on-exit --link2symlink -r \"$_r\" \\\n"
                + "    -b /dev -b /proc -b /sys -b /proc/self/fd:/dev/fd -b /data -b /storage -b /system \\\n"
                + "    ${BR_LINUX_SD:+-b \"$BR_LINUX_SD:/sdcard\"} -w \"$PWD\" \"$_p\" \"$@\")\n"
                + "}\n"
                // root のシェルは補助ライブラリ (LD_PRELOAD) を自分には読み込んでいないので、cd (シェルの中の命令) で
                // /root・/opt・/root/Androidsysfile へ移れるよう、場所を直してから移る
                + "if [ \"$(id -u)\" = 0 ] && [ -n \"$BR_ROOT_DIR\" ]; then\n"
                + "cd() {\n"
                + "  case \"$1\" in\n"
                + "    /root/Androidsysfile) builtin cd /;;\n"
                + "    /root/Androidsysfile/*) builtin cd \"/${1#/root/Androidsysfile/}\";;\n"
                + "    /root) builtin cd \"$BR_ROOT_DIR\";;\n"
                + "    /root/*) builtin cd \"$BR_ROOT_DIR/${1#/root/}\";;\n"
                + "    /opt) builtin cd \"$BR_OPT_DIR\";;\n"
                + "    /opt/*) builtin cd \"$BR_OPT_DIR/${1#/opt/}\";;\n"
                + "    *) builtin cd \"$@\";;\n"
                + "  esac\n"
                + "}\n"
                + "fi\n"
                + "help() {\n"
                + "cat <<'BR_HELP_END'\n"
                + "使える主な命令 (Windows 風の名前 = 実際に動くコマンド)\n"
                + "  dir [場所]        一覧を表示 (ls -la)\n"
                + "  cd 場所           フォルダを移動   例: cd /system   cd /sdcard\n"
                + "  type ファイル     中身を表示 (cat)\n"
                + "  copy 元 先        コピー (cp -R)\n"
                + "  move 元 先        移動 (mv)\n"
                + "  ren 元 新しい名前 名前の変更 (mv)\n"
                + "  del ファイル      削除 (rm)\n"
                + "  md フォルダ       フォルダを作る (mkdir -p)\n"
                + "  rd フォルダ       空のフォルダを消す (rmdir)\n"
                + "  cls               画面を消す\n"
                + "  ver               バージョンを表示\n"
                + "  /su               root モードに切り替える (シェルを root で起動し直す)\n"
                + "  /exsu             普通のモード (アプリの権限) に戻す\n"
                + "  /psu              擬似 root モード (プロンプトは @。本物の root ではなく、変更は専用領域に入る)\n"
                + "  /run ファイル     ソースをそのまま実行 (html js ts go py lua swift sh)。\n"
                + "                    後ろに game でゲームモード、run で実行モード (省くと選べる)\n"
                + "  br help           画面の上への表示・自動操作・強制終了 (br コマンドの一覧)\n"
                + "  sudo コマンド     そのコマンドだけ root 権限で実行 (root が無ければ、擬似 root がオンならそれで)\n"
                + "  psu [コマンド]    擬似 root で実行 (設定でオンのとき)。変更は専用領域に入り、本物は変わらない\n"
                + "  /root/Androidsysfile  Android のシステムのファイル (擬似 root なら、ここで書き換えられる)\n"
                + "  bash              bash 5.3 (bash 用のスクリプトは bash ファイル名 か、そのまま実行)\n"
                + "  curl URL          通信 (HTTPS 可。curl -O URL でファイルを保存)\n"
                + "  7z x ファイル     圧縮ファイルを解凍 (7z・rar・zip・cab・iso・exe など)\n"
                + "  7z a 名前.7z 対象 圧縮 (7z l で中身の一覧)\n"
                + "  yara ルール 対象  YARA ルールでファイルを調べる (フォルダの中すべては yara -r)\n"
                + "                    例: yara $BR_YARA_RULES/my.yar /sdcard/Download/app\n"
                + "  macho ファイル    Mac (Apple シリコン・arm64 と Intel Mac・x86_64) のコマンドのプログラムを動かす\n"
                + "                    (C++・Objective-C も可・AppKit の窓は一部だけ。Intel Mac 用は x86_64 の QEMU の上で動くので遅い)\n"
                + "  mkexe [ソース.c]  C のソースから実行ファイルを作る (bionic 用・glibc 用)。mkexe help で使い方\n"
                + "  x11               X11 (Xサーバー) の画面を開く。初回は Linux 環境と X を用意する\n"
                + "  x11 addons        Linux の追加機能 (ブラウザなど) を選んでダウンロードする画面\n"
                + "  linux [コマンド]  Linux 環境 (Alpine) に入る / 中でコマンドを動かす。\n"
                + "                    X のアプリもここから: linux xterm &   linux apk add xeyes\n"
                + "  prun [-l|-a] プログラム [引数]\n"
                + "                    proot を通して動かす (root 不要。静的リンクのものなど)。\n"
                + "                    -l で Linux 環境の中、-a で amd64 の Linux 環境の中 (QEMU)\n"
                + "  wine 名前.exe     Windows のプログラム (64bit の exe) を Wine で動かす。\n"
                + "                    例: wine cmd /c echo hello   wine notepad   (Wine は x11 addons から入れる)\n"
                + "  rundll32 ファイル.dll,関数名 [引数]\n"
                + "                    Windows の DLL の中の関数を呼ぶ (Wine の rundll32)。\n"
                + "                    例: rundll32 tool.dll,Start   rundll32 shell32.dll,Control_RunDLL\n"
                + "  pwsh / powershell PowerShell 7 (x11 addons から入れる)。例: pwsh -c Get-Date   pwsh 名前.ps1\n"
                + "                    Wine の中の powershell.exe からも、これが動く\n"
                + "  exit              シェルを終了 (「再起動」で起動し直せる)\n"
                + "区切りは \\ ではなく / です。ドライブ名 (C:) はありません。\n"
                + "Linux のコマンド (ls, cat, grep, ps, mount, pm, getprop など) もそのまま使えます。\n"
                + "BR_HELP_END\n"
                + "}\n";
    }
}
