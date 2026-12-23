#!/bin/sh
set -eu
tool=/mnt/us/extensions/kindlepackages
lock=/tmp/kindlemanga.lock
exec >"$tool/installer.log" 2>&1
[ "$(id -u)" -eq 0 ] || exit 1
mkdir "$lock" || exit 1
pids=
child=
restore=0
cleanup() {
    if [ -n "$child" ]; then kill -TERM "$child" 2>/dev/null || :; wait "$child" 2>/dev/null || :; fi
    if [ -n "$pids" ]; then
        if [ -s "$lock/framebuffer" ]; then cat "$lock/framebuffer" >/dev/fb0 || :; fi
        kill -CONT $pids 2>/dev/null || :
    fi
    if [ "$restore" = 1 ]; then
        lipc-set-prop com.lab126.pillow disableEnablePillow enable || :
        lipc-set-prop com.lab126.appmgrd start app://com.lab126.booklet.home || :
    fi
    rm -f "$lock/framebuffer" "$lock/package-panel.pid"
    rmdir "$lock"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
export KINDLE_PACKAGE_LOCK_OWNER=$$
printf '%s\n' "$$" > "$lock/package-panel.pid"
if [ -s "$tool/ca-certificates.crt" ]; then
    export SSL_CERT_FILE="$tool/ca-certificates.crt"
fi
found=$(pidof awesome)
[ -n "$found" ]
cat /dev/fb0 >"$lock/framebuffer" || rm -f "$lock/framebuffer"
restore=1
lipc-set-prop com.lab126.pillow disableEnablePillow disable
pids=$found
kill -STOP $pids
(
    unset LD_PRELOAD LD_LIBRARY_PATH LD_AUDIT
    exec "$tool/runtime/ld-linux-armhf.so.3" --inhibit-cache \
        --library-path "$tool/runtime" "$tool/panel" "$tool/installer"
) &
child=$!
wait "$child"
child=
