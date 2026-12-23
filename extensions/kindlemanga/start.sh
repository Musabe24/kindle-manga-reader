#!/bin/sh
set -eu

app=/mnt/us/extensions/kindlemanga
runtime="$app/runtime"
library=/mnt/us
state=/mnt/us/kindlemanga
lock=/tmp/kindlemanga.lock

mkdir -p "$state"
export KINDLE_READER_STATE="$state"
exec >>"$state/start.log" 2>&1
printf '\n[%s] Kindle Manga Reader 2.3.0-beta.17\n' "$(date)"
if ! mkdir "$lock" 2>/dev/null; then
    printf '%s\n' 'Eine Instanz des Readers ist bereits aktiv.'
    exit 0
fi
window_managers=
restore_bar=0
child=
hakuneko_pid=

stop_service() {
    if [ -n "$hakuneko_pid" ]; then
        kill "$hakuneko_pid" 2>/dev/null || :
        wait "$hakuneko_pid" 2>/dev/null || :
        hakuneko_pid=
    fi
    rm -f "$lock/hakuneko-ready"
}

cleanup() {
    if [ -n "$child" ]; then
        kill "$child" 2>/dev/null || :
        wait "$child" 2>/dev/null || :
    fi
    stop_service
    if [ -n "$window_managers" ]; then
        if [ -s "$lock/framebuffer" ]; then
            cat "$lock/framebuffer" >/dev/fb0 || :
        fi
        # pidof returns a whitespace-separated list of numeric PIDs.
        # shellcheck disable=SC2086
        kill -CONT $window_managers 2>/dev/null || :
    fi
    if [ "$restore_bar" -eq 1 ]; then
        lipc-set-prop com.lab126.pillow disableEnablePillow enable || :
        if lipc-set-prop com.lab126.appmgrd start app://com.lab126.booklet.home; then
            printf '[%s] Kindle-Startseite angefordert.\n' "$(date)"
        else
            printf '%s\n' 'Die laufende Kindle-Oberflaeche konnte nicht zur Startseite wechseln.'
        fi
    fi
    rm -f "$lock/framebuffer" "$lock/reader.pid" "$lock/hakuneko-ready"
    rmdir "$lock"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
printf '%s\n' "$$" >"$lock/reader.pid"

exec_reader() {
    unset LD_PRELOAD LD_LIBRARY_PATH LD_AUDIT
    exec "$runtime/compat/ld-linux-armhf.so.3" --inhibit-cache \
        --library-path "$runtime/compat:$runtime" "$runtime/$program" "$@"
}

start_service() {
    service="$runtime/hakuneko-service"
    arm="$service/runtime"
    (
        unset LD_PRELOAD LD_LIBRARY_PATH LD_AUDIT
        export HAKUNEKO_READY="$lock/hakuneko-ready"
        export NODE_EXTRA_CA_CERTS="$service/root-ye-by-x2.pem"
        export LD_LIBRARY_PATH="$arm"
        exec "$arm/node" --max-old-space-size=150 --v8-pool-size=2 "$service/server.mjs"
    ) &
    hakuneko_pid=$!
    attempts=0
    while [ ! -f "$lock/hakuneko-ready" ]; do
        if ! kill -0 "$hakuneko_pid" 2>/dev/null || [ "$attempts" -ge 15 ]; then
            printf '%s\n' 'Lokaler HakuNeko-Dienst konnte nicht gestartet werden.'
            return 1
        fi
        attempts=$((attempts + 1))
        sleep 1
    done
}

# The search service stays off until needed. Local reading has no network dependency.
screen=home
notice=
if [ "${1:-}" = hakuneko ]; then screen=search; fi

# Use the same handoff as KOReader's regular KUAL launch. Keep lab126_gui running.
if ! pids=$(pidof awesome) || [ -z "$pids" ]; then
    printf '%s\n' 'Kindle-Fenstermanager nicht gefunden.'
    exit 1
fi
cat /dev/fb0 >"$lock/framebuffer" || rm -f "$lock/framebuffer"
restore_bar=1
lipc-set-prop com.lab126.pillow disableEnablePillow disable
window_managers=$pids
# shellcheck disable=SC2086
kill -STOP $window_managers

while :; do
    if [ "$screen" = search ] || [ "$screen" = global ]; then
        if ! start_service; then
            stop_service
            screen=home
            notice=--search-failed
            continue
        fi
        program=hakuneko
        if [ "$screen" = global ]; then set -- --global; else set --; fi
    else
        program=manga-reader
        set -- "$library" "$state"
        if [ -n "$notice" ]; then set -- "$@" "$notice"; fi
        notice=
    fi
    exec_reader "$@" &
    child=$!
    if wait "$child"; then result=0; else result=$?; fi
    child=
    printf '[%s] %s beendet (Status %s).\n' "$(date)" "$program" "$result"
    if [ "$screen:$result" = home:42 ]; then
        screen=search
    elif [ "$screen:$result" = home:44 ]; then
        screen=global
    elif [ "$screen" = search ] || [ "$screen" = global ]; then
        stop_service
        case "$result" in
            42) screen=search ;;
            44) screen=global ;;
            45) exit 0 ;;
            43) screen=home ;;
            *) screen=home; notice=--search-failed ;;
        esac
    else
        exit "$result"
    fi
done
