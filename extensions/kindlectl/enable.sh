#!/bin/sh
set -eu
umask 077

tool=/mnt/us/extensions/kindlectl
runtime="$tool/runtime"
state=/var/local/kindlectl
pidfile=/tmp/kindlectl-dropbear.pid
service=com.lab126.volumd
. "$tool/status.sh"
action=${1:-status}
case "$action" in
    status) usb_status; exit 0 ;;
    on|off) ;;
    *) exit 2 ;;
esac
printf '\n[%s] Kindle USB Development: %s\n' "$(date)" "$action"
if [ "$(id -u)" -ne 0 ] || [ ! -s "$tool/client.pub" ]; then
    printf '%s\n' 'Root-KUAL und ein oeffentlicher Schluessel sind erforderlich.'
    exit 1
fi

usb_mode() {
    lipc-set-prop -i -- "$service" useUsbForNetwork "$1"
    lipc-send-event -r 3 -d 2 com.lab126.hal usbUnconfigured || :
    lipc-send-event -r 3 -d 2 com.lab126.hal usbPlugOut || :
}

if pid=$(managed_pid "$pidfile"); then
    if [ "$action" = on ]; then
        usb_status
        listener 192.168.15.244 0016
        exit
    fi
    kill -TERM "$pid"
    attempts=0
    while managed_pid "$pidfile" >/dev/null; do
        attempts=$((attempts + 1))
        [ "$attempts" -lt 6 ] || { echo 'USB-Dienst konnte nicht beendet werden.'; exit 1; }
        sleep 1
    done
fi
rm -f "$pidfile"
if [ "$action" = off ]; then
    usb_mode 0
    echo 'USB-Zugang ausgeschaltet.'
    exit 0
fi

mkdir -p "$state/settings/SSH"
cp "$tool/client.pub" "$state/authorized_keys"
chmod 600 "$state/authorized_keys"
cd "$state"

dropbear() (
    unset LD_PRELOAD LD_AUDIT
    export LD_LIBRARY_PATH="$runtime"
    exec "$runtime/dropbear" "$@"
)
dropbear -V
rollback=1
trap 'if [ "$rollback" -eq 1 ]; then if pid=$(managed_pid "$pidfile"); then kill -TERM "$pid" || :; fi; rm -f "$pidfile"; usb_mode 0 || :; fi' EXIT
trap 'exit 1' HUP INT TERM
usb_mode 1
attempts=0
while [ ! -d /sys/class/net/usb0 ]; do
    attempts=$((attempts + 1))
    if [ "$attempts" -ge 10 ]; then
        printf '%s\n' 'USB-Netzwerkadapter nicht erschienen.'
        exit 1
    fi
    sleep 1
done
ifconfig usb0 192.168.15.244 netmask 255.255.255.0 up

# The daemon writes its PID after forking. Wait before committing the USB mode.
if ! dropbear -R -s -j -k -E -D "$state" -l usb0 -p 192.168.15.244:22 \
    -P "$pidfile" -c "/bin/sh $tool/agent.sh"; then
    printf '%s\n' 'Dropbear konnte nicht gestartet werden.'
    exit 1
fi
attempts=0
while [ ! -s "$pidfile" ]; do
    attempts=$((attempts + 1))
    if [ "$attempts" -ge 5 ]; then
        printf '%s\n' 'Dropbear hat keine PID-Datei angelegt.'
        exit 1
    fi
    sleep 1
done
pid=$(cat "$pidfile")
case "$pid" in ''|*[!0-9]*) exit 1 ;; esac
if ! kill -0 "$pid" 2>/dev/null; then
    printf '%s\n' 'Dropbear wurde vorzeitig beendet.'
    exit 1
fi
listener 192.168.15.244 0016 || { echo 'USB-Dienst lauscht nicht.'; exit 1; }
rollback=0
printf '%s\n' 'USB-SSH bereit auf 192.168.15.244.'
