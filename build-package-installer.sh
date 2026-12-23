#!/bin/sh
set -eu
project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
toolchain=${CROSS_TC:-arm-linux-gnueabihf}
go=${GO:-go}
fbink="$project/build/FBInk-v1.25.0"
if [ ! -f "$fbink/Release/libfbink.a" ]; then
    echo 'Bitte zuerst ./build.sh ausfuehren.' >&2
    exit 1
fi
stage=$(mktemp -d "$project/build/.package-installer.XXXXXX")
trap 'rm -rf "$stage"' EXIT HUP INT TERM
out="$stage/kindlepackages"
mkdir -p "$out/runtime" "$out/licenses"
(
    cd "$project/installer"
    CGO_ENABLED=0 GOOS=linux GOARCH=arm GOARM=7 "$go" build -mod=readonly -trimpath -ldflags '-s -w'         -o "$out/installer" .
    go_root=$("$go" env GOROOT)
    GOOS=linux GOARCH=arm CGO_ENABLED=0 "$go" list -mod=readonly -deps \
        -f '{{with .Module}}{{if not .Main}}{{.Dir}}{{end}}{{end}}' . | sort -u > "$stage/modules"
    while IFS= read -r module; do
        [ -n "$module" ] || continue
        cp "$module/LICENSE" "$out/licenses/$(basename "$module")-LICENSE"
    done < "$stage/modules"
)
"$toolchain-gcc" -std=c11 -O2 -Wall -Wextra -Werror -I"$fbink" -I"$project/src" \
    "$project/src/package-panel.c" "$project/src/touch.c" "$fbink/Release/libfbink.a" \
    -lm -o "$out/panel"
"$toolchain-strip" --strip-unneeded "$out/panel"
cp "$fbink/LICENSE" "$out/licenses/FBInk-LICENSE"
cp "$project/extensions/kindlepackages/"*.xml "$project/extensions/kindlepackages/"*.json \
    "$project/extensions/kindlepackages/"*.sh "$out/"
for library in ld-linux-armhf.so.3 libc.so.6 libm.so.6 libgcc_s.so.1; do
    cp "$project/build/dist/compat/$library" "$out/runtime/"
done
if [ -n "${PUBLISHER_KEY:-}" ]; then
    # Public key only. Never copy a secret key into this tree.
    key_path=$(realpath -- "$PUBLISHER_KEY")
    (cd "$project/installer"; "$go" run keycheck.go "$key_path")
    cp "$key_path" "$out/publisher.pub"
fi
if [ -n "${CA_BUNDLE:-}" ]; then cp "$CA_BUNDLE" "$out/ca-certificates.crt"; fi
archive="$project/build/kindle-package-installer-0.1.0.tar.gz"
tar -C "$stage" -czf "$stage/out.tar.gz" kindlepackages
mv "$stage/out.tar.gz" "$archive"
printf '%s\n' "$archive"
