#!/bin/sh
set -eu
umask 077

tool=/mnt/us/extensions/kindlectl
runtime="$tool/runtime"
state=/var/local/kindlectl
iface=wlan0
port=22222
pidfile=/tmp/kindlectl-wifi.pid
chain=KINDLECTL_WIFI
. "$tool/status.sh"
action=${1:-status}
case "$action" in
    status) wifi_status; exit 0 ;;
    on|off) ;;
    *) exit 2 ;;
esac
printf '\n[%s] Kindle WLAN Development: %s\n' "$(date)" "$action"

valid_private_ip() {
    printf '%s\n' "$1" | awk -F. 'NF == 4 {
        for (i=1;i<=4;i++) if ($i !~ /^[0-9]+$/ || $i > 255) exit 1
        if ($4 < 1 || $4 > 254) exit 1
        if ($1==10 || ($1==192 && $2==168) || ($1==172 && $2>=16 && $2<=31)) good=1
    } END { if (!good) exit 1 }'
}

if [ "$(id -u)" -ne 0 ] || [ ! -s "$state/authorized_keys" ]; then
    printf '%s\n' 'Root-KUAL und eine bestehende USB-Kopplung sind erforderlich.'
    exit 1
fi

# Never listen unless the firewall restriction is in place.
command -v iptables >/dev/null || { echo 'iptables fehlt; WLAN-Zugang bleibt aus.'; exit 1; }
firewall_cleanup() {
    while iptables -D INPUT -i "$iface" -p tcp --dport "$port" -j "$chain" 2>/dev/null; do :; done
    iptables -F "$chain" 2>/dev/null || :
    iptables -X "$chain" 2>/dev/null || :
}
if pid=$(managed_pid "$pidfile"); then
    if [ "$action" = on ]; then
        address=$(interface_ip "$iface")
        if listener "$address" 56CE && wlan_guarded; then
            wifi_status
            exit 0
        fi
        echo 'WLAN-Dienst nicht bereit. Bitte erst ausschalten.'
        exit 1
    fi
    kill -TERM "$pid"
    attempts=0
    while managed_pid "$pidfile" >/dev/null; do
        attempts=$((attempts + 1))
        [ "$attempts" -lt 6 ] || { echo 'WLAN-Dienst noch aktiv; Firewall bleibt bestehen.'; exit 1; }
        sleep 1
    done
fi
rm -f "$pidfile"
if [ "$action" = off ]; then
    firewall_cleanup
    echo 'WLAN-Zugang ausgeschaltet.'
    exit 0
fi

[ -s "$tool/wifi-client-ip" ] || { echo "WLAN-Zugriff zuerst mit setup-wifi.sh einrichten."; exit 1; }
client=$(cat "$tool/wifi-client-ip")
valid_private_ip "$client" || { echo 'Ungueltige private HP-Adresse.'; exit 1; }
address=$(interface_ip "$iface")
valid_private_ip "$address" || { echo 'Kindle muss mit einem privaten WLAN verbunden sein.'; exit 1; }
[ "$address" != "$client" ] || exit 1

cd "$state"
# Keep existing USB host keys and the exact same forced command.
dropbear() (
    unset LD_PRELOAD LD_AUDIT
    export LD_LIBRARY_PATH="$runtime"
    exec "$runtime/dropbear" "$@"
)
rollback=1
cleanup() {
    if [ "$rollback" -eq 1 ]; then
        if [ -s "$pidfile" ]; then
            pid=$(cat "$pidfile")
            case "$pid" in ''|*[!0-9]*) ;; *) kill -TERM "$pid" 2>/dev/null || : ;; esac
        fi
        # Leave a deny firewall rule in place if a listener might still exist.
        echo 'WLAN-Start fehlgeschlagen; Schutzregel bleibt aktiv.'
    fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
firewall_cleanup
iptables -N "$chain"
iptables -A "$chain" -s "$client/32" -j ACCEPT
iptables -A "$chain" -j DROP
iptables -I INPUT 1 -i "$iface" -p tcp --dport "$port" -j "$chain"

dropbear -R -s -j -k -E -D "$state" -l "$iface" -p "$address:$port" \
    -P "$pidfile" -c "/bin/sh $tool/agent.sh"
attempts=0
while [ ! -s "$pidfile" ]; do
    attempts=$((attempts + 1))
    [ "$attempts" -lt 5 ] || exit 1
    sleep 1
done
pid=$(cat "$pidfile")
case "$pid" in ''|*[!0-9]*) exit 1 ;; esac
kill -0 "$pid"
listener "$address" 56CE
wlan_guarded
rollback=0
printf 'WLAN-SSH bereit auf %s:%s, nur fuer %s.\n' "$address" "$port" "$client"
