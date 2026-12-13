#!/bin/sh
# wifi-watchdog v3: log AP-process/BSSID anomalies only.
# Responsibility split: br-lan membership is bgw-brguard.sh (cron every minute);
# this script only watches the hostapd processes and the wl2 BSS.
# v2 called /etc/init.d/S99bgw-vendor-wifi, which on this board is a 17-byte
# "#!/bin/sh exit 0" stub -> every 15 min it logged "bad br=0" and fixed nothing.
# Kept: 900 s cooldown (/tmp/wifi-watchdog.last), ld-linux proc count, wl2 BSSID check.
L=/data/system/wifi-watchdog.log
T=/tmp/wifi-watchdog.last
H=$(ps | grep -c 'glibc/lib/ld-linux')
A=$(/opt/wifi/bin/wl -i wl2 status 2>/dev/null | grep -c BSSID)

if [ "$H" -ge 1 ] && [ "$A" -ge 1 ]; then exit 0; fi
# v17: v3 only records (brguard owns the bridge fix).  With no writable /data
# there is nowhere persistent to record and nothing to repair -> exit cleanly
# instead of spraying "can't create" errors at cron every 5 minutes.
[ -d /data/system ] && [ -w /data/system ] || exit 0
N=$(date +%s)
if [ -f "$T" ]; then O=$(cat "$T"); [ $((N-O)) -lt 900 ] && exit 0; fi
echo $N > "$T"
if [ -f "$L" ] && [ "$(wc -c < $L)" -gt 65536 ]; then mv "$L" "$L.1"; fi
echo "$(date '+%F %T') bad hp=$H ap=$A (no action: bridge=brguard, AP start=S98)" >> "$L"
