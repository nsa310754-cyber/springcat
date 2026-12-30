#!/bin/bash
# Bionic Runner PC — Linux 側のセットアップ (WSL ディストリの中で root として実行される)
#
# 作るもの:
#   glibc   … Ubuntu 24.04 そのもの (ディストリの土台)。apt でソフトを足せる。
#   bionic  … /system に Android 9 の bionic (linker64 / libc.so 等) を置く。
#             Android 用にビルドされた ELF がそのまま起動する。
#   Termux  … /data/data/com.termux/files/usr に Termux の環境一式 (bionic で動く
#             bash・apt・pkg)。`termux` コマンドで入る。
#   他の CPU … qemu-user で、x86_64 PC なら ARM64 / ARM の Android・Linux 用 ELF も動かす。
#
# 何度実行してもよい (済んでいる手順は飛ばす)。ISO イメージは一切使わない:
# 入手するのは Ubuntu の rootfs (tar.gz)、Termux の .deb / bootstrap.zip、apt のパッケージのみ。
#
# 行頭が "@@" の行は Windows 側の画面が進捗表示に使う目印。

set -euo pipefail
export DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 LC_ALL=C.UTF-8

SETUP_VERSION=5
BR=/opt/bionic-runner
TERMUX_APP=/data/data/com.termux
ROOTFS=$TERMUX_APP/files
PREFIX=$ROOTFS/usr
THOME=$ROOTFS/home
TERMUX_REPO=https://packages-cf.termux.dev/apt/termux-main
TERMUX_BOOTSTRAP_LATEST=https://github.com/termux/termux-packages/releases/latest/download
TERMUX_BOOTSTRAP_PINNED=https://github.com/termux/termux-packages/releases/download/bootstrap-2026.11.15-r1%2Bapt.android-7
UBUNTU_BASE=https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release
WORK=/var/cache/bionic-runner
TUID=1000
LUSER=user   # 一般ユーザー (uid 1000)。Windows の管理者で起動したときだけ root を使う

step() { echo "@@STEP $*"; }
info() { echo "  $*"; }
die()  { echo "@@ERROR $*"; exit 1; }
trap 'echo "@@ERROR ${BASH_COMMAND} で失敗しました (行 $LINENO)"' ERR

fetch() { # fetch URL 保存先 — 失敗したら 3 回まで再試行
	curl -fL --retry 3 --retry-delay 3 --connect-timeout 30 -sS -o "$2.part" "$1"
	mv "$2.part" "$2"
}

HOST=$(uname -m)
case "$HOST" in
	x86_64)  FOREIGN=aarch64 ; UB_FOREIGN=arm64 ;;
	aarch64) FOREIGN=x86_64  ; UB_FOREIGN=amd64 ;;
	*) die "この CPU ($HOST) には対応していません (x86_64 / aarch64 のみ)" ;;
esac

mkdir -p "$BR/bin" "$BR/sysroot" "$WORK"

# ---------------------------------------------------------------- 1. 基本設定
step "1/8 WSL の設定"
cat > /etc/wsl.conf <<'EOF'
# Bionic Runner PC が作成
[boot]
systemd=false

[user]
# 普段は一般ユーザー ($)。root (#) は Bionic Runner PC を「管理者として実行」したとき
default=user

[interop]
# Windows 側の PATH を混ぜない (Linux のコマンドが Windows の同名コマンドに負けないように)
appendWindowsPath=false
EOF

cat > /etc/profile.d/bionic-runner.sh <<EOF
# Bionic Runner PC
export PATH="$BR/bin:\$PATH"
export LANG=\${LANG:-C.UTF-8}
EOF
echo "bionic-runner" > /etc/hostname 2>/dev/null || true

# ------------------------------------------------------- 2. glibc 側のパッケージ
step "2/8 Ubuntu (glibc) のパッケージを入れています"
apt_install() { # 入っていないものだけ入れる。dpkg の細かい出力は省く
	local need="" p
	for p in "$@"; do dpkg -s "$p" >/dev/null 2>&1 || need="$need $p"; done
	[ -n "$need" ] || return 0
	[ -n "${APT_UPDATED:-}" ] || { apt-get update -qq; APT_UPDATED=1; }
	# shellcheck disable=SC2086
	apt-get install -y -qq -o Dpkg::Use-Pty=0 --no-install-recommends $need 2>&1 \
		| { grep -vE '^(Selecting|Preparing|Unpacking|Setting up|Processing|Created symlink|\(Reading|update-alternatives|debconf)' || true; }
	apt-get clean
}
apt_install ca-certificates curl unzip xz-utils file procps psmisc less nano musl qemu-user-static
info "$(getconf GNU_LIBC_VERSION) / musl / qemu-user"

# ------------------------------------------- 3. 画面・音のライブラリ (ゲーム・アプリ用)
# WSLg (Windows 11 / 新しい WSL) が Linux の画面と音を Windows のウィンドウ・スピーカーへつなぐ。
# アプリ側に要る共通ライブラリを入れておく: OpenGL / Vulkan (GPU は mesa の d3d12 経由)、
# X11 / Wayland、SDL2、OpenAL、PulseAudio、GTK3、Electron 系 (nss など)、日本語フォント
step "3/8 画面・音のライブラリ (ゲーム・アプリ用) を入れています"
GUI_LIBS="libgl1 libegl1 libgles2 libglx-mesa0 libgl1-mesa-dri libglu1-mesa mesa-vulkan-drivers
	libvulkan1 libgbm1 libx11-6 libx11-xcb1 libxext6 libxrandr2 libxcursor1 libxi6 libxinerama1
	libxxf86vm1 libxss1 libxkbcommon0 libxkbcommon-x11-0 libxcomposite1 libxdamage1 libxfixes3
	libxshmfence1 libwayland-client0 libwayland-cursor0 libwayland-egl1 libdecor-0-0
	libsdl2-2.0-0 libopenal1 libasound2t64 libpulse0 libfreetype6 fontconfig fonts-dejavu-core
	fonts-ipafont-gothic libgtk-3-0t64 libnss3 libatk-bridge2.0-0t64 libcups2t64 libgomp1"
# shellcheck disable=SC2086
apt_install $GUI_LIBS
info "OpenGL / Vulkan / SDL2 / GTK3 / PulseAudio / 日本語フォント"

# ------------------------------------------------- Termux パッケージ解決の下準備
declare -A PKG_FILE PKG_DEPS
read_index() { # read_index arch — Termux の Packages 一覧から名前→ファイル・依存を読む
	local arch=$1 idx="$WORK/Packages-$1"
	PKG_FILE=(); PKG_DEPS=()
	if [ ! -s "$idx" ] || [ -n "$(find "$idx" -mmin +720 2>/dev/null)" ]; then
		fetch "$TERMUX_REPO/dists/stable/main/binary-$arch/Packages" "$idx"
	fi
	local name file deps
	while IFS=$'\t' read -r name file deps; do
		PKG_FILE[$name]=$file
		PKG_DEPS[$name]=$deps
	done < <(awk '
		/^Package: /  { n=$2 }
		/^Filename: / { f=$2 }
		/^Depends: /  { sub(/^Depends: /, ""); d=$0 }
		/^$/ { if (n != "") print n "\t" f "\t" d; n=""; f=""; d="" }
		END  { if (n != "") print n "\t" f "\t" d }' "$idx")
}

dep_names() { # "a (>= 1), b | c" → "a b"
	echo "$1" | tr ',' '\n' | sed -E 's/\|.*//; s/\(.*\)//; s/[[:space:]]//g' | grep -v '^$' || true
}

get_deb() { # get_deb arch name → .deb のパスを表示
	local file=${PKG_FILE[$2]:-}
	[ -n "$file" ] || die "Termux のパッケージ $2 ($1) が見つかりません"
	local out="$WORK/$1-$(basename "$file")"
	[ -s "$out" ] || fetch "$TERMUX_REPO/$file" "$out"
	echo "$out"
}

# Termux の dpkg に「インストール済み」と記録しながら展開する (termux-docker と同じやり方)
declare -A DONE
termux_install() { # termux_install name
	local name=$1 dep deb tmp
	[ -n "${DONE[$name]:-}" ] && return 0
	DONE[$name]=1
	if grep -qx "Package: $name" "$PREFIX/var/lib/dpkg/status" 2>/dev/null; then return 0; fi
	for dep in $(dep_names "${PKG_DEPS[$name]:-}"); do termux_install "$dep"; done
	info "Termux: $name"
	deb=$(get_deb "$HOST" "$name")
	dpkg-deb -x "$deb" /
	tmp=$(mktemp -d)
	dpkg-deb -e "$deb" "$tmp"
	dpkg-deb -c "$deb" | awk '{ p=$6; sub(/^\./, "", p); if (p == "/") p="/."; sub(/\/$/, "", p); print p }' \
		> "$PREFIX/var/lib/dpkg/info/$name.list"
	{ cat "$tmp/control"; echo "Status: install ok installed"; echo; } >> "$PREFIX/var/lib/dpkg/status"
	for f in conffiles postinst postrm preinst prerm; do
		[ -f "$tmp/$f" ] && cp "$tmp/$f" "$PREFIX/var/lib/dpkg/info/$name.$f"
	done
	rm -rf "$tmp"
}

# ------------------------------------------------- 3. Termux bootstrap (bionic)
step "4/8 Termux の基本環境 (bionic) を展開しています"
if [ ! -x "$PREFIX/bin/bash" ]; then
	zip="$WORK/bootstrap-$HOST.zip"
	if [ ! -s "$zip" ]; then
		fetch "$TERMUX_BOOTSTRAP_LATEST/bootstrap-$HOST.zip" "$zip" \
			|| fetch "$TERMUX_BOOTSTRAP_PINNED/bootstrap-$HOST.zip" "$zip"
	fi
	rm -rf "$PREFIX"
	mkdir -p "$PREFIX"
	unzip -q "$zip" -d "$PREFIX"
	( cd "$PREFIX"
	  while IFS= read -r line; do
		dest=${line%%←*}; link=${line#*←}
		mkdir -p "$(dirname "$link")"
		ln -sfn "$dest" "$link"
	  done < SYMLINKS.txt
	  rm -f SYMLINKS.txt )
	chmod -R u+rwX "$PREFIX"
	find "$PREFIX/bin" "$PREFIX/libexec" -type f -exec chmod 755 {} + 2>/dev/null || true
	[ -d "$PREFIX/lib/apt" ] && find "$PREFIX/lib/apt" -type f -exec chmod 755 {} +
	rm -f "$zip"
fi
mkdir -p "$THOME" "$PREFIX/tmp" "$TERMUX_APP/cache"

# -------------------------------------------------- 4. bionic (/system) を置く
step "5/8 Android の bionic (linker64 / libc.so) を入れています"
read_index "$HOST"
termux_install aosp-libs
termux_install aosp-utils
termux_install libandroid-stub
if [ ! -L /system ]; then
	rm -rf /system
	ln -s "data/data/com.termux/files/usr/opt/aosp" /system
fi
[ -x /system/bin/linker64 ] || die "/system/bin/linker64 がありません"
# 一般ユーザー (uid 1000)。Linux の端末ではこのユーザー ($)、Termux もこの uid で動かす。
# termux-docker と同様、Termux 側の apt で /system を更新できるよう Termux 一式はこの uid の持ち物にする
if getent passwd termux >/dev/null; then   # セットアップ v1 で作った名前を変える
	usermod -l $LUSER -d /home/$LUSER -s /bin/bash termux
	groupmod -n $LUSER termux
fi
getent group $LUSER >/dev/null || groupadd -g $TUID $LUSER
getent passwd $LUSER >/dev/null || useradd -u $TUID -g $TUID -d /home/$LUSER -s /bin/bash -M $LUSER
mkdir -p /home/$LUSER
[ -e /home/$LUSER/.profile ] || cp -a /etc/skel/. /home/$LUSER/ 2>/dev/null || true
chown -R $TUID:$TUID /home/$LUSER "$ROOTFS" "$TERMUX_APP/cache"
chmod 755 /data /data/data "$TERMUX_APP"
find -L /system -type f -perm /111 -exec chmod 755 {} + 2>/dev/null || true

# ------------------------------------------- 5. 他の CPU 用 (qemu-user + sysroot)
step "6/8 他の CPU ($FOREIGN) 用の環境を入れています"
# どの CPU でも入れられる共通処理を書き出して読み込む (ARM32/RISC-V/PowerPC/IBM Z など)
mkdir -p "$BR/lib"
cat > "$BR/lib/cpu-lib.sh" <<'CPULIB'
# Bionic Runner PC — 他の CPU (qemu-user) の共通処理。setup.sh と br-cpu が読み込む。
: "${BR:=/opt/bionic-runner}"
: "${CPU_UBUNTU_BASE:=https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release}"
CPU_WORK="$BR/work"
mkdir -p "$CPU_WORK" "$BR/sysroot" "$BR/lib" 2>/dev/null || true

# 画面・音のライブラリ (ゲーム・アプリ用)。setup.sh の GUI_LIBS と同じ
CPU_GUI_LIBS="libgl1 libegl1 libgles2 libglx-mesa0 libgl1-mesa-dri libglu1-mesa mesa-vulkan-drivers
  libvulkan1 libgbm1 libx11-6 libx11-xcb1 libxext6 libxrandr2 libxcursor1 libxi6 libxinerama1
  libxxf86vm1 libxss1 libxkbcommon0 libxkbcommon-x11-0 libxcomposite1 libxdamage1 libxfixes3
  libxshmfence1 libwayland-client0 libwayland-cursor0 libwayland-egl1 libdecor-0-0
  libsdl2-2.0-0 libopenal1 libasound2t64 libpulse0 libfreetype6 fontconfig fonts-dejavu-core
  fonts-ipafont-gothic libgtk-3-0t64 libnss3 libatk-bridge2.0-0t64 libcups2t64 libgomp1"

# 対応する CPU の表: 名前  e_machine  ビット  エンディアン  qemu名  Ubuntu名  説明
cpu_table() {
  cat <<'TSV'
aarch64 183 64 le aarch64 arm64   ARM64 (スマホ・ラズベリーパイ・Apple Silicon 等)
arm     40  32 le arm     armhf   ARM32 (古いスマホ・ラズベリーパイ 等)
x86_64  62  64 le x86_64  amd64   x86-64 / AMD64 (普通の PC)
riscv64 243 64 le riscv64 riscv64 RISC-V 64bit
ppc64le 21  64 le ppc64le ppc64el PowerPC 64bit (リトルエンディアン)
s390x   22  64 be s390x   s390x   IBM Z メインフレーム (s390x)
TSV
}
cpu_names()   { cpu_table | awk 'NF{print $1}'; }
cpu_field()   { cpu_table | awk -v n="$1" -v c="$2" '$1==n{print $c}'; }  # c は 2..6
cpu_display() { cpu_table | awk -v n="$1" '$1==n{for(i=7;i<=NF;i++)printf "%s%s",$i,(i<NF?" ":"\n")}'; }
cpu_known()   { cpu_table | awk -v n="$1" '$1==n{found=1} END{exit found?0:1}'; }

cpu_fetch() { # url dest
  curl -fL --retry 3 --retry-delay 3 --connect-timeout 30 -sS -o "$2.part" "$1" && mv "$2.part" "$2"
}

# Ubuntu の /lib /bin /sbin は usr/ へのリンク。普通のフォルダーになっていたら中身を usr/ へ移して戻す
cpu_fix_links() {
  sr=$1
  for d in bin sbin lib; do
    if [ -d "$sr/$d" ] && [ ! -L "$sr/$d" ] && [ -d "$sr/usr/$d" ]; then
      cp -a "$sr/$d/." "$sr/usr/$d/" && rm -rf "$sr/$d" && ln -s "usr/$d" "$sr/$d"
    fi
  done
}

# apt-<名前> コマンドを書く: その CPU 用の sysroot に .deb のライブラリを入れる
cpu_write_apt() { # name
  name=$1; ub=$(cpu_field "$name" 6); sr="$BR/sysroot/$name"
  cat > "/usr/local/bin/apt-$name" <<APTEOF
#!/bin/sh
# apt-$name — $name 用の Linux (sysroot) にライブラリを入れる (PC の apt で .deb を取り、sysroot に展開)
#   apt-$name install パッケージ…   /   search 言葉   /   show パッケージ   /   update
set -e
SR="$sr"; ARCH="$ub"
[ "\$(id -u)" = 0 ] || { echo "apt-$name: root で実行してください (Bionic Runner PC を管理者として実行)" >&2; exit 1; }
mkdir -p "\$SR/var/lib/apt/lists/partial" "\$SR/var/cache/apt/archives/partial"
apt_sr() {
  "\$@" -o Dir="\$SR/" -o Dir::State::status="\$SR/var/lib/dpkg/status" \\
    -o Dir::Bin::Methods=/usr/lib/apt/methods -o Dir::Bin::dpkg=/usr/bin/dpkg \\
    -o APT::Architecture="\$ARCH" -o APT::Architectures::="\$ARCH" \\
    -o Debug::NoLocking=1 -o APT::Sandbox::User=root -o Dir::Log=/tmp
}
update() { apt_sr apt-get -qq update; }
fix_links() {
  for d in bin sbin lib; do
    if [ -d "\$SR/\$d" ] && [ ! -L "\$SR/\$d" ] && [ -d "\$SR/usr/\$d" ]; then
      cp -a "\$SR/\$d/." "\$SR/usr/\$d/" && rm -rf "\$SR/\$d" && ln -s "usr/\$d" "\$SR/\$d"
    fi
  done
}
lists_old() { [ -z "\$(find "\$SR/var/lib/apt/lists" -name '*Packages*' -mmin -1440 2>/dev/null | head -n1)" ]; }
cmd=\${1-}; [ \$# -gt 0 ] && shift
case "\$cmd" in
  update) update ;;
  search|show|policy) lists_old && update; apt_sr apt-cache "\$cmd" "\$@" ;;
  install)
    lists_old && update
    fix_links
    rm -f "\$SR"/var/cache/apt/archives/*.deb
    apt_sr apt-get install -y -qq -d --no-install-recommends "\$@"
    for deb in "\$SR"/var/cache/apt/archives/*.deb; do
      [ -e "\$deb" ] || continue
      name=\$(dpkg-deb -f "\$deb" Package)
      dpkg-deb --fsys-tarfile "\$deb" | tar -x --keep-directory-symlink -C "\$SR"
      awk -v p="\$name" 'BEGIN{RS="";ORS="\\n\\n"} \$0 !~ ("(^|\\n)Package: " p "(\\n|\$)")' \\
        "\$SR/var/lib/dpkg/status" > "\$SR/var/lib/dpkg/status.new"
      { dpkg-deb -f "\$deb"; echo "Status: install ok installed"; echo; } >> "\$SR/var/lib/dpkg/status.new"
      mv "\$SR/var/lib/dpkg/status.new" "\$SR/var/lib/dpkg/status"
      echo "  $name: \$name"
      rm -f "\$deb"
    done
    fix_links ;;
  *) echo "使い方: apt-$name install パッケージ… | search 言葉 | show パッケージ | update" >&2; exit 2 ;;
esac
APTEOF
  chmod 755 "/usr/local/bin/apt-$name"
}

# その CPU の Ubuntu rootfs (glibc) を sysroot に展開する。済んでいれば何もしない
cpu_build_sysroot() { # name
  name=$1; ub=$(cpu_field "$name" 6)
  [ -n "$ub" ] || { echo "不明な CPU: $name" >&2; return 2; }
  sr="$BR/sysroot/$name"
  [ -e "$sr/.ready" ] && { cpu_write_apt "$name"; return 0; }
  rm -rf "$sr"; mkdir -p "$sr"
  tgz=$(curl -fsSL "$CPU_UBUNTU_BASE/" | grep -oE "ubuntu-base-24\.04(\.[0-9]+)?-base-$ub\.tar\.gz" | sort -uV | tail -n1)
  [ -n "$tgz" ] || { echo "Ubuntu base ($ub) が見つかりません" >&2; return 1; }
  cpu_fetch "$CPU_UBUNTU_BASE/$tgz" "$CPU_WORK/$tgz" || { echo "ダウンロードに失敗しました" >&2; return 1; }
  want=$(curl -fsSL "$CPU_UBUNTU_BASE/SHA256SUMS" | awk -v f="$tgz" '{g=$2;sub(/^\*/,"",g)} g==f{print $1}')
  got=$(sha256sum "$CPU_WORK/$tgz" | awk '{print $1}')
  [ -n "$want" ] && [ "$want" = "$got" ] || { echo "$tgz のチェックサムが一致しません" >&2; rm -f "$CPU_WORK/$tgz"; return 1; }
  tar -xzf "$CPU_WORK/$tgz" -C "$sr" --exclude='./dev/*'
  rm -f "$CPU_WORK/$tgz"
  cpu_fix_links "$sr"
  cpu_write_apt "$name"
  touch "$sr/.ready"
}
CPULIB
CPU_UBUNTU_BASE="$UBUNTU_BASE"
. "$BR/lib/cpu-lib.sh"

# 既定の他の CPU ($FOREIGN) の Linux (glibc) を入れる (apt-$FOREIGN もここで作られる)
cpu_build_sysroot "$FOREIGN" || die "他の CPU ($FOREIGN) の準備に失敗しました"
SR="$BR/sysroot/$FOREIGN"

# bionic: Termux の aosp-libs / aosp-utils (その CPU 用) を sysroot の /system に置く (Android 用 ELF のため)
if [ ! -e "$SR/.bionic" ]; then
	read_index "$FOREIGN"
	for p in aosp-libs aosp-utils; do
		x=$(mktemp -d)
		dpkg-deb -x "$(get_deb "$FOREIGN" "$p")" "$x"
		mkdir -p "$SR/system"
		cp -a "$x$PREFIX/opt/aosp/." "$SR/system/"
		rm -rf "$x"
	done
	read_index "$HOST"
	touch "$SR/.bionic"
fi
rm -f "$WORK"/*.deb

# 他の CPU 用のプログラム (スマホで作ったゲーム等) も画面・音を使えるよう、同じライブラリを入れる
if [ ! -e "$SR/.gui-ready" ]; then
	info "他の CPU ($FOREIGN) 用の画面・音のライブラリを入れています"
	# shellcheck disable=SC2086
	/usr/local/bin/apt-$FOREIGN install $GUI_LIBS | tail -n 3
	touch "$SR/.gui-ready"
fi

# --------------------------------------------------------- 6. 便利コマンド
step "7/8 コマンド (termux / brun / bropen) を作っています"
cat > /usr/local/bin/termux <<EOF
#!/bin/sh
# termux [--root] [コマンド…]
#   Termux (bionic) の環境に入る。引数があればそのコマンドを Termux 側で実行する。
#   ふだんは一般ユーザー (uid $TUID、プロンプト \$) で動く。root から呼ぶと自動で uid $TUID に切り替える
#   (Termux の pkg / apt は root では動かないため)。
#   --root を付けると root のまま入る (プロンプト #)。この場合 pkg / apt は使えない。
P=$PREFIX
asroot=
if [ "\${1-}" = --root ]; then asroot=1; shift; fi
me=\$(id -u)
if [ "\$me" != 0 ] && [ "\$me" != $TUID ]; then
	echo "termux: uid \$me からは使えません (root か $LUSER で実行してください)" >&2; exit 1
fi
if [ -n "\$asroot" ] && [ "\$me" != 0 ]; then
	echo "termux: --root は root (Bionic Runner PC を管理者として実行) のときだけ使えます" >&2; exit 1
fi
if grep -q '^nameserver' /etc/resolv.conf 2>/dev/null && [ -w "\$P/etc/resolv.conf" -o "\$me" = 0 ]; then
	# bionic は /etc/resolv.conf を読まないので、WSL の DNS 設定を Termux 側へ写す
	grep '^nameserver' /etc/resolv.conf > "\$P/etc/resolv.conf" 2>/dev/null || true
fi
[ \$# -eq 0 ] && set -- "\$P/bin/login"
cd "$THOME" 2>/dev/null || cd /
set -- env -i ANDROID_DATA=/data ANDROID_ROOT=/system HOME="$THOME" \
	LANG=en_US.UTF-8 PATH="\$P/bin" PREFIX="\$P" TMPDIR="\$P/tmp" \
	TERM="\${TERM:-xterm-256color}" TZ="\${TZ:-UTC}" "\$@"
if [ "\$me" = 0 ] && [ -z "\$asroot" ]; then
	exec setpriv --reuid=$TUID --regid=$TUID --clear-groups "\$@"
fi
if [ -n "\$asroot" ]; then
	# root で作られたファイルが残ると、あとで一般ユーザーの pkg が書き込めなくなるので持ち主を戻す
	"\$@"; rc=\$?
	find "$ROOTFS" -xdev -uid 0 -exec chown -h $TUID:$TUID {} + 2>/dev/null
	exit \$rc
fi
exec "\$@"
EOF
chmod 755 /usr/local/bin/termux

# Termux の初回ログイン時の処理 (bootstrap の後半) を、一般ユーザーで先に済ませておく。
# root で最初にログインすると root の持ち物のファイルができて pkg が壊れるため
SECOND="$PREFIX/etc/termux/termux-bootstrap/second-stage/termux-bootstrap-second-stage.sh"
if [ -x "$SECOND" ] && [ ! -e "$SECOND.lock" ] && [ ! -L "$SECOND.lock" ]; then
	/usr/local/bin/termux "$PREFIX/bin/bash" "$SECOND" >/dev/null 2>&1 || info "Termux の初期化の一部に失敗しました"
fi
chown -R $TUID:$TUID "$ROOTFS"

# brun: ELF の CPU を見て、この PC と違う CPU なら qemu で自動的に動かす (sysroot があれば glibc も)
cat > /usr/local/bin/brun <<'BRUNEOF'
#!/bin/sh
# brun ファイル [引数…] — ELF の CPU を見て、この PC と違う CPU なら qemu で動かす
BR=@BR@
HOST=@HOST@
[ $# -ge 1 ] || { echo "使い方: brun 実行ファイル [引数…]" >&2; exit 2; }
f=$1; [ -e "$f" ] || f=$(command -v "$1") || { echo "brun: $1 が見つかりません" >&2; exit 127; }
shift
# ELF ヘッダ: EI_CLASS(4: 1=32bit 2=64bit)、EI_DATA(5: 1=LE 2=BE)、e_machine(18,2byte)
cls=$(od -An -tu1 -j4 -N1 "$f" 2>/dev/null | tr -d ' ')
end=$(od -An -tu1 -j5 -N1 "$f" 2>/dev/null | tr -d ' ')
b0=$(od -An -tu1 -j18 -N1 "$f" 2>/dev/null | tr -d ' ')
b1=$(od -An -tu1 -j19 -N1 "$f" 2>/dev/null | tr -d ' ')
# e_machine はファイルのエンディアンで入っているので、それに合わせて 2 バイトを組み立てる
if [ "$end" = 2 ]; then m=$(( ${b0:-0} * 256 + ${b1:-0} )); else m=$(( ${b0:-0} + ${b1:-0} * 256 )); fi
a=''
case "$m" in
  62)  a=x86_64 ;;
  3)   a=i386 ;;
  183) a=aarch64 ;;
  40)  a=arm ;;
  243) [ "$cls" = 2 ] && a=riscv64 || a=riscv32 ;;
  21)  [ "$end" = 1 ] && a=ppc64le || a=ppc64 ;;
  22)  a=s390x ;;
esac
# この PC が元から動かせる CPU (本体)
if [ "$HOST" = aarch64 ]; then native=" aarch64 arm "; else native=" x86_64 i386 "; fi
if [ -n "$a" ]; then
  case "$native" in *" $a "*) exec "$f" "$@" ;; esac
fi
SR="$BR/sysroot/$a"
if [ -n "$a" ] && command -v "qemu-$a-static" >/dev/null 2>&1; then
  if [ -d "$SR" ]; then exec "qemu-$a-static" -L "$SR" "$f" "$@"; fi
  exec "qemu-$a-static" "$f" "$@"   # 静的リンクなら sysroot 無しでも動く
fi
echo "brun: この実行ファイルは ${a:-不明な} CPU 用です。「他の CPU」で $a を入れてください (br-cpu add $a)。" >&2
exit 1
BRUNEOF
sed -i "s#@BR@#$BR#g; s#@HOST@#$HOST#g" /usr/local/bin/brun
chmod 755 /usr/local/bin/brun

# br-cpu: 他の CPU 用の Linux を入れる / 消す (br-cpu list / add <CPU> / remove <CPU>)
cat > /usr/local/bin/br-cpu <<'BRCPUEOF'
#!/bin/sh
# br-cpu — 他の CPU 用の Linux を入れる / 消す
#   br-cpu list              入れられる CPU と、入っているかの一覧
#   br-cpu add <CPU> [--gui] その CPU 用の Linux を入れる (--gui で画面・音のライブラリも)
#   br-cpu remove <CPU>      消す
. @BR@/lib/cpu-lib.sh
HOST=@HOST@
native_list() { if [ "$HOST" = aarch64 ]; then echo "aarch64 arm"; else echo "x86_64 i386"; fi; }
is_native() { case " $(native_list) " in *" $1 "*) return 0;; esac; return 1; }
installed() { [ -e "$BR/sysroot/$1/.ready" ]; }

case "${1-list}" in
  list|ls|"")
    printf '%-8s %-5s %s\n' CPU 状態 説明
    for n in $(cpu_names); do
      if is_native "$n"; then st=本体; elif installed "$n"; then st=済; else st=未; fi
      printf '%-8s %-5s %s\n' "$n" "$st" "$(cpu_display "$n")"
    done ;;
  add|install)
    n=$2; [ -n "$n" ] || { echo "使い方: br-cpu add <CPU名>  (一覧は br-cpu list)" >&2; exit 2; }
    cpu_known "$n" || { echo "不明な CPU: $n  (一覧は br-cpu list)" >&2; exit 2; }
    is_native "$n" && { echo "$n はこの PC 本体の CPU です。qemu は要りません。"; exit 0; }
    echo "== $n ($(cpu_field "$n" 6)) 用の Linux を入れています…"
    cpu_build_sysroot "$n" || { echo "失敗しました。" >&2; exit 1; }
    if [ "${3-}" = --gui ] || [ "${GUI-}" = 1 ]; then
      echo "== $n 用の画面・音のライブラリを入れています (少し時間がかかります)…"
      # shellcheck disable=SC2086
      "/usr/local/bin/apt-$n" install $CPU_GUI_LIBS >/dev/null 2>&1 || echo "  (ライブラリの一部は入りませんでした)"
    fi
    echo "@@CPU-ADDED $n"
    echo "✔ $n を入れました。$n 用の実行ファイルをダブルクリックすれば qemu で動きます。" ;;
  remove|rm|uninstall)
    n=$2; [ -n "$n" ] || { echo "使い方: br-cpu remove <CPU名>" >&2; exit 2; }
    is_native "$n" && { echo "$n は本体の CPU なので消せません。"; exit 1; }
    rm -rf "$BR/sysroot/$n"; rm -f "/usr/local/bin/apt-$n"
    echo "@@CPU-REMOVED $n"
    echo "$n を消しました。" ;;
  *) echo "使い方: br-cpu list | add <CPU> [--gui] | remove <CPU>" >&2; exit 2 ;;
esac
BRCPUEOF
sed -i "s#@BR@#$BR#g; s#@HOST@#$HOST#g" /usr/local/bin/br-cpu
chmod 755 /usr/local/bin/br-cpu

cat > /usr/local/bin/bropen <<'BROPEN'
#!/bin/sh
# bropen [--pause] [--gui] ファイル [引数…]
#   Windows のエクスプローラーや Bionic Runner PC の「開く」から呼ばれる。
#   ファイルのある場所に移動して実行する (ゲームは自分の場所のデータを読むことが多いため)。
#   --pause: 終わったら Enter を待つ (コンソールのウィンドウがすぐ消えないように)
#   --gui:   画面のあるアプリ。画面 (WSLg) が無ければ理由を出して止める
#            (SDL などは画面が無いと黙って「画面なし」で動いてしまうため)
pause= gui=
while :; do
	case "${1-}" in
		--pause) pause=1; shift ;;
		--gui) gui=1; shift ;;
		*) break ;;
	esac
done
if [ -n "$gui" ] && [ -z "${DISPLAY-}" ] && [ -z "${WAYLAND_DISPLAY-}" ]; then
	echo "画面 (WSLg) が使えないため、ウィンドウを出すアプリを起動できません。"
	echo "Windows 11、または最新の WSL (管理者の PowerShell で wsl --update) が必要です。"
	exit 3
fi
f=$1; shift
cd "$(dirname "$f")" 2>/dev/null || true
if [ ! -x "$f" ]; then
	# 実行の印 (x) が無い場所 (USB メモリ等) にあるときは、写してから実行する
	t=$(mktemp -d "${TMPDIR:-/tmp}/bropen.XXXXXX") && cp "$f" "$t/" && f="$t/$(basename "$f")" && chmod 755 "$f"
fi
# AppImage は FUSE が無くても動くよう、展開して実行させる
if [ "$(od -An -c -j8 -N2 "$f" 2>/dev/null | tr -d ' ')" = "AI" ]; then export APPIMAGE_EXTRACT_AND_RUN=1; fi
if [ -n "$pause" ] && [ -z "${DISPLAY-}" ] && [ -z "${WAYLAND_DISPLAY-}" ]; then
	echo "(注意: 画面 (WSLg) が使えない環境です。ウィンドウを出すアプリは起動できません)"
fi
brun "$f" "$@"
rc=$?
if [ -n "$pause" ]; then
	printf '\n[終了しました (終了コード %s)] Enter キーで閉じます' "$rc"
	read -r _ || true
fi
exit $rc
BROPEN
chmod 755 /usr/local/bin/bropen

# ------------------------------------------------------------- 7. 動作確認
step "8/8 動作確認"
ok=1
check() { # check 説明 コマンド…
	local d=$1; shift
	if out=$("$@" 2>&1); then info "✔ $d: $(echo "$out" | head -n1)"; else info "✖ $d: $(echo "$out" | head -n1)"; ok=0; fi
}
check "glibc (Ubuntu)"          /bin/uname -m
check "bionic (/system/bin)"    /system/bin/toybox uname -m
check "Termux (bionic の bash)" /usr/local/bin/termux "$PREFIX/bin/bash" -c 'echo bash $BASH_VERSION'
check "一般ユーザー ($LUSER)"   setpriv --reuid=$TUID --regid=$TUID --clear-groups /bin/sh -c 'echo "uid $(id -u)"'
check "画面のライブラリ"        /bin/sh -c 'ldconfig -p | grep -q libSDL2-2.0.so.0 && ldconfig -p | grep -q libGL.so.1 && echo "SDL2 / OpenGL OK"'
check "他の CPU: bionic ($FOREIGN)" qemu-$FOREIGN-static -L "$SR" "$SR/system/bin/toybox" uname -m
check "他の CPU: 画面のライブラリ" /bin/sh -c "ls $SR/usr/lib/*-linux-gnu/libSDL2-2.0.so.0 >/dev/null && echo 'SDL2 ($FOREIGN) OK'"
check "他の CPU: glibc ($FOREIGN)"  qemu-$FOREIGN-static -L "$SR" "$SR/usr/bin/uname" -m
check "他の CPU を入れる道具 (br-cpu)" /usr/local/bin/br-cpu list

echo "$SETUP_VERSION" > "$BR/.setup-version"
[ "$ok" = 1 ] || echo "@@WARN 一部の確認に失敗しました (上の ✖ を見てください)"
echo "@@DONE"
