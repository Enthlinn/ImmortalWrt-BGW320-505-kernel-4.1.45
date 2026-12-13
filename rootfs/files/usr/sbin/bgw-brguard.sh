#!/bin/sh
# bgw-brguard.sh -- 只加成员：保证 wl0/wl1/wl2 留在 br-lan（netifd 重建桥后自愈）
#
# 背景：netifd 的 device_create_default() 对带 /sys/class/net/<if>/phy80211 的接口
#       返回 NULL（system_if_force_external），所以 br-lan 的 uci ports 永远管不了无线；
#       任何"配置变更/reload/ifdown-a ifup-a"导致 br-lan 重建时，wl0/1/2 会被踢出桥。
# 本脚本只做一件事：br-lan 在、且 wl 不在成员表里 -> brctl addif。
# 约束：add-only；不碰 up/down、不碰 hostapd、不碰 eth*；幂等，任意次运行安全。
# 触发：/etc/crontabs/root 每分钟一次（独立于 wifi-watchdog）。
L=/data/system/bgw-brguard.log
BR=br-lan
BRCTL=/usr/sbin/brctl
WLS="wl0 wl1 wl2"

# v17: the log stays on p14 by design, but a missing/read-only /data must NOT
# break the guard -- addif is the job, logging is best-effort.  (When /data is
# wiped, /data/system does not exist yet; cron runs this every minute anyway.)
log() {
	[ -d /data/system ] || return 0
	[ -w /data/system ] || return 0
	[ -f "$L" ] && [ "$(wc -c < "$L")" -gt 65536 ] && mv -f "$L" "$L.1" 2>/dev/null
	printf '%s up=%s %s\n' "$(date '+%F %T')" \
		"$(cut -d' ' -f1 /proc/uptime)" "$*" >> "$L" 2>/dev/null
	return 0
}

members() { $BRCTL show "$BR" 2>/dev/null | tail -n +2 | tr -s ' \t' '\n' | grep -v '^$'; }

if [ ! -d "/sys/class/net/$BR" ]; then
	log "skip: $BR absent"
	exit 0
fi

CUR=$(members | tr '\n' ' ')
for i in $WLS; do
	# wl 尚未创建（dhd 未加载）时静默跳过：cron 下一分钟会再看，避免刷日志
	[ -d "/sys/class/net/$i" ] || continue
	members | grep -qx "$i" && continue
	$BRCTL addif "$BR" "$i" 2>/dev/null
	rc=$?
	NEW=$(members | tr '\n' ' ')
	log "addif $i rc=$rc brst=$(cat /sys/class/net/$BR/operstate 2>/dev/null) members=[$NEW]"
done
exit 0
