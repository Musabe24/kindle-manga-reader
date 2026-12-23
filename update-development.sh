#!/bin/sh
set -eu
[ "$#" -eq 1 ] || { printf 'Aufruf: %s KINDLE-EINHAENGEPUNKT\n' "$0" >&2; exit 2; }
project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
kindle=$(realpath -e -- "$1")
target="$kindle/extensions/kindlectl"
mountpoint -q -- "$kindle" && [ -f "$target/config.xml" ] && [ -s "$target/client.pub" ] &&
    [ -s "$target/runtime/dropbear" ] || { echo 'Kein Kindle-Laufwerk mit vorhandenem kindlectl.' >&2; exit 1; }
test -f "$project/build/development-panel"
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
mkdir "$stage/runtime"
for f in config.xml menu.json enable.sh wifi.sh status.sh panel.sh; do
    cp "$project/extensions/kindlectl/$f" "$stage/"
done
cp "$project/build/development-panel" "$stage/panel"
cp "$project/build/dist/compat/libm.so.6" "$stage/runtime/"
rsync -rc --delay-updates -- "$stage/" "$target/"
sync -f -- "$kindle"
test -z "$(rsync -rcni -- "$stage/" "$target/")"
echo 'Kindle Development installiert und durch Prüfsummenvergleich geprüft.'
