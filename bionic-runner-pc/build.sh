#!/bin/sh
# Bionic Runner PC (Windows x64 用) の配る zip を作る。
#   1. Java のソースから BionicRunnerPC.jar (resources/ の machorun・brpcinit も中に入れる)
#   2. launcher/launcher.c から BionicRunnerPC.exe、launcher/brinput.c から brinput.exe (zig cc で Windows 用にビルド)
#   3. Java (Eclipse Temurin 21 の JRE、Windows x64) を取ってきて SHA-256 で照合し、jre/ として入れる
#   4. dist/BionicRunnerPC-<版>-windows-x64.zip
# 必要なもの: JDK 17 以上 (javac・jar)、zig (ZIG に、zig cc を呼ぶ命令。例: "python3 -m ziglang")、curl、unzip、python3
# resources/ の中身は build-native.sh で作る (NDK が要る)
set -eu
cd "$(dirname "$0")"
VERSION=$(sed -n 's/.*String VERSION = "\(.*\)";.*/\1/p' src/site/springcat/bionicrunner/pc/MainWindow.java)
ZIG=${ZIG:-zig}
JRE_URL="https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jre_x64_windows_hotspot_21.0.13.1_2.zip"
JRE_SHA=e15ee1e54a5a3b38027a09cedfa87bc3348d7dd3ce50866dd3d9671d7fffc6c1
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
for f in machorun-aarch64 brpcinit-aarch64; do
    [ -f "resources/$f" ] || { echo "resources/$f がありません。先に build-native.sh を動かしてください" >&2; exit 1; }
done

# 1. jar
mkdir -p "$work/classes/resources"
javac --release 17 -encoding UTF-8 -Xlint:-serial -d "$work/classes" src/site/springcat/bionicrunner/pc/*.java
cp resources/machorun-aarch64 resources/brpcinit-aarch64 "$work/classes/resources/"
printf 'Main-Class: site.springcat.bionicrunner.pc.MainWindow\n' > "$work/manifest.txt"
out="$work/BionicRunnerPC"
mkdir -p "$out"
jar cfm "$out/BionicRunnerPC.jar" "$work/manifest.txt" -C "$work/classes" .

# 2. exe
$ZIG cc -target x86_64-windows-gnu -O2 -Wall -Wextra -municode -Wl,--subsystem,windows -s \
    -o "$out/BionicRunnerPC.exe" launcher/launcher.c
# スマホから打った文字を Windows に入れる部品 (スマホとつなぐ)
$ZIG cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Wl,--subsystem,windows -s \
    -o "$out/brinput.exe" launcher/brinput.c

# 3. JRE
jre_zip="${JRE_CACHE:-$work}/OpenJDK21U-jre_x64_windows_hotspot_21.0.13.1_2.zip"
if [ ! -f "$jre_zip" ] || [ "$(sha256sum "$jre_zip" | cut -d' ' -f1)" != "$JRE_SHA" ]; then
    curl -sSfL -o "$jre_zip" "$JRE_URL"
fi
got=$(sha256sum "$jre_zip" | cut -d' ' -f1)
[ "$got" = "$JRE_SHA" ] || { echo "JRE の SHA-256 が合いません: $got" >&2; rm -f "$jre_zip"; exit 1; }
unzip -q "$jre_zip" -d "$work/jre-x"
mv "$work/jre-x"/jdk-* "$out/jre"
cp README.txt "$out/README.txt"

# 4. zip
mkdir -p dist
zip_out="dist/BionicRunnerPC-$VERSION-windows-x64.zip"
rm -f "$zip_out"
python3 - "$work" "$zip_out" <<'EOF'
import os, sys, zipfile
base, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for root, dirs, files in os.walk(os.path.join(base, 'BionicRunnerPC')):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(root, f)
            z.write(p, os.path.relpath(p, base))
EOF
ls -la "$zip_out"
sha256sum "$zip_out"
