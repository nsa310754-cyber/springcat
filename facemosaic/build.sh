#!/usr/bin/env bash
# facemosaic をビルドする (Linux x86_64 のパソコンか GitHub Actions で)。
# できるもの: build/facemosaic … Android (arm64-v8a, bionic libc) 用の ELF 1 個
#   依存するのは端末に必ずある libc.so / libm.so / libdl.so だけ (C++ の実行時ライブラリと
#   FFmpeg・x264・顔検出はすべて中に入れる)
#
# 必要なもの: Android NDK (r27c で確認)、curl、git、make、pkg-config、nasm 不要
#   NDK の場所は ANDROID_NDK_HOME (または引数 1) で渡す。無ければ build/ にダウンロードする
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$PWD
B=$ROOT/build
mkdir -p "$B"

API=24                       # Android 7.0 以降で動く (Pixel 8a の Android 17 でも動く)
NDK_VER=r27c
FFMPEG_VER=7.1.1
FFMPEG_SHA256=733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1
X264_COMMIT=b35605ace3ddf7c1a5d67a2eb553f034aef41d55      # x264 の stable ブランチ
FACEDET_TAG=v3.0                                         # libfacedetection
JOBS=$(nproc)

NDK=${1:-${ANDROID_NDK_HOME:-}}
if [ -z "$NDK" ] || [ ! -d "$NDK/toolchains" ]; then
	NDK=$B/android-ndk-$NDK_VER
	if [ ! -d "$NDK" ]; then
		echo "== Android NDK $NDK_VER をダウンロード"
		curl -fL -o "$B/ndk.zip" "https://dl.google.com/android/repository/android-ndk-$NDK_VER-linux.zip"
		(cd "$B" && unzip -q ndk.zip && rm ndk.zip)
	fi
fi
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64
CC=$TC/bin/aarch64-linux-android$API-clang
CXX=$TC/bin/aarch64-linux-android$API-clang++
[ -x "$CC" ] || { echo "NDK のコンパイラが見つかりません: $CC" >&2; exit 1; }
P=$B/prefix
mkdir -p "$P" "$B/src"

# ------------------------------------------------------------------ x264
if [ ! -f "$P/lib/libx264.a" ]; then
	echo "== x264"
	if [ ! -d "$B/src/x264" ]; then
		git clone -q https://code.videolan.org/videolan/x264.git "$B/src/x264"
		git -C "$B/src/x264" checkout -q "$X264_COMMIT"
	fi
	(cd "$B/src/x264" &&
		CC=$CC AS=$CC ./configure --host=aarch64-linux-android --cross-prefix="$TC/bin/llvm-" \
			--prefix="$P" --enable-static --enable-pic --disable-cli --disable-opencl \
			--extra-cflags="-O3" &&
		make -j"$JOBS" && make install)
fi

# ------------------------------------------------------------------ FFmpeg
if [ ! -f "$P/lib/libavcodec.a" ]; then
	echo "== FFmpeg $FFMPEG_VER"
	if [ ! -d "$B/src/ffmpeg-$FFMPEG_VER" ]; then
		curl -fL -o "$B/src/ffmpeg.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VER.tar.xz"
		echo "$FFMPEG_SHA256  $B/src/ffmpeg.tar.xz" | sha256sum -c -
		tar -xJf "$B/src/ffmpeg.tar.xz" -C "$B/src"
	fi
	# 動画の読み込み (スマホ・カメラでよくある形式) と、MP4 (H.264 + AAC) の書き出しに要るものだけ入れる
	(cd "$B/src/ffmpeg-$FFMPEG_VER" &&
		PKG_CONFIG_PATH="$P/lib/pkgconfig" ./configure \
			--prefix="$P" --target-os=android --arch=aarch64 --cpu=armv8-a --enable-cross-compile \
			--cc="$CC" --cxx="$CXX" --nm="$TC/bin/llvm-nm" --ar="$TC/bin/llvm-ar" \
			--ranlib="$TC/bin/llvm-ranlib" --strip="$TC/bin/llvm-strip" \
			--pkg-config=pkg-config --pkg-config-flags=--static \
			--extra-cflags="-O3 -I$P/include" --extra-ldflags="-L$P/lib" \
			--enable-static --disable-shared --enable-gpl --enable-libx264 \
			--disable-programs --disable-doc --disable-network --disable-autodetect \
			--disable-everything --disable-avdevice --disable-avfilter --disable-postproc \
			--enable-avformat --enable-avcodec --enable-swscale --enable-swresample \
			--enable-protocol=file \
			--enable-demuxer=mov,matroska,avi,mpegts,flv,mpegps,asf,ogg,h264,hevc,aac,mp3,wav,mjpeg \
			--enable-muxer=mp4,mov \
			--enable-decoder=h264,hevc,mpeg4,h263,vp8,vp9,mjpeg,mpeg2video,msmpeg4v3,wmv2,wmv3,vc1,flv,theora \
			--enable-decoder=aac,aac_latm,mp3,mp2,opus,vorbis,flac,alac,ac3,eac3,amrnb,amrwb,wmav2,pcm_s16le,pcm_s16be,pcm_s24le,pcm_f32le,pcm_u8,pcm_alaw,pcm_mulaw \
			--enable-encoder=libx264,aac \
			--enable-parser=h264,hevc,mpeg4video,vp8,vp9,aac,aac_latm,mpegaudio,opus,vorbis,flac,ac3,mjpeg,mpegvideo,vc1 \
			--enable-bsf=h264_mp4toannexb,aac_adtstoasc,vp9_superframe_split &&
		make -j"$JOBS" && make install)
fi

# ---------------------------------------------------------- libfacedetection
FD=$B/src/libfacedetection
if [ ! -d "$FD" ]; then
	echo "== libfacedetection $FACEDET_TAG"
	git clone -q --depth 1 -b "$FACEDET_TAG" https://github.com/ShiqiYu/libfacedetection "$FD"
fi

# ------------------------------------------------------------------ 本体
echo "== facemosaic"
"$CXX" -O3 -std=c++17 -D_ENABLE_NEON -DNDEBUG -static-libstdc++ \
	-I"$ROOT/src" -I"$FD/src" -I"$P/include" \
	"$ROOT/src/main.cpp" "$FD/src/facedetectcnn.cpp" "$FD/src/facedetectcnn-model.cpp" "$FD/src/facedetectcnn-data.cpp" \
	-L"$P/lib" -lavformat -lavcodec -lswscale -lswresample -lavutil -lx264 -lm -ldl \
	-Wl,--gc-sections -Wl,-z,max-page-size=16384 \
	-o "$B/facemosaic"
"$TC/bin/llvm-strip" "$B/facemosaic"
ls -l "$B/facemosaic"
"$TC/bin/llvm-readelf" -d "$B/facemosaic" | grep NEEDED
