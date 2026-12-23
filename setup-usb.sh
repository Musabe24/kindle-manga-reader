#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    printf 'Aufruf: %s KINDLE-EINHÄNGEPUNKT ARM-RUNTIME-QUELLE ARM-SYSROOT\n' "$0" >&2
    exit 2
fi
project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
kindle=$(realpath -e -- "$1")
source_runtime=$(realpath -e -- "$2")
sysroot=$(realpath -e -- "$3")
compat="$project/build/dist/compat"
host_state=${XDG_STATE_HOME:-$HOME/.local/state}/kindlectl
target="$kindle/extensions/kindlectl"

if ! mountpoint -q -- "$kindle" || [ ! -d "$kindle/extensions" ]; then
    printf 'Kein eingehängtes Kindle-Laufwerk mit KUAL: %s\n' "$kindle" >&2
    exit 1
fi

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
trap 'exit 1' HUP INT TERM
test -f "$project/build/development-panel" || { echo 'Bitte zuerst ./build-development.sh ausfuehren.' >&2; exit 1; }
mkdir "$stage/runtime"
cp "$project/extensions/kindlectl/"* "$stage/"
cp "$project/build/development-panel" "$stage/panel"
cp -L "$source_runtime/dropbear" "$source_runtime/libs/libz.so.1" \
    "$compat/ld-linux-armhf.so.3" "$compat/libgcc_s.so.1" "$compat/libc.so.6" "$compat/libm.so.6" \
    "$sysroot/lib/libutil.so.1" "$sysroot/lib/libnss_files.so.2" \
    "$sysroot/lib/libnss_compat.so.2" "$sysroot/lib/libnsl.so.1" "$stage/runtime/"
# Let Dropbear re-execute its binary when it starts an SSH session.
"${PATCHELF:-patchelf}" --set-interpreter /mnt/us/extensions/kindlectl/runtime/ld-linux-armhf.so.3 \
    "$stage/runtime/dropbear"
install -d -m 700 "$host_state"
if [ ! -f "$host_state/kindle_ed25519" ]; then
    ssh-keygen -q -t ed25519 -N '' -C kindlectl@kindle -f "$host_state/kindle_ed25519"
fi
ssh-keygen -y -f "$host_state/kindle_ed25519" >"$stage/client.pub"

mkdir -p "$target"
rsync -rc --delay-updates -- "$stage/" "$target/"
sync -f -- "$kindle"
changes=$(rsync -rcni -- "$stage/" "$target/")
test -z "$changes"
printf '%s\n' 'Kindle USB Development installiert und geprüft.'
