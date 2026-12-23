#!/bin/sh
# Exercise the packaged shell launcher without touching the host framebuffer or UI.
set -eu
project=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
sandbox=$(mktemp -d)
ui=
cleanup() {
    if [ -n "$ui" ]; then kill -CONT "$ui" 2>/dev/null || :; kill "$ui" 2>/dev/null || :; fi
    rm -rf "$sandbox"
}
trap cleanup EXIT
export sandbox
bin="$sandbox/bin"
runtime="$sandbox/usb/extensions/kindlemanga/runtime"
mkdir -p "$bin" "$runtime/compat" "$runtime/hakuneko-service/runtime"
printf 'screen\n' >"$sandbox/fb"
sed "s|/mnt/us|$sandbox/usb|g; s|/tmp/kindlemanga.lock|$sandbox/lock|g; s|/dev/fb0|$sandbox/fb|g" \
    "$project/extensions/kindlemanga/start.sh" >"$sandbox/start.sh"
cat >"$bin/pidof" <<'STUB'
#!/bin/sh
printf '%s\n' "$test_ui"
STUB
cat >"$bin/lipc-set-prop" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >>"$sandbox/lipc"
STUB
cat >"$runtime/compat/ld-linux-armhf.so.3" <<'STUB'
#!/bin/sh
shift 3
exec "$@"
STUB
cat >"$runtime/manga-reader" <<'STUB'
#!/bin/sh
printf 'reader %s\n' "${3:-home}" >>"$sandbox/sequence"
if [ ! -e "$sandbox/first" ]; then
    touch "$sandbox/first"
    test ! -e "$sandbox/service-started" || exit 99
    exit "${entry_code:-42}"
fi
test ! -e "$sandbox/service-running" || exit 99
STUB
cat >"$runtime/hakuneko" <<'STUB'
#!/bin/sh
printf '%s\n' "${1:-search}" >>"$sandbox/sequence"
test -e "$sandbox/service-running" || exit 99
if [ -n "${search_result:-}" ] && [ ! -e "$sandbox/search-first" ]; then
    touch "$sandbox/search-first"
    exit "$search_result"
fi
exit 43
STUB
cat >"$runtime/hakuneko-service/runtime/node" <<'STUB'
#!/bin/sh
[ ! -e "$sandbox/fail" ] || exit 1
touch "$sandbox/service-started" "$sandbox/service-running"
trap 'rm -f "$sandbox/service-running"; exit 0' TERM
touch "$HAKUNEKO_READY"
while :; do sleep 0.1; done
STUB
chmod +x "$bin/"* "$runtime/manga-reader" "$runtime/hakuneko" "$runtime/compat/ld-linux-armhf.so.3" "$runtime/hakuneko-service/runtime/node"
export PATH="$bin:$PATH"
sleep 60 &
ui=$!
export test_ui="$ui"
sh "$sandbox/start.sh"
printf 'reader home\nsearch\nreader home\n' >"$sandbox/expected"
cmp "$sandbox/expected" "$sandbox/sequence"
test ! -e "$sandbox/lock"
grep -q 'start app://com.lab126.booklet.home' "$sandbox/lipc"

rm "$sandbox/first" "$sandbox/sequence" "$sandbox/service-started"
entry_code=44 sh "$sandbox/start.sh"
printf 'reader home\n--global\nreader home\n' >"$sandbox/expected"
cmp "$sandbox/expected" "$sandbox/sequence"
test ! -e "$sandbox/lock"

rm "$sandbox/first" "$sandbox/sequence" "$sandbox/service-started"
search_result=42 sh "$sandbox/start.sh"
printf 'reader home\nsearch\nsearch\nreader home\n' >"$sandbox/expected"
cmp "$sandbox/expected" "$sandbox/sequence"
test ! -e "$sandbox/lock"

rm "$sandbox/first" "$sandbox/sequence" "$sandbox/service-started" "$sandbox/search-first"
search_result=45 sh "$sandbox/start.sh"
printf 'reader home\nsearch\n' >"$sandbox/expected"
cmp "$sandbox/expected" "$sandbox/sequence"
test ! -e "$sandbox/lock"
test ! -e "$sandbox/service-running"

rm "$sandbox/first" "$sandbox/sequence" "$sandbox/service-started"
touch "$sandbox/fail"
sh "$sandbox/start.sh"
printf 'reader home\nreader --search-failed\n' >"$sandbox/expected"
cmp "$sandbox/expected" "$sandbox/sequence"
test ! -e "$sandbox/lock"
printf '%s\n' 'Launcher: lokale Startseite, Start/Stopp der Suche und Suchfehler-Fallback OK.'
