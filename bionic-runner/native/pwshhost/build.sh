#!/bin/sh
# PowerShell 用の 2 つの部品を作る (zig 0.17 で確かめた。ZIG=zig の場所 sh build.sh)
#   libpwshhost.so  : glibc 用 (arm64) の入口。アプリの glibc のローダから PowerShell (.NET) を起動する
#   powershell.exe  : Wine の中に置く Windows 用 (x86_64)。Wine の外の PowerShell を呼ぶ
set -e
cd "$(dirname "$0")"
R=../../app/src/main
"${ZIG:-zig}" cc -target aarch64-linux-gnu.2.17 -O2 -s -o "$R/jniLibs/arm64-v8a/libpwshhost.so" pwshhost.c
"${ZIG:-zig}" cc -target x86_64-windows-gnu -municode -O2 -s -o "$R/assets/wine/powershell.exe" pwshwin.c -lshell32
