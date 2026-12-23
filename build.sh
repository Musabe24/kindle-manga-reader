#!/bin/sh
set -eu

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
build="$project/build"
toolchain=${CROSS_TC:-arm-linux-gnueabihf}
pdfium="$build/pdfium"
fbink="$build/FBInk-v1.25.0"

fetch() {
    url=$1
    archive=$2
    checksum=$3
    if ! printf '%s  %s\n' "$checksum" "$archive" | sha256sum --status -c 2>/dev/null; then
        curl -fsSL --retry 2 "$url" -o "$archive.tmp"
        printf '%s  %s\n' "$checksum" "$archive.tmp" | sha256sum -c
        mv -f "$archive.tmp" "$archive"
    fi
}

command -v "$toolchain-gcc" >/dev/null
mkdir -p "$pdfium" "$build/dist"
fetch https://github.com/NiLuJe/FBInk/releases/download/v1.25.0/FBInk-v1.25.0.tar.xz \
    "$build/fbink.tar.xz" d598e99ed20994e08e1bb768512bc55c97cee941ffe6b1ac237aa754690e1ed5
fetch https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/8218/pdfium-linux-arm.tgz \
    "$build/pdfium.tar.gz" 44ecf86ae0a76bb58e085ce85234102e582b338bae866f65a18e0989e84dc526
if [ ! -f "$fbink/fbink.h" ]; then
    tar -xf "$build/fbink.tar.xz" -C "$build"
fi
tar -xf "$build/pdfium.tar.gz" -C "$pdfium"

GIT_CEILING_DIRECTORIES="$build" make -C "$fbink" -j "${BUILD_JOBS:-4}" KINDLE=1 MINIMAL=1 DRAW=1 IMAGE=1 \
    BITMAP=1 CROSS_TC="$toolchain" staticlib
"$toolchain-gcc" -std=c11 -O2 -Wall -Wextra -Werror -I"$fbink" -I"$pdfium/include" \
    "$project/src/main.c" "$project/src/reading-state.c" "$project/src/pdf.c" "$project/src/touch.c" \
    "$fbink/Release/libfbink.a" "$pdfium/lib/libpdfium.so" -lm \
    -Wl,-rpath,'$ORIGIN' -o "$build/dist/manga-reader"
"$toolchain-gcc" -std=c11 -O2 -Wall -Wextra -Werror -I"$fbink" \
    "$project/src/hakuneko.c" "$project/src/touch.c" "$project/src/reading-state.c" "$fbink/Release/libfbink.a" \
    -lm -o "$build/dist/hakuneko"
"$toolchain-strip" --strip-unneeded "$build/dist/hakuneko"
"$toolchain-strip" --strip-unneeded "$build/dist/manga-reader"
cp "$pdfium/lib/libpdfium.so" "$build/dist/"
sysroot=$("$toolchain-gcc" -print-sysroot)
mkdir -p "$build/dist/compat"
for library in ld-linux-armhf.so.3 libc.so.6 libm.so.6 libpthread.so.0; do
    cp -L "$sysroot/lib/$library" "$build/dist/compat/$library"
done
cp -L "$("$toolchain-gcc" -print-file-name=libgcc_s.so.1)" "$build/dist/compat/libgcc_s.so.1"

mkdir -p "$build/dist/licenses/pdfium"
cp "$pdfium/LICENSE" "$build/dist/licenses/PDFium-LICENSE"
cp -R "$pdfium/licenses/." "$build/dist/licenses/pdfium/"
cp "$fbink/LICENSE" "$build/dist/licenses/FBInk-LICENSE"
