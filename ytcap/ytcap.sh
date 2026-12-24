#!/usr/bin/env bash
# ytcap.sh — YouTubeライブ配信をその場で文字起こしして字幕として表示する
#   音を出さずに、内容を字幕で追うためのスクリプト (Termux / Linux)
#
#   使い方:  ./ytcap.sh [オプション] <YouTubeのURL>
#     -m MODEL   tiny / base / small / medium  (既定: base。small は精度↑・速度↓)
#     -l LANG    言語 ja / en / auto ...       (既定: ja)
#     -s SEC     1つの字幕の最大秒数          (既定: 8。話の切れ目で自動的に区切ります)
#     -t N       スレッド数                   (既定: CPUコア数)
#     -o FILE    字幕をファイルにも保存        (既定: ~/ytcap-日時.txt)
#     -c FILE    cookies.txt (「ボットでないことを確認」と出るとき)
#     -f         YouTube以外: ファイル/URLを ffmpeg で直接読む
#     --setup    必要なものの導入だけ行う
#
#   初回は ffmpeg・yt-dlp・whisper.cpp の導入とモデルのダウンロードを自動で行います。
set -u

HOME_DIR="${YTCAP_HOME:-$HOME/.ytcap}"
WHISPER_DIR="$HOME_DIR/whisper.cpp"
MODEL=base LANG_=ja SEG=8 COOKIES="" THREADS="$(nproc 2>/dev/null || echo 4)" OUT="" DIRECT=0 SETUP_ONLY=0 URL=""

usage() { sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }
say()  { printf '\033[2m%s\033[0m\n' "$*" >&2; }
die()  { printf '\033[31mエラー: %s\033[0m\n' "$*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    -m) MODEL="$2"; shift 2 ;;
    -l) LANG_="$2"; shift 2 ;;
    -s) SEG="$2"; shift 2 ;;
    -t) THREADS="$2"; shift 2 ;;
    -o) OUT="$2"; shift 2 ;;
    -c) COOKIES="$2"; shift 2 ;;
    -f) DIRECT=1; shift ;;
    --setup) SETUP_ONLY=1; shift ;;
    -h|--help) usage 0 ;;
    -*) die "不明なオプション: $1" ;;
    *) URL="$1"; shift ;;
  esac
done
case "$MODEL" in tiny|base|small|medium|large-v3-turbo) ;; *) die "モデルは tiny/base/small/medium/large-v3-turbo"; esac

IS_TERMUX=0; [ -n "${TERMUX_VERSION:-}" ] || [ -d /data/data/com.termux/files/usr ] && IS_TERMUX=1

# ------------------------------------------------------------------ setup
install_pkgs() {
  local need=()
  command -v ffmpeg >/dev/null || need+=(ffmpeg)
  command -v git    >/dev/null || need+=(git)
  command -v cmake  >/dev/null || need+=(cmake)
  command -v make   >/dev/null || need+=(make)
  if [ $IS_TERMUX = 1 ]; then
    command -v clang   >/dev/null || need+=(clang)
    command -v python  >/dev/null || need+=(python)
    if [ ${#need[@]} -gt 0 ]; then say "導入: ${need[*]}"; pkg install -y "${need[@]}" || die "pkg install に失敗"; fi
  else
    command -v g++ >/dev/null || command -v clang++ >/dev/null || need+=(g++)
    command -v python3 >/dev/null || need+=(python3)
    if [ ${#need[@]} -gt 0 ]; then
      say "導入: ${need[*]}"
      local SUDO=""; [ "$(id -u)" != 0 ] && SUDO=sudo
      if command -v apt-get >/dev/null; then $SUDO apt-get update -qq && $SUDO apt-get install -y "${need[@]}" || die "apt-get に失敗"
      elif command -v dnf >/dev/null; then $SUDO dnf install -y "${need[@]}" || die "dnf に失敗"
      elif command -v pacman >/dev/null; then $SUDO pacman -S --noconfirm "${need[@]}" || die "pacman に失敗"
      else die "次を手動で入れてください: ${need[*]}"; fi
    fi
  fi
  if [ $DIRECT = 0 ] && ! command -v yt-dlp >/dev/null && [ ! -x "$HOME_DIR/yt-dlp" ]; then
    say "導入: yt-dlp"
    mkdir -p "$HOME_DIR"
    if [ $IS_TERMUX = 1 ]; then pip install -U yt-dlp >/dev/null || die "yt-dlp の導入に失敗"
    else curl -fsSL -o "$HOME_DIR/yt-dlp" https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp \
         && chmod +x "$HOME_DIR/yt-dlp" || die "yt-dlp のダウンロードに失敗"; fi
  fi
}

build_whisper() {
  WCLI="$WHISPER_DIR/build/bin/whisper-cli"
  [ -x "$WCLI" ] && return
  say "whisper.cpp をビルドします (初回のみ・数分かかります)"
  mkdir -p "$HOME_DIR"
  [ -d "$WHISPER_DIR/.git" ] || git clone -q --depth 1 https://github.com/ggml-org/whisper.cpp "$WHISPER_DIR" || die "whisper.cpp の取得に失敗"
  ( cd "$WHISPER_DIR" &&
    cmake -B build -DCMAKE_BUILD_TYPE=Release -DWHISPER_SDL2=OFF -DWHISPER_BUILD_TESTS=OFF -DBUILD_SHARED_LIBS=OFF >/dev/null &&
    cmake --build build -j "$THREADS" --target whisper-cli >/dev/null ) || die "whisper.cpp のビルドに失敗"
  [ -x "$WCLI" ] || die "whisper-cli が見つかりません"
}

get_model() {
  MPATH="$HOME_DIR/ggml-$MODEL.bin"
  [ -s "$MPATH" ] && return
  say "モデル ($MODEL) をダウンロードします"
  curl -fL --progress-bar -o "$MPATH.part" "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-$MODEL.bin" \
    && mv "$MPATH.part" "$MPATH" || { rm -f "$MPATH.part"; die "モデルのダウンロードに失敗"; }
}

install_pkgs
build_whisper
get_model
[ $SETUP_ONLY = 1 ] && { say "準備完了"; exit 0; }
[ -n "$URL" ] || usage 1

YTDLP="$(command -v yt-dlp || echo "$HOME_DIR/yt-dlp")"
YTOPT=(--no-warnings); [ -n "$COOKIES" ] && YTOPT+=(--cookies "$COOKIES")

# ------------------------------------------------------------------ run
WORK="$(mktemp -d "${TMPDIR:-/tmp}/ytcap.XXXXXX")"
[ -n "$OUT" ] || OUT="$HOME/ytcap-$(date +%Y%m%d-%H%M%S).txt"
PIDS=()
cleanup() {
  for p in "${PIDS[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null; done
  pkill -P $$ 2>/dev/null
  rm -rf "$WORK"
  printf '\n\033[2m字幕は %s に保存しました\033[0m\n' "$OUT" >&2
}
trap cleanup EXIT
trap 'exit 130' INT TERM

LIVE=1
if [ $DIRECT = 0 ]; then
  say "配信情報を取得中…"
  INFO="$("$YTDLP" "${YTOPT[@]}" --print '%(is_live)s|%(title)s' "$URL" 2>&1 | tail -1)"
  case "$INFO" in
    True\|*)  TITLE="${INFO#*|}" ;;
    False\|*|None\|*|NA\|*) LIVE=0; TITLE="${INFO#*|}" ;;
    *) case "$INFO" in *"not a bot"*) die "YouTubeに確認を求められました。ブラウザの cookies.txt を -c で渡してください: $INFO";; esac
       die "動画情報を取得できません: $INFO" ;;
  esac
else
  TITLE="$URL"; LIVE=0
fi

# 16kHz モノラルの生PCMを0.5秒ごとに区切って保存する。番号 N+1 ができたら N は書き終わり。
CH=0.5; CHB=16000   # 1区切り = 0.5秒 = 16000バイト
start_capture() {
  local seg=(-map 0:a:0 -vn -ac 1 -ar 16000 -c:a pcm_s16le -f segment -segment_time "$CH" -segment_format s16le "$WORK/c%07d.raw")
  if [ $DIRECT = 1 ]; then
    ffmpeg -nostdin -loglevel error -re -i "$URL" "${seg[@]}" &
  else
    # 低画質でも音は同じなので、データ量の少ない形式を選ぶ
    "$YTDLP" "${YTOPT[@]}" -q -f 'ba/wa*/w' --no-part -o - "$URL" 2>"$WORK/ytdlp.log" \
      | ffmpeg -nostdin -loglevel error $([ $LIVE = 0 ] && echo -re) -i pipe:0 "${seg[@]}" &
  fi
  PIDS+=($!)
}

# 区切りの音量(dBFS)。-99 は無音
rms_db() { od -An -v -td2 "$1" | awk '{for(i=1;i<=NF;i++){s+=$i*$i;n++}} END{if(n==0||s==0){print -99}else{printf "%.1f", 10*log(s/n/1073741824)/log(10)}}'; }

le() { local v=$1 k; for ((k = 0; k < $2; k++)); do printf "\\x$(printf %02x $(((v >> (8 * k)) & 255)))"; done; }
wav() { # $1=生PCM $2=出力wav
  local n; n=$(wc -c < "$1")
  { printf 'RIFF'; le $((n + 36)) 4; printf 'WAVEfmt '; le 16 4; le 1 2; le 1 2; le 16000 4; le 32000 4; le 2 2; le 16 2
    printf 'data'; le "$n" 4; cat "$1"; } > "$2"
}

# whisper が無音時に出しがちな決まり文句を除く
is_noise() {
  case "$1" in
    ""|" "|"ご視聴ありがとうございました"*|"ご覧いただきありがとうございます"*|"チャンネル登録"*|"字幕"*"提供"*|"(字幕"*|"[音楽]"|"(音楽)"|"♪"*|"[BLANK_AUDIO]"|"(拍手)") return 0 ;;
  esac
  return 1
}

clear 2>/dev/null
printf '\033[1m▶ %s\033[0m\n' "$TITLE"
printf '\033[2mモデル:%s 言語:%s 区切り:%s秒  (Ctrl+C で終了)\033[0m\n\n' "$MODEL" "$LANG_" "$SEG"
printf '# %s\n# %s\n' "$TITLE" "$URL" >> "$OUT"

start_capture
N=0; T0=$(date +%s); LAST=""; WAITED=0
ACC="$WORK/acc.raw"; : > "$ACC"; ACCN=0; LOUD=0; AVG=-30
MAXN=$(awk -v s="$SEG" -v c="$CH" 'BEGIN{print int(s/c)}')

flush() {
  [ $ACCN -eq 0 ] && return
  if [ $LOUD -gt 0 ]; then
    wav "$ACC" "$WORK/u.wav"
    # 短い音声は解析範囲(audio_ctx)を縮めて高速化。1500 = 30秒
    local actx=$(( (ACCN * 25) + 64 )); [ $actx -gt 1500 ] && actx=1500
    local text
    text="$("$WCLI" -m "$MPATH" -l "$LANG_" -t "$THREADS" -nt -np -sns -ac "$actx" ${LAST:+--prompt "$LAST"} -f "$WORK/u.wav" 2>/dev/null \
            | tr -d '\r' | sed 's/^[[:space:]]*//; s/[[:space:]]*$//' | grep -v '^$' | tr '\n' ' ')"
    text="${text% }"
    if ! is_noise "$text" && [ "$text" != "$LAST" ]; then
      LAST="$text"
      local el=$(( $(date +%s) - T0 )); local ts; ts=$(printf '%02d:%02d' $((el / 60)) $((el % 60)))
      printf '\033[2m%s\033[0m  \033[1m%s\033[0m\n' "$ts" "$text"
      printf '%s  %s\n' "$ts" "$text" >> "$OUT"
    fi
  fi
  : > "$ACC"; ACCN=0; LOUD=0
}

while :; do
  cur=$(printf '%s/c%07d.raw' "$WORK" "$N")
  nxt=$(printf '%s/c%07d.raw' "$WORK" $((N + 1)))
  if [ ! -e "$nxt" ]; then
    if ! kill -0 "${PIDS[0]}" 2>/dev/null; then       # 取り込み終了 → 残りを処理して終わり
      if [ ! -e "$cur" ]; then flush; break; fi
    else
      sleep 0.15; WAITED=$((WAITED + 1))
      [ $WAITED -eq 200 ] && [ $N -eq 0 ] && say "音声が届きません… $(tail -1 "$WORK/ytdlp.log" 2>/dev/null)"
      continue
    fi
  fi
  WAITED=0
  # ライブで処理が追いつかないときは古い分を飛ばして最新に合わせる
  if [ $LIVE = 1 ]; then
    newest=$(ls "$WORK"/c*.raw 2>/dev/null | tail -1); newest=${newest##*/c}; newest=$((10#${newest%.raw}))
    if [ $((newest - N)) -gt $((MAXN * 2)) ]; then
      rm -f $(seq -f "$WORK/c%07g.raw" "$N" $((newest - 2)))
      printf '\033[33m  …(処理が追いつかないため %s秒ぶん省略。-m tiny にすると改善)\033[0m\n' "$(awk -v n=$((newest - 1 - N)) -v c="$CH" 'BEGIN{print n*c}')"
      N=$((newest - 1)); : > "$ACC"; ACCN=0; LOUD=0
      continue
    fi
  fi
  db=$(rms_db "$cur")
  cat "$cur" >> "$ACC"; rm -f "$cur"; N=$((N + 1)); ACCN=$((ACCN + 1))
  # 話している区切りの平均音量を追い、それより12dB以上小さければ「切れ目」とみなす
  quiet=$(awk -v d="$db" -v a="$AVG" 'BEGIN{print (d < -50 || d < a - 12) ? 1 : 0}')
  if [ "$quiet" = 0 ]; then
    LOUD=$((LOUD + 1)); AVG=$(awk -v d="$db" -v a="$AVG" 'BEGIN{printf "%.1f", a*0.9 + d*0.1}')
  fi
  if [ $ACCN -ge $MAXN ] || { [ "$quiet" = 1 ] && [ $LOUD -ge 3 ]; }; then flush
  elif [ "$quiet" = 1 ] && [ $LOUD -eq 0 ] && [ $ACCN -ge 2 ]; then : > "$ACC"; ACCN=0   # 無音が続くだけなら捨てる
  fi
done
