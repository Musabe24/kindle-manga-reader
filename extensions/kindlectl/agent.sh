#!/bin/sh
set -efu

app=/mnt/us/extensions/kindlemanga
state=/mnt/us/kindlemanga
lock=/tmp/kindlemanga.lock

case "${SSH_ORIGINAL_COMMAND:-}" in
    ping) printf '%s\n' 'kindlectl 1' ;;
    logs) tail -n 100 "$state/start.log" ;;
    start)
        if [ -d "$lock" ]; then
            printf '%s\n' 'Reader ist bereits aktiv.'
            exit 0
        fi
        nohup /bin/sh "$app/start.sh" </dev/null >/dev/null 2>&1 &
        printf '%s\n' 'Reader-Start angefordert.'
        ;;
    stop)
        if [ ! -f "$lock/reader.pid" ]; then
            printf '%s\n' 'Kein Reader-Prozess registriert.'
            exit 1
        fi
        pid=$(cat "$lock/reader.pid")
        case "$pid" in ''|*[!0-9]*) exit 1 ;; esac
        tr '\000' '\n' <"/proc/$pid/cmdline" | grep -Fxq "$app/start.sh"
        kill -TERM "$pid"
        attempts=0
        while [ -d "$lock" ] && [ "$attempts" -lt 8 ]; do
            attempts=$((attempts + 1))
            sleep 1
        done
        test ! -d "$lock"
        printf '%s\n' 'Reader beendet.'
        ;;
    deploy)
        mkdir -p "$state"
        temp=$(mktemp -d "$state/deploy.XXXXXX")
        backup=
        cleanup() {
            if [ -n "$backup" ] && [ ! -e "$app" ]; then
                mv "$backup" "$app"
            fi
            rm -rf "$temp"
        }
        trap cleanup EXIT
        trap 'exit 1' HUP INT TERM
        cat >"$temp/app.tar"
        tar -tf "$temp/app.tar" >"$temp/list"
        tar -tvf "$temp/app.tar" >"$temp/details"
        awk '
            !/^(runtime|config\.xml$|menu\.json$|start\.sh$)/ { exit 1 }
            /(^|\/)\.\.(\/|$)/ || /[^A-Za-z0-9_.\/-]/ { exit 1 }
        ' "$temp/list"
        awk 'substr($0,1,1) != "-" && substr($0,1,1) != "d" { exit 1 }' "$temp/details"
        mkdir "$temp/app"
        tar -xf "$temp/app.tar" -C "$temp/app"
        for file in start.sh menu.json config.xml runtime/manga-reader runtime/libpdfium.so runtime/compat/ld-linux-armhf.so.3; do
            test -f "$temp/app/$file"
        done
        mkdir "$lock" || { printf '%s\n' 'Reader vor dem Deployment beenden.' >&2; exit 1; }
        trap 'cleanup; rmdir "$lock"' EXIT
        if [ -d "$app" ]; then
            mv "$app" "$temp/previous"
            backup="$temp/previous"
        fi
        mv "$temp/app" "$app"
        sync
        printf '%s\n' 'Manga Reader installiert.'
        ;;
    push)
        IFS= read -r path
        case "$path" in
            ''|/*|*/../*|../*|*/..|..|*/./*|./*|*/.|.|*//*)
                printf '%s\n' 'Ungueltiger relativer PDF-Pfad.' >&2; exit 1 ;;
            *.[pP][dD][fF]) ;;
            *) printf '%s\n' 'Nur PDFs koennen uebertragen werden.' >&2; exit 1 ;;
        esac
        destination="/mnt/us/documents/$path"
        mkdir -p "$(dirname "$destination")"
        if [ -e "$destination" ]; then
            printf '%s\n' 'Zieldatei ist bereits vorhanden.' >&2
            exit 1
        fi
        partial=$(mktemp "$(dirname "$destination")/.kindlectl.XXXXXX")
        trap 'rm -f "$partial"' EXIT
        trap 'exit 1' HUP INT TERM
        IFS= read -r expected
        case "$expected" in ''|*[!0-9]*) exit 1 ;; esac
        cat >"$partial"
        test "$(wc -c <"$partial" | tr -d ' ')" = "$expected"
        test ! -e "$destination"
        mv "$partial" "$destination"
        sync
        printf '%s\n' "$destination"
        ;;
    *) printf '%s\n' 'Unbekannter kindlectl-Befehl.' >&2; exit 2 ;;
esac
