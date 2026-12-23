# Shared state detection. Sourced by the two transports and the panel.
managed_pid() {
    [ -s "$1" ] || return 1
    candidate=$(cat "$1")
    case "$candidate" in ''|*[!0-9]*) return 1 ;; esac
    [ -r "/proc/$candidate/cmdline" ] && kill -0 "$candidate" 2>/dev/null || return 1
    tr '\000' '\n' <"/proc/$candidate/cmdline" | grep -Fxq "$runtime/dropbear" || return 1
    tr '\000' '\n' <"/proc/$candidate/cmdline" | grep -Fxq "$1" || return 1
    printf '%s\n' "$candidate"
}
listener() {
    # /proc/net/tcp uses little-endian IPv4 and state 0A for LISTEN.
    endpoint=$(printf '%s\n' "$1" | awk -F. 'NF==4 {printf "%02X%02X%02X%02X",$4,$3,$2,$1}')
    [ -n "$endpoint" ] && awk -v local="$endpoint:$2" '$2==local && $4=="0A" {found=1} END{exit !found}' /proc/net/tcp
}
interface_ip() {
    ifconfig "$1" 2>/dev/null | awk '/inet addr:/ { sub(/^.*inet addr:/,""); print $1; exit }
        /inet / { for (i=1;i<NF;i++) if ($i=="inet") { print $(i+1); exit } }'
}
wlan_guarded() {
    [ -s "$tool/wifi-client-ip" ] &&
        iptables -C INPUT -i wlan0 -p tcp --dport 22222 -j KINDLECTL_WIFI 2>/dev/null &&
        iptables -C KINDLECTL_WIFI -s "$(cat "$tool/wifi-client-ip")/32" -j ACCEPT 2>/dev/null &&
        iptables -C KINDLECTL_WIFI -j DROP 2>/dev/null
}
usb_status() {
    if managed_pid /tmp/kindlectl-dropbear.pid >/dev/null; then
        if ! listener 192.168.15.244 0016; then
            echo 'USB: Dienst lauscht nicht'
        elif [ "$(cat /sys/class/net/usb0/carrier 2>/dev/null || :)" = 1 ]; then
            echo 'USB: Aktiv, Link erkannt'
        else
            echo 'USB: Aktiv, kein USB-Link'
        fi
    elif [ "$(lipc-get-prop -i -- com.lab126.volumd useUsbForNetwork 2>/dev/null || :)" = 1 ]; then
        echo 'USB: Netzwerkmodus ohne Dienst'
    else
        echo 'USB: Aus'
    fi
}
wifi_status() {
    if managed_pid /tmp/kindlectl-wifi.pid >/dev/null; then
        address=$(interface_ip wlan0)
        if [ -z "$address" ] || ! listener "$address" 56CE; then
            echo 'WLAN: Dienst nicht erreichbar'
        elif ! wlan_guarded; then
            echo 'WLAN: Schutzregel fehlt'
        else
            printf 'WLAN: Aktiv (%s)\n' "$address"
        fi
    else
        echo 'WLAN: Aus'
    fi
}
