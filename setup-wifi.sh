#!/bin/sh
set -eu
[ "$#" -eq 2 ] || { printf 'Aufruf: %s KINDLE-EINHAENGEPUNKT HP-IP\n' "$0" >&2; exit 2; }
project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
kindle=$(realpath -e -- "$1")
target="$kindle/extensions/kindlectl"
mountpoint -q -- "$kindle" && [ -f "$target/config.xml" ] && [ -f "$target/agent.sh" ] &&
    [ -s "$target/client.pub" ] && [ -f "$target/runtime/dropbear" ] ||
    { echo 'Erwarte ein eingehängtes Kindle-Laufwerk mit bestehendem kindlectl.' >&2; exit 1; }
python3 - "$2" <<'PY'
import ipaddress,sys
ip=ipaddress.IPv4Address(sys.argv[1])
if not any(ip in ipaddress.IPv4Network(n) for n in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16')) or not 0 < int(ip) % 256 < 255:
    sys.exit('Erwarte eine private IPv4-Adresse des HP.')
PY
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
"$project/update-development.sh" "$kindle"
printf '%s\n' "$2" >"$stage/wifi-client-ip"
rsync -rc --delay-updates -- "$stage/" "$target/"
sync -f -- "$kindle"
test -z "$(rsync -rcni -- "$stage/" "$target/")"
echo 'Kindle WLAN Development installiert. USB-Funktion bleibt unveraendert.'
