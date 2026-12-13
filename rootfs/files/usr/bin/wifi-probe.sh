#!/bin/sh
# task-61 wifi probe: load the vendor dhd stack in vendor order and report.
# Safe to re-run: skips modules already present in /proc/modules.
say() { echo "$@"; echo "$@" > /dev/console 2>/dev/null; }
loaded() { grep -qw "$1" /proc/modules; }
EX=/lib/modules/4.1.51/extra
CFG=/lib/modules/4.1.51/kernel/net/wireless/cfg80211.ko
try() { # $1 module, rest args
  m=$1; shift
  if loaded "$m"; then say "PROBE: $m already loaded"; else
    insmod "$@"; rc=$?
    say "PROBE: insmod $m rc=$rc"
    dmesg | tail -20
  fi
}
say "PROBE: begin"
try wlcsm    "$EX/wlcsm.ko"
try cfg80211 "$CFG"
try wfd      "$EX/wfd.ko"
try hnd      "$EX/hnd.ko"
try emf      "$EX/emf.ko"
try igs      "$EX/igs.ko"
try dhd      "$EX/dhd.ko" iface_name=wl dhd_console_ms=250 firmware_path=/etc/wlan/dhd instance_base=0
say "PROBE: ifconfig -a:"
ifconfig -a 2>/dev/null | grep -E '^[a-zA-Z0-9@]' || true
say "PROBE: /proc/net/dev wl* entries:"
grep -E 'wl[0-9]' /proc/net/dev || say "PROBE: (none)"
say "PROBE: end"
