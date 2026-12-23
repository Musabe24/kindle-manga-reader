#!/bin/sh
set -eu

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
build="$project/../build"
dist="$build/dist/hakuneko-service"
runtime="$dist/runtime"
vendor="$dist/vendor"
toolchain=${HAKUNEKO_CC:-arm-none-linux-gnueabihf-gcc}
sysroot=$("$toolchain" -print-sysroot)
version=v22.22.2
name=node-$version-linux-armv7l
archive="$build/$name.tar.xz"
checksum=2ebc6746e517f345da340ec76a108203eb6c2365391eb525c0e0dd6135b0b9df

mkdir -p "$runtime" "$vendor/js"
if ! printf '%s  %s\n' "$checksum" "$archive" | sha256sum --status -c 2>/dev/null; then
    curl -fsSL --retry 2 "https://nodejs.org/dist/$version/$name.tar.xz" -o "$archive.tmp"
    printf '%s  %s\n' "$checksum" "$archive.tmp" | sha256sum -c
    mv -f "$archive.tmp" "$archive"
fi
tar -xJf "$archive" -C "$build" "$name/bin/node" "$name/LICENSE"
cp "$build/$name/bin/node" "$runtime/"
cp "$build/$name/LICENSE" "$dist/Node-LICENSE"
for library in ld-linux-armhf.so.3 libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 \
    libnss_files.so.2 libnss_dns.so.2 libresolv.so.2; do
    cp -L "$sysroot/lib/$library" "$runtime/$library"
done
for library in libatomic.so.1 libgcc_s.so.1; do
    cp -L "$("$toolchain" -print-file-name="$library")" "$runtime/$library"
done

if [ -f "$runtime/libstdc++.so.6" ]; then unlink "$runtime/libstdc++.so.6"; fi
cp -L "$("$toolchain" -print-file-name=libstdc++.so.6)" "$runtime/libcplusplus.so.6"
"${toolchain%gcc}strip" --strip-unneeded "$runtime/libcplusplus.so.6" "$runtime/node"
"${PATCHELF:-patchelf}" --set-interpreter \
    /mnt/us/extensions/kindlemanga/runtime/hakuneko-service/runtime/ld-linux-armhf.so.3 \
    --replace-needed libstdc++.so.6 libcplusplus.so.6 "$runtime/node"

# Restore the generated vendor tree before reapplying patches, including new files.
rsync -r --ignore-times --delete --exclude '/connectors/templates/@Samples.mjs' -- "$project/upstream/src/web/mjs/" "$vendor/mjs/"
for change in "$project"/patches/*.patch; do
    patch --batch --forward -d "$vendor/mjs" -p1 < "$change"
done
for file in crypto-js.min.js jszip.min.js protobufjs.min.js oauth-1.0a.min.js exif-js.min.js pdfkit.standalone.js; do
    cp "$project/upstream/src/web/js/$file" "$vendor/js/"
done
cp "$project/upstream/UNLICENSE" "$vendor/LICENSE"
printf '%s\n' '{"type":"commonjs"}' >"$vendor/package.json"
cp "$project/node_modules/@jsquash/webp/codec/dec/webp_dec.wasm" "$dist/"
cp "$project/node_modules/@jsquash/webp/LICENSE" "$dist/WebP-LICENSE"
cp "$project/node_modules/@jsquash/avif/codec/dec/avif_dec.wasm" "$dist/"
cp "$project/node_modules/@jsquash/avif/LICENSE" "$dist/AVIF-LICENSE"
cp "$project/certs/root-ye-by-x2.pem" "$dist/"
"$project/node_modules/.bin/esbuild" "$project/server.mjs" --bundle --platform=node --format=esm \
    --target=node22 --external:canvas \
    "--banner:js=import {createRequire as createBundleRequire} from 'node:module'; const require = createBundleRequire(import.meta.url);" \
    --outfile="$dist/server.mjs"
HAKUNEKO_WRITE_MANIFEST="$dist/connectors.json" node "$dist/server.mjs"
