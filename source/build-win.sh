#!/bin/bash
# Build exword.exe (Windows x86_64) from the patched libexword tree.
# Requirements: x86_64-w64-mingw32-gcc, and libusb Windows binaries
# extracted under ./libusb/ (include/libusb-1.0/libusb.h and
# MinGW64/static/libusb-1.0.a from the official libusb .7z release).
set -euo pipefail
cd "$(dirname "$0")"

CC=${CC:-$HOME/tools/llvm-mingw/bin/x86_64-w64-mingw32-gcc}
LIBUSB_DIR=${LIBUSB_DIR:-$PWD/libusb}
OUT=${OUT:-$PWD/dist/exword.exe}
mkdir -p "$(dirname "$OUT")"

# Prefer the static libusb so the result is a single exe with no DLLs.
STATIC_A=$(find "$LIBUSB_DIR" -path '*MinGW64*static*libusb-1.0.a' | head -1)
if [ -z "$STATIC_A" ]; then
  STATIC_A=$(find "$LIBUSB_DIR" -name 'libusb-1.0.a' | grep -i mingw64 | head -1)
fi
if [ -z "$STATIC_A" ]; then
  echo "libusb-1.0.a (MinGW64) not found under $LIBUSB_DIR" >&2
  exit 1
fi
echo "libusb: $STATIC_A"

"$CC" -O2 -Wall \
  -I"$LIBUSB_DIR/include" \
  -o "$OUT" \
  libexword/src/main.c \
  libexword/src/content.c \
  libexword/src/crypt.c \
  libexword/src/databuffer.c \
  libexword/src/exword.c \
  libexword/src/obex.c \
  libexword/src/util.c \
  "$STATIC_A" \
  -lws2_32 -lshlwapi -lsetupapi -static-libgcc

echo "built: $OUT"
file "$OUT" || true
