#!/bin/sh
# /lib/bgw-commit.sh -- task-72 (v12): persistent-boot commit.
#
# The ONLY automatic path to a long-term boot (Lead m00599): the CFE gate
# ONCE/HOLD state returns to HOLD after one consumption and the keypad
# interrupt no longer writes the gate, so after sysupgrade lands on the new
# slot and proves stable, bgw-commit writes:
#   1. PRIO4 bookkeeping record: state<active>=COMMITTED(2),
#      os_participating=1, commit_uptime_s=<uptime>  (via bgwprio_tool.sh,
#      telemetry only -- slot selection is mdata seq/committed).
#   2. Gate block p13 b0 (BGWGATE1): mode 0 HOLD -> 2 BOOT-ALWAYS.
#
# Gate b0 layout (verified against the live backup work/release/backups/
# 2026-11-20/mmcblk0p13.bin AND work/cfegate/gate.py build_block, the tool
# that wrote it): magic 8B 'BGWGATE1', version u32 LITTLE-endian=1 @8,
# mode u32 LE @12 (0=HOLD 1=BOOT-ONCE 2=BOOT-ALWAYS), crc u32 LE @16 =
# raw CRC32 (zlib.crc32 ^ 0xFFFFFFFF) over bytes 0..15. CFE reads the same
# fields with memcpy (bgwweb.c:146-149) on the little-endian ARM build.
# Bytes 20..511 are preserved as-is. Only b0 is touched (LBA 0);
# bgwprio_tool.sh only touches LBA 3/4; b1/b2 (PRIO1/CFG01) never written.
#
# Guards (all must hold before any write):
#   - /tmp/.bgw-overlay-mode == p14  (our preinit+overlay ran on eMMC)
#   - root device is /dev/mmcblk0p3 or /dev/mmcblk0p7 (real slot boot)
#   - BGW_COMMIT_DISABLE != 1
# Failure is NEVER silent: logger -t bgw-commit + /data/bgw-commit.state.
#
# arm: spawn a detached waiter that commits after the system has been up
# 30 more seconds (real /proc/uptime check, Lead m00582/m00599).
# disarm: kill the waiter. commit: run the guards + writes once.

# dev/tool/state are env-overridable for host-side fixture tests (same
# pattern as mdata-bump.sh); on the device the defaults apply.
BGW_COMMIT_DEV=${BGW_COMMIT_DEV:-/dev/mmcblk0p13}
BGW_COMMIT_TOOL=${BGW_COMMIT_TOOL:-/lib/bgw/bgwprio_tool.sh}
BGW_COMMIT_STATE=${BGW_COMMIT_STATE:-/data/bgw-commit.state}
BGW_COMMIT_PID=${BGW_COMMIT_PID:-/var/run/bgw-commit.pid}
BGW_COMMIT_STABLE_S=30

bgw_commit_log() {
	logger -t bgw-commit "$1" 2>/dev/null
	echo "bgw-commit: $1" > /dev/console 2>/dev/null
	echo "bgw-commit: $1" >> /tmp/bgw-commit.log 2>/dev/null
}

bgw_commit_fail() {
	bgw_commit_log "FAIL: $1"
	{ echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) FAIL: $1"; } >> "$BGW_COMMIT_STATE" 2>/dev/null
	exit 1
}

bgw_commit_uptime() {
	cut -d. -f1 /proc/uptime 2>/dev/null
}

bgw_commit_arm() {
	[ -f "$BGW_COMMIT_PID" ] && kill -0 "$(cat "$BGW_COMMIT_PID" 2>/dev/null)" 2>/dev/null && { bgw_commit_log "arm: waiter already running"; return 0; }
	(
		start=$(bgw_commit_uptime)
		while :; do
			now=$(bgw_commit_uptime)
			[ -n "$now" ] && [ "$now" -ge $(( start + BGW_COMMIT_STABLE_S )) ] && break
			sleep 5
		done
		/lib/bgw-commit.sh commit
	) &
	echo $! > "$BGW_COMMIT_PID" 2>/dev/null
	bgw_commit_log "armed: commit in >= $BGW_COMMIT_STABLE_S s (pid $!)"
	return 0
}

bgw_commit_disarm() {
	[ -f "$BGW_COMMIT_PID" ] && { kill "$(cat "$BGW_COMMIT_PID" 2>/dev/null)" 2>/dev/null; rm -f "$BGW_COMMIT_PID"; }
	bgw_commit_log "disarmed"
}

# raw CRC32 (zlib.crc32 ^ 0xFFFFFFFF) over hex region [from,to); 8 lowercase hex digits
# NOTE: busybox awk printf "%08x" clamps >= 2^31 to 7fffffff; use hx8
bgw_commit_calc_crc() {
	LC_ALL=C awk -v h="$1" -v from="$2" -v to="$3" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	function hx8(v,  s,i,d,p,k){ s=""; for(i=7;i>=0;i--){ p=1; for(k=0;k<i;k++) p=p*16; d=int(v/p)%16; s=s substr("0123456789abcdef",d+1,1) } return s }
	function bxor(a,b,  r,bit,i){ r=0; bit=1; for(i=0;i<32;i++){ if((a%2)!=(b%2)) r+=bit; a=int(a/2); b=int(b/2); bit=bit*2 } return r }
	BEGIN{
		c=4294967295
		for(i=from;i<to;i++){
			byte=h2d(substr(h,i*2+1,1))*16+h2d(substr(h,i*2+2,1))
			c=bxor(c,byte)
			for(j=0;j<8;j++){ if(c%2==1) c=bxor(int(c/2),3988292384); else c=int(c/2) }
		}
		printf "%s", hx8(c)
	}'
}

# hexlify 512 bytes of the gate block
bgw_commit_gate_hex() {
	dd if="$BGW_COMMIT_DEV" bs=512 count=1 2>/dev/null | hexdump -v -e '/1 "%02x"'
}

bgw_commit_gate_check() { # <hex> -> echoes mode on valid gate, rc 1 on invalid
	hex="$1"
	[ "${#hex}" = 1024 ] || return 1
	magic=$(echo "$hex" | awk '{print substr($0,1,16)}')
	[ "$magic" = "4247574741544531" ] || return 1
	ver=$(echo "$hex" | awk '{print substr($0,17,8)}')
	mode=$(echo "$hex" | awk '{print substr($0,25,8)}')
	crcle=$(echo "$hex" | awk '{print substr($0,33,8)}')
	# version/mode are stored LITTLE-endian (gate.py build_block, CFE memcpy
	# on LE ARM): ver=1 is bytes 01 00 00 00; mode is LE 0/1/2.
	[ "$ver" = "01000000" ] || return 1
	case "$mode" in
	00000000|01000000|02000000) ;;
	*) return 1 ;;
	esac
	calc=$(bgw_commit_calc_crc "$hex" 0 16)
	# stored crc is LITTLE-endian = byte-reversed BE hex; compare as strings
	# (busybox awk does not parse "0x.." strings in arithmetic)
	want_le=$(echo "$calc" | awk '{print substr($0,7,2) substr($0,5,2) substr($0,3,2) substr($0,1,2)}')
	[ "$crcle" = "$want_le" ] || return 1
	echo "$mode"
}

bgw_commit_write_gate() { # <mode-hex8>
	newmode="$1"
	hex=$(bgw_commit_gate_hex) || bgw_commit_fail "gate read failed"
	[ "${#hex}" = 1024 ] || bgw_commit_fail "gate read short (${#hex} chars)"
	cur=$(bgw_commit_gate_check "$hex")
	rc=$?
	if [ "$rc" = 0 ] && [ "$cur" = "$newmode" ]; then
		bgw_commit_log "gate already mode $newmode; no write needed"
		return 0
	fi
	if [ "$rc" = 0 ]; then
		basehex=$hex
	else
		bgw_commit_log "gate invalid/absent (rc=$rc); building fresh BGWGATE1 v1"
		# magic 8B + ver u32 LE 1 (bytes 01 00 00 00) = 24 hex chars, zero-pad to 1024
		basehex=$(LC_ALL=C awk 'BEGIN{printf "424757474154453101000000"; for(i=0;i<1000;i++) printf "0"}')
	fi
	newhex=$(echo "$basehex" | awk -v nm="$newmode" '{
		part1=substr($0,1,24) nm substr($0,33)
		print part1 }')
	crc=$(bgw_commit_calc_crc "$newhex" 0 16)
	full=$(echo "$newhex" | awk -v crc="$crc" '{
		# crc stored LITTLE-endian: b0=lowest byte
		b1=substr(crc,1,2); b2=substr(crc,3,2); b3=substr(crc,5,2); b4=substr(crc,7,2)
		print substr($0,1,32) b4 b3 b2 b1 substr($0,41) }')
	LC_ALL=C awk -v hx="$full" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	BEGIN{
		for(i=1;i<1024;i+=2) printf "%c", h2d(substr(hx,i,1))*16+h2d(substr(hx,i+1,1))
	}' > /tmp/bgw-gate.bin || bgw_commit_fail "gate build failed"
	[ "$(wc -c < /tmp/bgw-gate.bin)" = 512 ] || bgw_commit_fail "gate.bin size wrong"
	dd if=/tmp/bgw-gate.bin of="$BGW_COMMIT_DEV" bs=512 seek=0 conv=notrunc 2>/dev/null || bgw_commit_fail "gate dd write failed"
	sync
	rb=$(bgw_commit_gate_hex) || bgw_commit_fail "gate readback failed"
	cmp_hex=$(echo "$rb" | awk '{print substr($0,1,40)}')
	want_hex=$(echo "$full" | awk '{print substr($0,1,40)}')
	[ "$cmp_hex" = "$want_hex" ] || bgw_commit_fail "gate readback mismatch"
	chk=$(bgw_commit_gate_check "$rb") || bgw_commit_fail "gate readback crc invalid"
	rm -f /tmp/bgw-gate.bin
	bgw_commit_log "gate written: mode -> $newmode, readback+crc OK"
}

bgw_commit_commit() {
	mode=$(cat /tmp/.bgw-overlay-mode 2>/dev/null)
	[ "$mode" = p14 ] || bgw_commit_fail "overlay mode '$mode' != p14 (not our squashfs+data boot)"
	[ "$BGW_COMMIT_DISABLE" = 1 ] && bgw_commit_fail "BGW_COMMIT_DISABLE=1 set"
	# The final root is an overlay; /proc/mounts does not name the backing
	# slot. CFE pins the slot in the kernel cmdline (bcm63xx_dtb.c:506-556
	# dtb_set_chosen_root " root=/dev/mmcblk0pX rootwait "), so read it there.
	# BGW_COMMIT_SLOT is a host-fixture test override only.
	slot=${BGW_COMMIT_SLOT:-}
	if [ -z "$slot" ]; then
		cr=$(cat /proc/cmdline 2>/dev/null)
		case "$cr" in
		*root=/dev/mmcblk0p3*) slot=1; rootdev=/dev/mmcblk0p3 ;;
		*root=/dev/mmcblk0p7*) slot=2; rootdev=/dev/mmcblk0p7 ;;
		esac
	else
		rootdev=/dev/mmcblk0p$(( slot == 1 ? 3 : 7 ))
	fi
	[ -n "$slot" ] || bgw_commit_fail "cannot determine active slot from /proc/cmdline root="
	up=$(bgw_commit_uptime)
	[ -n "$up" ] || bgw_commit_fail "cannot read /proc/uptime"
	[ -x "$BGW_COMMIT_TOOL" ] || bgw_commit_fail "$BGW_COMMIT_TOOL missing"
	[ -e "$BGW_COMMIT_DEV" ] || bgw_commit_fail "$BGW_COMMIT_DEV missing"
	# 1. PRIO4 bookkeeping (telemetry; failures here warn but do not block the gate)
	# bgwprio_tool verify returns 0 even with NO record (magic_ok=0), so require
	# magic_ok=1 before trusting it; otherwise init the record first.
	if "$BGW_COMMIT_TOOL" verify > /tmp/bgw-prio.out 2>&1 && grep -q "magic_ok=1" /tmp/bgw-prio.out; then
		:
	elif "$BGW_COMMIT_TOOL" init >> /tmp/bgw-prio.out 2>&1; then
		bgw_commit_log "PRIO4 record initialized"
	else
		bgw_commit_log "WARN: PRIO4 verify+init failed (continuing; gate is the switch)"
	fi
	if "$BGW_COMMIT_TOOL" set "state$slot=2" "os_participating=1" "commit_uptime_s=$up" >> /tmp/bgw-prio.out 2>&1; then
		bgw_commit_log "PRIO4 committed: state$slot=2 os_participating=1 uptime=$up"
	else
		bgw_commit_log "WARN: PRIO4 set failed (bookkeeping only; continuing)"
	fi
	# 2. the actual switch: gate mode 0/1 -> 2 (BOOT-ALWAYS); mode stored u32 LE
	bgw_commit_write_gate "02000000" || bgw_commit_fail "gate write failed"
	{ echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) OK slot=$slot uptime=$up gate=BOOT-ALWAYS"; } >> "$BGW_COMMIT_STATE" 2>/dev/null
	rm -f "$BGW_COMMIT_PID" 2>/dev/null
	bgw_commit_log "COMMITTED slot $slot (root $rootdev, uptime $up s): boot persistence enabled"
	exit 0
}

case "$1" in
	arm) bgw_commit_arm ;;
	disarm) bgw_commit_disarm ;;
	commit) bgw_commit_commit ;;
	*) echo "usage: bgw-commit.sh {arm|disarm|commit}" >&2; exit 2 ;;
esac
