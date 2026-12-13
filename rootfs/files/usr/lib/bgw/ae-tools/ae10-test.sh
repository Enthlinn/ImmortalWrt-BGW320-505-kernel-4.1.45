#!/bin/sh
# ae10-test.sh —— AE_10G（WanRate=1010）一键上板测试：拉起 AE + 采证 + 判 PASS/FAIL
#
# 用法（板上 root 执行）:
#   ae10-test.sh                       # 默认对端 192.0.2.1，本端 192.0.2.2/24
#   ae10-test.sh 192.0.2.1          # 只给对端 IP
#   ae10-test.sh --no-ae               # 只采证，不 insmod / 不改 AE 状态
#   ae10-test.sh --no-ae --peer 192.0.2.1
#   ae10-test.sh --ip 192.0.2.2/24 --peer 192.0.2.1
#   ae10-test.sh --no-ip               # 不动地址，只 ping/采证
#   ae10-test.sh --out /data/ae10-logs
#   ae10-test.sh --settle 8            # AE 建端口后等链路 settle 秒数（默认 3）
#   ae10-test.sh --force-mod           # EEPROM 读不到也强行起 AE（DAC 无 EEPROM 时用，慎）
#
# 判据（源码推导，见 work/ae10g-check/03-register-map.md）:
#   0x8014404c MISC_3      = 0x000000a4   (AE_10G: LASER_OE + IFACE_SEL=1 + LASER_MODE=1)
#   0x80140004 EPON_TOP.RESET = 0x71      (bit6 xpcsrx / bit5 xpcstx / bit4 xif / bit0 epn 出复位)
#   0x80140010 EPON_TOP.CONTROL = 0x3     (bit1 up10g + bit0 dn10g)
#   0x80143048 XPCSRX.RX_STATUS bit5 = 1  (当前 cwlock)
# 注意：10G 不能只信 sfp0 carrier —— XifLocked() 只读 sticky CWLOSS，从未锁上时
#       可能 cwloss=0 ⇒ carrier 假阳性。必须看 RX_STATUS[5] + 真流量。
#
# 安全：AE 端口一旦建立禁止 rmmod（/proc/net/dev UAF panic）。收尾只能
#       `/usr/sbin/bgw-wan-mode gbe` + 重启。本脚本不 rmmod、不写 eMMC。
set -u

PEER=192.0.2.1
LOCAL_IP=192.0.2.2/24
NO_AE=0
NO_IP=0
SETTLE=3
FORCE_MOD=0
OUT=/data/ae10-logs
EXTRA=/lib/modules/4.1.45/extra

while [ $# -gt 0 ]; do
  case "$1" in
    --no-ae)  NO_AE=1 ;;
    --no-ip)  NO_IP=1 ;;
    --force-mod) FORCE_MOD=1 ;;
    --peer)   shift; PEER="${1:-}" ;;
    --ip)     shift; LOCAL_IP="${1:-}" ;;
    --out)    shift; OUT="${1:-$OUT}" ;;
    --settle) shift; SETTLE="${1:-3}" ;;
    -h|--help)
      sed -n '2,23p' "$0" | sed 's/^# \{0,1\}//'
      exit 0 ;;
    -*) echo "unknown option: $1" >&2; exit 2 ;;
    *)  PEER="$1" ;;
  esac
  shift
done

# ---- 工具目录：优先 /data/ae-tools（实验工具最全），回退 rootfs -----------------
TOOLS=""
for d in /data/ae-tools /usr/lib/bgw/ae-tools; do
  [ -x "$d/psptool" ] && [ -x "$d/lifstat" ] && { TOOLS="$d"; break; }
done
[ -n "$TOOLS" ] || { echo "FATAL: no ae-tools (psptool/lifstat) found" >&2; exit 2; }

mkdir -p "$OUT" 2>/dev/null
TS=$(date '+%Y%m%d-%H%M%S')
LOG="$OUT/ae10-$TS.log"
: > "$LOG" 2>/dev/null || { LOG=/tmp/ae10-$TS.log; : > "$LOG"; }
TMP="/tmp/ae10-test.$$"
cleanup() { rm -f "$TMP" "$TMP".*; }
trap cleanup EXIT INT TERM

log()  { echo "$*" | tee -a "$LOG"; }
sec()  { log ""; log "===== $* ====="; }

log "AE_10G test  $(date '+%F %T')  host=$(uname -n)  kernel=$(uname -v)"
log "tools=$TOOLS  peer=$PEER  local_ip=$LOCAL_IP  no_ae=$NO_AE  force_mod=$FORCE_MOD  log=$LOG"

# =====================================================================
# 1. 前置检查
# =====================================================================
sec "1. pre-check"

# 1.1 ko_args：残留 bgw_ae_force=1 会伪造 carrier，10G 必须先清掉
if [ -f "$TOOLS/ko_args" ]; then
  KA_TXT=$(cat "$TOOLS/ko_args" 2>/dev/null)
  if [ "$NO_AE" = 1 ]; then
    log "WARN  $TOOLS/ko_args 存在（'$KA_TXT'）—— --no-ae 不改；正式测试前必须 rm -f"
  else
    rm -f "$TOOLS/ko_args"
    log "rm -f $TOOLS/ko_args（原内容 '$KA_TXT'）—— 10G 不用 bgw_ae_force"
  fi
else
  log "ko_args: absent (good)"
fi

# 1.2 PSP：/data/scratchpad 必须是 WanRate=1010
PSP_R=$("$TOOLS/psptool" get /data/scratchpad WanRate 2>/dev/null)
PSP_T=$("$TOOLS/psptool" get /data/scratchpad RdpaWanType 2>/dev/null)
PSP_M=$("$TOOLS/psptool" get /data/scratchpad WanOEMac 2>/dev/null)
log "psp: RdpaWanType=$PSP_T WanOEMac=$PSP_M WanRate=$PSP_R (want GBE/EPONMAC/1010)"
PSP_OK=0
[ "$PSP_R" = "1010" ] && PSP_OK=1
if [ "$PSP_R" != "1010" ]; then
  log "WARN  PSP WanRate=$PSP_R != 1010 —— 若还没切模式，先执行:"
  log "        /usr/sbin/bgw-wan-mode lan-ae10     # 会写 PSP 并自动重启"
fi

# 1.3 SFP 模块在位（真读 EEPROM 0x50 首字节 0x03）
MOD=0
if "$TOOLS/i2cscan" 1 0x50 0x50 2>/dev/null | grep -q "0x50: 03"; then MOD=1
elif "$TOOLS/i2cscan" 0 0x50 0x50 2>/dev/null | grep -q "0x50: 03"; then MOD=1
fi
if [ "$MOD" = 1 ]; then
  log "SFP EEPROM 0x50: present (byte0=0x03)"
  log "  $( "$TOOLS/i2cscan" 1 0x50 0x50 2>/dev/null | grep '0x50: 03' | head -1 )"
else
  log "WARN  SFP EEPROM 0x50: ABSENT/NAK —— AE 不会建端口"
fi

# 1.4 bcmepon / sfp0
AE_UP=0
grep -q "^bcmepon " /proc/modules 2>/dev/null && AE_UP=1
# v20 (2026-12-03): SFP 口在系统里叫 sfp0（S19 rename 驱动建的 eth5）。
# 旧板/回滚状态仍可能是 eth5，这里自动识别，后面一律用 $SFPIF。
SFPIF=""
for _n in sfp0 eth5; do
  [ -e /sys/class/net/$_n ] && { SFPIF=$_n; break; }
done
ETH5=0
[ -n "$SFPIF" ] && ETH5=1
# 缺省成 sfp0：这样所有 `[ -e /sys/class/net/$SFPIF ]` 的判据在设备不在位时
# 仍然是 false（空变量会退化成 /sys/class/net/ 目录，永远为真）。
[ -n "$SFPIF" ] || SFPIF=sfp0
log "bcmepon loaded=$AE_UP  sfp0 present=$ETH5 (ifname=$SFPIF)"
if [ "$AE_UP" = 0 ] && [ "$ETH5" = 1 ]; then
  log "WARN  ${SFPIF:-sfp0} 在但 bcmepon 不在 —— 状态异常，不自动重启 AE 序列"
fi

# =====================================================================
# 2. 起 AE 序列（若 S19 没跑过）
# =====================================================================
if [ "$NO_AE" = 1 ]; then
  sec "2. AE bring-up: SKIPPED (--no-ae)"
else
  sec "2. AE bring-up"
  if [ "$AE_UP" = 1 ]; then
    log "bcmepon already loaded -> skip pmd/rdpa_mw/bcmepon/aeport"
  else
    if [ "$PSP_OK" = 0 ]; then
      log "ABORT: PSP 不是 1010，拒绝用错误 PSP 起 10G AE。先 bgw-wan-mode lan-ae10 + 重启。"
      AE_UP=-1
    elif [ "$MOD" = 0 ] && [ "$FORCE_MOD" = 0 ]; then
      log "ABORT: SFP EEPROM 读不到，AE 建不起来（先确认模块/笼；DAC 无 EEPROM 可加 --force-mod）"
      AE_UP=-1
    else
      [ "$MOD" = 0 ] && log "WARN  --force-mod: EEPROM 0x50 读不到，仍按用户要求起 AE"
      # 2.1 pmd
      if ! grep -q "^pmd " /proc/modules 2>/dev/null; then
        if [ -f "$EXTRA/pmd.ko" ]; then
          insmod "$EXTRA/pmd.ko" >>"$LOG" 2>&1
          log "insmod pmd.ko rc=$?"
        else
          log "WARN  $EXTRA/pmd.ko missing (continue)"
        fi
      else
        log "pmd already loaded"
      fi
      # 2.2 rdpa_mw: ioctl /dev/bcmrdpa 0xBDD09 -> rdpa_init_system_fiber -> wan_serdes_config(AE 10G)
      "$TOOLS/rdpa_mw" >>"$LOG" 2>&1
      log "rdpa_mw ioctl 0xBDD09 rc=$?"
      # 2.3 bcmepon（10G 不加 bgw_ae_force！）
      insmod "$TOOLS/bcmepon.ko" epon_usr_init=1 >>"$LOG" 2>&1
      log "insmod bcmepon.ko epon_usr_init=1 rc=$?"
      sleep 2
      if dmesg 2>/dev/null | grep -q "Failed to create wan port"; then
        log "ABORT: dmesg 'Failed to create wan port'（EponCreateWanPort 失败，避免 port.c BUG）"
        AE_UP=-1
      elif [ ! -f /proc/aemode/switch ]; then
        log "ABORT: /proc/aemode/switch 不存在（bcmepon 没初始化成功，看 dmesg）"
        AE_UP=-1
      else
        # 2.4 aeport 绑 switch
        "$TOOLS/aeport" 13 0 bcmsw >>"$LOG" 2>&1
        log "aeport 13 0 bcmsw rc=$?"
        ip link set $SFPIF up 2>>"$LOG"
        log "ip link set $SFPIF up rc=$?"
        AE_UP=1
        log "AE bring-up done; 等链路 settle ${SETTLE}s"
        sleep "$SETTLE"
      fi
    fi
  fi
fi

# =====================================================================
# 3. 采证
# =====================================================================
sec "3. evidence"

# 3.1 sfp0 sysfs
if [ -e /sys/class/net/$SFPIF ]; then
  for f in carrier speed operstate mtu; do
    log "$SFPIF.$f=$(cat /sys/class/net/$SFPIF/$f 2>/dev/null || echo n/a)"
  done
else
  log "${SFPIF:-sfp0}: ABSENT"
fi
log "--- ip -4 addr ---"
ip -4 addr show 2>/dev/null | tee -a "$LOG"
log "--- br-lan ports ---"
[ -d /sys/class/net/br-lan/brif ] && log "brif: $(ls /sys/class/net/br-lan/brif 2>/dev/null | tr '\n' ' ')" || log "br-lan: absent"

# 3.2 本端地址（--no-ae / --no-ip 不动）
if [ "$NO_AE" = 0 ] && [ "$NO_IP" = 0 ] && [ -e /sys/class/net/$SFPIF ]; then
  if [ -e /sys/class/net/br-lan/brif/$SFPIF ]; then DEVIP=br-lan; else DEVIP=$SFPIF; fi
  if ! ip -4 addr show dev "$DEVIP" 2>/dev/null | grep -q "inet ${LOCAL_IP%/*}/"; then
    ip addr add "$LOCAL_IP" dev "$DEVIP" 2>>"$LOG"
    log "ip addr add $LOCAL_IP dev $DEVIP rc=$?"
  else
    log "local ip $LOCAL_IP already on $DEVIP"
  fi
fi

# 3.3 ping
PING_LOSS=""
if [ -n "$PEER" ]; then
  ping -c 5 -W 2 "$PEER" >"$TMP.ping" 2>&1
  PRC=$?
  PING_LOSS=$(sed -n 's/.*, \([0-9][0-9]*\)% packet loss.*/\1/p' "$TMP.ping" | head -1)
  [ -n "$PING_LOSS" ] || PING_LOSS=100
  log "--- ping -c5 $PEER (loss=${PING_LOSS}% rc=$PRC) ---"
  tail -4 "$TMP.ping" | tee -a "$LOG"
fi

# 3.4 lifstat --raw 关键寄存器
"$TOOLS/lifstat" --raw >"$TMP.lif" 2>&1
LRC=$?
log "--- lifstat --raw rc=$LRC (key regs) ---"
line_of() { grep -E "$1" "$TMP.lif" 2>/dev/null | head -1; }
val_of()  { line_of "$1" | sed -n 's/.*= \(0x[0-9a-fA-F][0-9a-fA-F]*\).*/\1/p'; }
V_RESET=$(val_of '^TOP[[:space:]]+\+0x0004[[:space:]]+RESET')
V_CTRL=$(val_of  '^TOP[[:space:]]+\+0x0010[[:space:]]+CONTROL')
V_M3=$(val_of    '^MISC[[:space:]]+\+0x000c[[:space:]]+MISC_3')
V_RXST=$(val_of  '^XPCSRX\+0x0048[[:space:]]+RX_STATUS')
[ -n "$V_RESET" ] && log "0x80140004 EPON_TOP.RESET   = $V_RESET   (want 0x71)"
[ -n "$V_CTRL"  ] && log "0x80140010 EPON_TOP.CONTROL = $V_CTRL   (want 0x3)"
[ -n "$V_M3"    ] && log "0x8014404c MISC_3           = $V_M3   (want 0xa4)"
[ -n "$V_RXST"  ] && log "0x80143048 XPCSRX.RX_STATUS = $V_RXST   (want bit5=1)"
# 兜底：lifstat 解析失败时给出原始关键行，便于人工判断
for p in '^TOP[[:space:]]+\+0x0004' '^TOP[[:space:]]+\+0x0010' '^MISC[[:space:]]+\+0x000c' '^XPCSRX\+0x0048'; do
  line_of "$p" | sed 's/^/  raw: /' | tee -a "$LOG"
done

# 3.5 /proc/net/dev sfp0
log "--- /proc/net/dev ($SFPIF) ---"
NETH5=$(grep -E '^[[:space:]]*'"$SFPIF"':' /proc/net/dev 2>/dev/null)
[ -n "$NETH5" ] || log "${SFPIF:-sfp0}: no counter (netdev absent)"
grep -E '^[[:space:]]*'"$SFPIF"':' /proc/net/dev 2>/dev/null | tee -a "$LOG"

# =====================================================================
# 4. 判 PASS/FAIL
# =====================================================================
sec "4. verdict"
hexdec() { case "${1:-}" in 0x*|0X*) printf '%d' "$1" 2>/dev/null || echo -1 ;; *) echo -1 ;; esac; }
D_RESET=$(hexdec "$V_RESET"); D_CTRL=$(hexdec "$V_CTRL")
D_M3=$(hexdec "$V_M3");       D_RXST=$(hexdec "$V_RXST")
BAD=0; WARN=0

st_m3() {
  if [ "$1" -eq 164 ]; then echo "PASS"
  elif [ "$1" -eq 33554560 ]; then echo "FAIL(2.5G 值 0x02000080)"
  else echo "FAIL"; fi
}
st_reset() {
  if [ "$1" -eq 113 ]; then echo "PASS"
  elif [ "$1" -ge 0 ] && [ $(( $1 & 113 )) -eq 113 ]; then echo "PASS(掩码,额外位)"
  else echo "FAIL"; fi
}
st_ctrl() {
  if [ "$1" -eq 3 ]; then echo "PASS"
  elif [ "$1" -ge 0 ] && [ $(( $1 & 3 )) -eq 3 ]; then echo "PASS(掩码,额外位)"
  else echo "FAIL"; fi
}
st_rx() {
  if [ "$1" -ge 0 ] && [ $(( ($1 >> 5) & 1 )) -eq 1 ]; then echo "PASS"; else echo "FAIL"; fi
}

S_M3=$(st_m3 "$D_M3")
S_RESET=$(st_reset "$D_RESET")
S_CTRL=$(st_ctrl "$D_CTRL")
S_RX=$(st_rx "$D_RXST")
for s in "$S_M3" "$S_RESET" "$S_CTRL" "$S_RX"; do
  case "$s" in PASS) ;; PASS\(*) WARN=$((WARN+1)) ;; *) BAD=$((BAD+1)) ;; esac
done

log "判据: MISC_3=$S_M3  RESET=$S_RESET  CONTROL=$S_CTRL  RX_STATUS[5]=$S_RX"

CARRIER=$(cat /sys/class/net/$SFPIF/carrier 2>/dev/null || echo n/a)
SPEED=$(cat /sys/class/net/$SFPIF/speed 2>/dev/null || echo n/a)
LINK="down"; [ "$CARRIER" = "1" ] && [ "$SPEED" = "10000" ] && LINK="up(10000)"
log "link: carrier=$CARRIER speed=$SPEED -> $LINK ; ping loss=${PING_LOSS:-n/a}%"

if [ "$BAD" -gt 0 ]; then
  log "结论: FAIL —— 未进入 AE_10G 模式。先查 PSP(WanRate=1010)、S19/bcmepon dmesg、SerDes/XPCS。"
  RC=1
elif [ "$WARN" -gt 0 ]; then
  if [ "$LINK" = "up(10000)" ]; then
    log "结论: PASS(有掩码告警) —— 寄存器进 10G、sfp0 10000 up；以真流量为准。"
  else
    log "结论: 部分 —— 寄存器基本进 10G（有额外位），但 sfp0 未 10000 up，查 SerDes/对端。"
  fi
  RC=0
else
  if [ "$LINK" = "up(10000)" ]; then
    log "结论: PASS —— AE_10G 模式已建立，sfp0 10000 up，4 条寄存器判据全中。"
  else
    log "结论: 部分 —— 4 条寄存器判据全中（模式已是 10G），但 sfp0 链路未 10000 up；查 SerDes signal_detect/rx_lock 与对端。"
  fi
  RC=0
fi
log "log saved: $LOG"
exit "$RC"
