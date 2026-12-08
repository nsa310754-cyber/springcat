#!/bin/bash
set -euo pipefail

VERSION="16.7.19"
ARCH="android-arm64"
FILENAME="frida-inject-${VERSION}-${ARCH}.xz"
URL="https://github.com/nicolo-ribaudo/builds/releases/download/frida-v${VERSION}/frida-inject-${VERSION}-${ARCH}.xz"
# Fallback: official Frida releases
URL_OFFICIAL="https://github.com/frida/frida/releases/download/${VERSION}/${FILENAME}"

OUTDIR="$(dirname "$0")/../app/src/main/jniLibs/arm64-v8a"
OUTFILE="${OUTDIR}/libfridainject.so"

mkdir -p "$OUTDIR"

echo "Downloading frida-inject ${VERSION} for ${ARCH}..."

if command -v curl &>/dev/null; then
    if ! curl -fSL -o "/tmp/${FILENAME}" "$URL_OFFICIAL" 2>/dev/null; then
        echo "Official URL failed, trying alternate..."
        curl -fSL -o "/tmp/${FILENAME}" "$URL" 2>/dev/null || {
            echo "ERROR: Download failed. Please download manually:"
            echo "  ${URL_OFFICIAL}"
            echo "Place frida-inject binary at: ${OUTFILE}"
            exit 1
        }
    fi
elif command -v wget &>/dev/null; then
    wget -q -O "/tmp/${FILENAME}" "$URL_OFFICIAL" 2>/dev/null || \
    wget -q -O "/tmp/${FILENAME}" "$URL" 2>/dev/null || {
        echo "ERROR: Download failed."
        exit 1
    }
else
    echo "ERROR: curl or wget required"
    exit 1
fi

echo "Extracting..."
xz -d -f "/tmp/${FILENAME}"
mv "/tmp/frida-inject-${VERSION}-${ARCH}" "$OUTFILE"
chmod 755 "$OUTFILE"

echo "Done: $OUTFILE"
echo "Size: $(du -h "$OUTFILE" | cut -f1)"
