#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    printf 'Aufruf: %s KINDLE-EINHÄNGEPUNKT\n' "$0" >&2
    exit 2
fi

source_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
kindle=$(realpath -e -- "$1")
if ! mountpoint -q -- "$kindle" || [ ! -d "$kindle/extensions" ] ||
        [ ! -d "$kindle/documents" ]; then
    printf 'Kein eingehängtes Kindle-Laufwerk mit KUAL gefunden: %s\n' "$kindle" >&2
    exit 1
fi
if [ ! -f "$source_dir/build/dist/manga-reader" ] ||
        [ ! -f "$source_dir/build/dist/libpdfium.so" ] ||
        [ ! -f "$source_dir/build/dist/compat/ld-linux-armhf.so.3" ]; then
    printf 'ARM-Build fehlt. Zuerst ./build.sh ausführen.\n' >&2
    exit 1
fi

app="$kindle/extensions/kindlemanga"
mkdir -p -- "$kindle/kindlemanga" "$app/runtime"
rsync -r --checksum --delay-updates -- "$source_dir/build/dist/" "$app/runtime/"
rsync -r --checksum --delay-updates -- "$source_dir/extensions/kindlemanga/" "$app/"
sync -f -- "$kindle"
runtime_changes=$(rsync -rcni -- "$source_dir/build/dist/" "$app/runtime/")
launcher_changes=$(rsync -rcni -- "$source_dir/extensions/kindlemanga/" "$app/")
if [ -n "$runtime_changes$launcher_changes" ]; then
    printf 'Dateiprüfung fehlgeschlagen.\n' >&2
    exit 1
fi
printf 'Eigenständiger Kindle Manga Reader installiert und geprüft.\n'
