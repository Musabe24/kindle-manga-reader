#!/bin/sh
set -eu
project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
fbink="$project/build/FBInk-v1.25.0"
toolchain=${CROSS_TC:-arm-linux-gnueabihf}
test -f "$fbink/Release/libfbink.a" || { echo 'Bitte zuerst ./build.sh ausfuehren.' >&2; exit 1; }
"$toolchain-gcc" -std=c11 -O2 -Wall -Wextra -Werror -I"$fbink" \
    "$project/src/development.c" "$project/src/touch.c" "$fbink/Release/libfbink.a" \
    -lm -o "$project/build/development-panel"
"$toolchain-strip" --strip-unneeded "$project/build/development-panel"
