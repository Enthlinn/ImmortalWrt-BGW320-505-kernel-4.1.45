#!/bin/sh
# /lib/upgrade/platform.sh -- task-72 (v12, PLAN-V13)
# Replaces the upstream armsr EFI platform.sh (GPT partmap diff + ESP p1 +
# grub.cfg PARTUUID rewrite) -- all of it is meaningless on this box.
#
# BGW320-505 eMMC A/B layout (authoritative, NOTES-cfe.md:245):
#   p1 nvram  p2 bootfs1  p3 rootfs1  p4 mdata1_1  p5 mdata1_2
#   p6 bootfs2  p7 rootfs2  p8 mdata2_1  p9 mdata2_2
#   p10 wifi  p11 mfg  p12 nvram2  p13 misc  p14 data
# ROM slot pick at stage-1 (dev_bcm63xx_emmc_common.c:114-146,191-230):
#   mdata seq / committed decide the slot; p13 next_boot_slot has NO consumer.
#   Therefore the slot switch here = mdata seq bump on the TARGET slot's two
#   copies (cferam.000 seq = max(both slots) + 1, committed stays "1"),
#   then one reboot picks the new slot. FAIL-CLOSED: if the max seq is
#   already >= 998 the bump refuses (rc=1, no write, no reboot) instead of
#   wrapping to 000 -- 000 always loses the max-seq election, so a wrap
#   would pin the target slot silently forever; 998 is the vendor-package
#   marker and not an incrementable baseline.
#
# Image format: raw squashfs rootfs (magic "hsqs", 4KiB aligned). The very same
# file doubles as the CFE /part.html whole-slot write product.
#
# Write order (crash-safety, PLAN-V13):
#   W1 target rootfs (p3 or p7)  + readback md5
#   W2 target bootfs (p2 or p6), cloned from the ACTIVE bootfs + readback md5
#      (BGW_SKIP_BOOTFS=1 skips; identical partitions skip automatically)
#   W3 mdata seq bump on the target slot's two copies + CRC-verified readback
#      -- gated on /lib/upgrade/mdata-bump.sh (this repo's S5 tool; format per
#      Lead rev: mdata entries big-endian u32, 16B header, dataCrc =
#      zlib.crc32(region) XOR 0xFFFFFFFF over entry+16..data-end, hdrCrc over
#      entry[0..11]; live slot1 seq "019" @0x020, slot2 "020", committed "1"
#      @0x048, chains end 0x068; work/release/PLAN-V13.md section 1.3)
#   Failure semantics (keep the two cases separate, PLAN-V13):
#     (a) W1/W2 write or readback md5 mismatch -> NO mdata write; old slot
#         remains committed and selected; explicit exit, no reboot.
#     (b) W3 done but the new slot fails to load/verify -> CFE boot_begin has
#         DEMOTED + tries++ (ROM behavior), about 4 tries then the ROM falls
#         back to the old slot. This fallback is CFE-native, not ours.
#
# Context notes:
# - platform_pre_upgrade runs BEFORE switch_to_ramfs (real root still mounted);
#   slot detection lives there and is passed via /tmp/bgw-slot.env.
# - platform_do_upgrade / platform_copy_config run inside stage2 (RAM root);
#   /data and /tmp/.bgw-p14 are NOT mounted there; /dev/mmcblk0p* nodes exist.
# - do_stage2 does not check platform_do_upgrade's return value: any abort
#   must be an explicit "exit N" (N>0), which kills stage2 before the reboot.
#
# 2026-12-15 audit + pre-write md5 gate (reset/upgrade task):
#   - 标准 /sbin/sysupgrade 流程在本板可用：validate_firmware_image 会调
#     platform_check_image，stage1 的 stage2 会调 platform_pre_upgrade，
#     切 RAM root 后 do_stage2 调 platform_do_upgrade + platform_copy_config。
#   - 新增可选「写入前参考 md5」闸门（见下方 bgw_expected_md5）：
#     BGW_IMAGE_MD5 / /tmp/sysupgrade.md5 / <image>.md5 任一提供即强制匹配；
#     不提供时仅做结构校验 + 写后回读 md5（原始 squashfs 无内嵌校验和）。
#     注意：BGW_IMAGE_MD5 经 SSH 环境传给 stage1 的 validate_firmware_image，
#     stage2 由 ubus/upgraded 另起进程，环境变量不保证继承——要让「写入前
#     拒写」在 -F 绕过 stage1 时也生效，请用 sidecar 文件 /tmp/sysupgrade.md5
#     或 /tmp/sysupgrade.img.md5（两阶段都能读到）。
#   - 大小校验始终强制：magic hsqs + 恰好 201326592 B + 4K 对齐 +
#     squashfs 超级块 block_size/compression；W1 里再断言一次（防 -F 绕过）。
#   - 这些改动不影响既有 W1/W2/W3 写序与 A/B 回退语义（V4/V5 真机已验证）。

# stage2（RAM root）里 **没有 tr**（实机报 "do_stage2: line 103: tr: not found"），
# 所以大小写转换一律用 awk tolower()，awk 在 stage2 里是可用的。
bgw_lower() {
	awk '{ printf "%s", tolower($0) }' 2>/dev/null
}

# lowercase hex of <count> bytes at <skip> of <file> (busybox has no od; this
# reads hexdump -C and stops before the ASCII column).
bgw_hexbytes() { # <file> <skip> <count>
	dd if="$1" bs=1 skip="$2" count="$3" 2>/dev/null | hexdump -C | awk '
		{ for (i = 2; i <= NF; i++) { if ($i ~ /\|/) break; printf "%s", $i } }' | bgw_lower
}

# ---- optional pre-write md5 reference gate --------------------------------
# 原始 squashfs 镜像本身没有内嵌校验和，期望 md5 只能由外部给。来源优先级：
#   1) 环境变量 BGW_IMAGE_MD5（32 位十六进制；CI/操作者 export 后跑 sysupgrade；
#      stage1 的 validate_firmware_image 能读到；stage2 经 ubus/upgraded 另起
#      进程不保证继承，所以它只保证校验阶段拒绝，不保证 -F 下写入前）
#   2) /tmp/sysupgrade.md5 首行第一个字段（sysupgrade 会把镜像拷到
#      /tmp/sysupgrade.img；stage1 与 stage2 都能读到，-F 下也在 W0b 拦；
#      **推荐用这个**）
#   3) <镜像路径>.md5 首行第一个字段（镜像留在 /tmp 时有效，如 /tmp/x.img.md5）
# 注意 sidecar 是对「当前要刷的镜像」的期望值：换镜像时记得同步更新/删除，
# 否则会按旧 md5 拒绝新镜像（fail-closed，只拒写、不动旧槽）。
# 提供了参考 md5：不匹配/格式错就在任何写盘之前拒绝（fail-closed，旧槽不动、
# 不写 mdata）；没提供：记录日志，仍保留结构校验 + 写后回读 md5。
# 大小校验（恰好 201326592 B）独立于 md5，始终强制执行。
bgw_md5_valid_hex() {
	[ "${#1}" -eq 32 ] || return 1
	case "$1" in
	*[!0-9a-f]*) return 1 ;;
	esac
	return 0
}

# 输出期望 md5（小写 32 hex）；未提供参考时输出空；来源格式错返回 1。
bgw_expected_md5() { # <image>
	local img="$1" f hex
	if [ -n "${BGW_IMAGE_MD5:-}" ]; then
		hex=$(printf '%s' "$BGW_IMAGE_MD5" | bgw_lower)
		bgw_md5_valid_hex "$hex" || { echo "bgw-sysupgrade: BGW_IMAGE_MD5 malformed (want 32 hex)" >&2; return 1; }
		printf '%s\n' "$hex"
		return 0
	fi
	for f in /tmp/sysupgrade.md5 "$img.md5"; do
		[ -f "$f" ] || continue
		hex=$(awk 'NR==1{print $1}' "$f" 2>/dev/null | bgw_lower)
		bgw_md5_valid_hex "$hex" || { echo "bgw-sysupgrade: $f malformed (first field is not 32 hex)" >&2; return 1; }
		printf '%s\n' "$hex"
		return 0
	done
	return 0
}

# 0 = 匹配/未提供参考；1 = 不匹配/格式错/读不了镜像。调用前/写盘前均检查。
bgw_check_expected_md5() { # <image>
	local img="$1" want got
	want=$(bgw_expected_md5 "$img") || return 1
	if [ -z "$want" ]; then
		bgw_log "md5: no reference supplied (structural checks + post-write readback only)"
		return 0
	fi
	got=$(bgw_md5_of_file "$img")
	if [ "$got" != "$want" ]; then
		echo "bgw-sysupgrade: $img: md5 mismatch (want $want got ${got:-<read failed>}); refusing to write" >&2
		bgw_log "md5: image mismatch (want $want got ${got:-<read failed>}); refusing to write"
		return 1
	fi
	bgw_log "md5: image verified against reference before write: $got"
	return 0
}

platform_check_image() {
	[ "$#" -gt 1 ] && return 1
	local file="$1" magic size blk bytes_used comp
	[ -f "$file" ] || { echo "$file: not a file" >&2; return 1; }
	magic=$(dd if="$file" bs=4 count=1 2>/dev/null)
	[ "$magic" = "hsqs" ] || { echo "$file: bad magic (not squashfs)" >&2; return 1; }
	size=$(wc -c < "$file" 2>/dev/null)
	[ -n "$size" ] || return 1
	[ $((size % 4096)) -eq 0 ] || { echo "$file: size $size not 4KiB aligned" >&2; return 1; }
	# V5 (2026-11-20): a release rootfs slot is ALWAYS the full 192MiB slot and
# W1 can only compare readback against the image itself, so a truncated but
# magic-valid download would be written, bumped and booted as a half rootfs.
# Require the exact contract size instead of "<= slot": fail-closed, cheap.
	[ "$size" -eq 201326592 ] || {
		echo "$file: size $size != full 192MiB rootfs slot (201326592)" >&2; return 1; }
	# superblock sanity: block_size LE u32 @12, compression LE u16 @20.
	# NOTE: this busybox has NO od applet (V5 first run: "od: not found" made
	# blk='' and refused EVERY image, good ones included) -- parse hexdump -C.
	blk=$(bgw_hexbytes "$file" 12 4)
	comp=$(bgw_hexbytes "$file" 20 2)
	case "$blk" in
	00100000|00200000|00400000|00800000|00000100|00000200|00000400|00000800|00001000) : ;;
	*) echo "$file: bad squashfs block_size bytes '$blk'" >&2; return 1 ;;
	esac
	case "$comp" in
	0100|0200|0300|0400|0500|0600) : ;;
	*) echo "$file: bad squashfs compression bytes '$comp'" >&2; return 1 ;;
	esac
	# 可选参考 md5：提供则在 stage1 就拒掉下载损坏/拿错镜像（sysupgrade -T 也会走这里）
	bgw_check_expected_md5 "$file" || return 1
	return 0
}

# ---- slot detection (real root still mounted) -------------------------------
# v12 roots are OVERLAYFS: /proc/self/mountinfo reports "/" with an anonymous
# 0:16 device and the real squashfs rootfs only shows up as the "/rom"
# lowerdir, so the old "$5==\"/\" && $3 !~ /^0:/" scan found nothing and V4
# died with "cannot resolve root device" (rc=256). Resolve the device backing
# /rom first, then a non-anonymous "/", then fall back to cmdline root=.
bgw_partno_of_dev() { # <major:minor> -> 3|7 or empty
	local name
	name=$(basename "$(readlink -f "/sys/dev/block/$1" 2>/dev/null)" 2>/dev/null)
	case "$name" in
	mmcblk0p3) echo 3 ;;
	mmcblk0p7) echo 7 ;;
	esac
}

bgw_partno_of_path() { # <device path, e.g. /dev/root> -> 3|7 or empty
	local p
	p=$(readlink -f "$1" 2>/dev/null)
	[ -n "$p" ] || p="$1"
	case "$(basename "$p")" in
	mmcblk0p3) echo 3 ;;
	mmcblk0p7) echo 7 ;;
	esac
}

bgw_detect_slot() {
	local dev partno cmdline_root slot mp w
	case "$BGW_SLOT" in
	1|2) echo "$BGW_SLOT"; return 0 ;;
	0) echo "bgw-sysupgrade: BGW_SLOT=0 refuses detection" >&2; return 1 ;;
	esac
	cmdline_root=""
	for w in $(cat /proc/cmdline 2>/dev/null); do
		case "$w" in
		root=*) cmdline_root=$(echo "$w" | cut -d= -f2-) ;;
		esac
	done
	# (a) device actually backing the mounted root: /rom holds the squashfs
	#     rootfs on an overlayfs root; "/" is consulted for ext4-era roots.
	partno=""
	for mp in /rom /; do
		dev=$(awk -v mp="$mp" '$5==mp && $3 !~ /^0:/ {print $3; exit}' /proc/self/mountinfo 2>/dev/null)
		[ -n "$dev" ] || continue
		partno=$(bgw_partno_of_dev "$dev")
		[ -n "$partno" ] && break
		partno="unknown"
	done
	# (b) fallback: the kernel cmdline names the rootfs partition directly
	case "$partno" in
	""|unknown) partno=$(bgw_partno_of_path "$cmdline_root") ;;
	esac
	case "$partno" in
	3|7) : ;;
	*) echo "bgw-sysupgrade: cannot resolve root device (mountinfo /rom,/ ; cmdline root='$cmdline_root')" >&2; return 1 ;;
	esac
	# cross-check with the kernel cmdline when it names a partition or slot fs
	case "$cmdline_root" in
	/dev/mmcblk0p3|rootfs1) [ "$partno" = 3 ] || { echo "bgw-sysupgrade: cmdline vs mountinfo disagree ($cmdline_root vs p$partno)" >&2; return 1; } ;;
	/dev/mmcblk0p7|rootfs2) [ "$partno" = 7 ] || { echo "bgw-sysupgrade: cmdline vs mountinfo disagree ($cmdline_root vs p$partno)" >&2; return 1; } ;;
	"") : ;; # netboot cmdline has an empty root=; mountinfo is authoritative
	esac
	[ "$partno" = 3 ] && slot=1 || slot=2
	echo "$slot"
	return 0
}

bgw_log() {
	echo "bgw-sysupgrade: $1" > /dev/console 2>/dev/null
	echo "bgw-sysupgrade: $1" >> /tmp/bgw-sysupgrade.log 2>/dev/null
}

platform_pre_upgrade() {
	local slot target
	platform_check_image "$1" || exit 1
	slot=$(bgw_detect_slot) || exit 1
	{
		echo "SLOT=$slot"
		if [ "$slot" = 2 ]; then
			echo "ROOTFS_ACTIVE=/dev/mmcblk0p7"
			echo "ROOTFS_TARGET=/dev/mmcblk0p3"
			echo "BOOTFS_ACTIVE=/dev/mmcblk0p6"
			echo "BOOTFS_TARGET=/dev/mmcblk0p2"
			# mdata must belong to the TARGET slot (p3/p4/p5), not the active one:
			# bumping the ACTIVE slot's seq keeps the election on the old slot and
			# the upgrade silently never activates (V4 bug 2, 2026-11-20).
			echo "MDATA_PRIMARY=/dev/mmcblk0p4"
			echo "MDATA_SHADOW=/dev/mmcblk0p5"
		else
			echo "ROOTFS_ACTIVE=/dev/mmcblk0p3"
			echo "ROOTFS_TARGET=/dev/mmcblk0p7"
			echo "BOOTFS_ACTIVE=/dev/mmcblk0p2"
			echo "BOOTFS_TARGET=/dev/mmcblk0p6"
			# target slot is 2 => its mdata pair is p8/p9 (see comment above)
			echo "MDATA_PRIMARY=/dev/mmcblk0p8"
			echo "MDATA_SHADOW=/dev/mmcblk0p9"
		fi
	} > /tmp/bgw-slot.env

	# 2026-12-16: wipe the TARGET slot's persistent overlay (upper/work) before
	# flashing. Stock OpenWrt starts an upgrade with a fresh rootfs_data; here
	# each slot has its own overlay on p14 (/data/overlay/slotN), and keeping
	# the old one leaked stale config/files into the newly flashed slot:
	#   - keep-config: stale non-whitelisted files stayed (whitelisted ones
	#     were overwritten by the restored backup), so the slot was not fresh;
	#   - no-keep (-n): no backup is restored, yet the old /etc/config/* from
	#     the target slot's previous boot survived, so "don't keep settings"
	#     silently kept old settings.
	# /data (p14) is still mounted here (pre-switch_to_ramfs); the active slot's
	# overlay is untouched.
	target=$((3 - slot))
	if [ -d "/data/overlay/slot${target}" ]; then
		rm -rf "/data/overlay/slot${target}/upper" "/data/overlay/slot${target}/work" 2>/dev/null
		mkdir -p "/data/overlay/slot${target}/upper" "/data/overlay/slot${target}/work" 2>/dev/null
		if [ -d "/data/overlay/slot${target}/upper" ] && [ -d "/data/overlay/slot${target}/work" ]; then
			sync
			bgw_log "pre-upgrade: target slot $target overlay cleared"
		else
			bgw_log "pre-upgrade: ERROR cannot clear target slot $target overlay; aborting"
			exit 1
		fi
	else
		bgw_log "pre-upgrade: WARN /data/overlay/slot$target missing; target overlay not cleared"
	fi

	# Drop any stale parked backup from an earlier interrupted upgrade (p14
	# root; visible as /data/sysupgrade.tar while /data is mounted). Without
	# this a later -n upgrade could restore an old backup at next boot.
	rm -f /data/sysupgrade.tar /tmp/.bgw-p14/sysupgrade.tar 2>/dev/null

	sync
	bgw_log "pre-upgrade: active slot $slot; env written to /tmp/bgw-slot.env"
}

# ---- stage2: write the inactive slot ----------------------------------------
bgw_md5_of_file() { md5sum "$1" 2>/dev/null | awk '{print $1}'; }

# md5 of the first N bytes of a block device (streaming, no RAM cost)
bgw_md5_prefix() {
	local n
	n=$(( $2 / 4096 ))
	dd if="$1" bs=4096 count=$n 2>/dev/null | md5sum | awk '{print $1}'
}

bgw_part_bytes() {
	local s
	s=$(cat /sys/class/block/$(basename "$1")/size 2>/dev/null)
	[ -n "$s" ] || return 1
	echo $(( s * 512 ))
}

platform_do_upgrade() {
	local image="$1" imgsize partbytes md5 rb t
	[ -f /tmp/bgw-slot.env ] && . /tmp/bgw-slot.env
	[ -n "$SLOT" ] || { bgw_log "no slot env (platform_pre_upgrade did not run)"; exit 1; }
	[ -b "$ROOTFS_TARGET" ] || { bgw_log "target rootfs $ROOTFS_TARGET missing"; exit 1; }

	# W0 guard: the mdata pair must belong to the TARGET slot (p7 -> p8/p9,
	# p3 -> p4/p5). A swapped env bumps the ACTIVE slot, which keeps the ROM
	# election on the old slot: the write succeeds, nothing ever activates.
	case "$ROOTFS_TARGET:$MDATA_PRIMARY:$MDATA_SHADOW" in
	/dev/mmcblk0p7:/dev/mmcblk0p8:/dev/mmcblk0p9) : ;;
	/dev/mmcblk0p3:/dev/mmcblk0p4:/dev/mmcblk0p5) : ;;
	*) bgw_log "W0: inconsistent slot env (rootfs=$ROOTFS_TARGET mdata=$MDATA_PRIMARY/$MDATA_SHADOW); refusing to touch mdata"; exit 1 ;;
	esac

	# W0b: 写入前再走一次可选参考 md5。sidecar（/tmp/sysupgrade.md5 或
	# <image>.md5）在两阶段都生效，所以 -F 绕过 stage1 时这里仍会拒写；
	# 只给了 BGW_IMAGE_MD5 环境变量时，stage2 可能读不到（见文件头说明），
	# 但仍由 W1 的 magic/大小/对齐断言与写后回读 md5 兜底。
	bgw_check_expected_md5 "$image" || {
		bgw_log "md5 gate failed before W1; aborting: no dd, no mdata write, old slot stays"
		echo "sysupgrade-abort: image md5 mismatch" >&2
		exit 1
	}

	# W1: rootfs ----------------------------------------------------------
	imgsize=$(wc -c < "$image")
	partbytes=$(bgw_part_bytes "$ROOTFS_TARGET") || { bgw_log "cannot size $ROOTFS_TARGET"; exit 1; }
	[ "$imgsize" -le "$partbytes" ] || { bgw_log "image $imgsize > target slot $partbytes"; exit 1; }
	# -F bypasses platform_check_image; the readback only proves "target == file",
	# so re-assert the full-slot contract here (V5, 2026-11-20).
	[ "$imgsize" -eq "$partbytes" ] || { bgw_log "W1: image $imgsize != slot $partbytes (partial image refused)"; exit 1; }
	# readback reads imgsize/4096 whole blocks: a non-4K image would make the
	# prefix md5 cover fewer bytes than were written. check_image enforces
	# this too, but -F bypasses it, so re-assert here (fail-closed).
	[ $(( imgsize % 4096 )) = 0 ] || { bgw_log "W1: image size $imgsize not 4K-aligned"; exit 1; }
	bgw_log "W1: writing rootfs: $image ($imgsize bytes) -> $ROOTFS_TARGET"
	dd if="$image" of="$ROOTFS_TARGET" bs=1M conv=fsync 2>/tmp/bgw-dd.err || {
		bgw_log "W1: dd failed (target rootfs inconsistent; old slot untouched; no mdata write)"; exit 1; }
	md5=$(bgw_md5_of_file "$image")
	rb=$(bgw_md5_prefix "$ROOTFS_TARGET" "$imgsize")
	[ "$rb" = "$md5" ] || { bgw_log "W1: readback mismatch (want $md5 got $rb); NO mdata write, old slot stays"; exit 1; }
	bgw_log "W1: verified readback md5 $md5"

	# W2: bootfs clone (active -> target), skipped when already identical ----
	if [ "$BGW_SKIP_BOOTFS" != 1 ] && [ -b "$BOOTFS_TARGET" ]; then
		t=$(bgw_md5_prefix "$BOOTFS_ACTIVE" "$(bgw_part_bytes "$BOOTFS_ACTIVE")")
		rb=$(bgw_md5_prefix "$BOOTFS_TARGET" "$(bgw_part_bytes "$BOOTFS_TARGET")")
		if [ "$t" = "$rb" ]; then
			bgw_log "W2: bootfs already in sync, skipping"
		else
			bgw_log "W2: cloning bootfs $BOOTFS_ACTIVE -> $BOOTFS_TARGET"
			dd if="$BOOTFS_ACTIVE" of="$BOOTFS_TARGET" bs=1M conv=fsync 2>/tmp/bgw-dd.err || {
				bgw_log "W2: dd failed (target bootfs inconsistent; no mdata write; old slot stays)"; exit 1; }
			t=$(bgw_md5_prefix "$BOOTFS_ACTIVE" "$(bgw_part_bytes "$BOOTFS_ACTIVE")")
			rb=$(bgw_md5_prefix "$BOOTFS_TARGET" "$(bgw_part_bytes "$BOOTFS_TARGET")")
			[ "$t" = "$rb" ] || { bgw_log "W2: readback mismatch (want $t got $rb); NO mdata write, old slot stays"; exit 1; }
			bgw_log "W2: verified readback md5 $t"
		fi
	else
		bgw_log "W2: skipped (BGW_SKIP_BOOTFS=1 or no target bootfs)"
	fi

	# W3: mdata seq bump on the target slot (selects the new slot at boot) --
	if [ -f /lib/upgrade/mdata-bump.sh ]; then
		. /lib/upgrade/mdata-bump.sh
		if bgw_mdata_mark_next_boot "$SLOT"; then
			bgw_log "W3: mdata seq bumped + verified; rebooting into slot $(( 3 - slot )) rootfs"
		else
			rc=$?
			bgw_log "W3: mdata bump FAILED (rc=$rc) -- NOT rebooting; old slot still selected"
			last=$(tail -n 1 /tmp/bgw-sysupgrade.log 2>/dev/null)
			[ -n "$last" ] || last="mdata bump failed, no detail in /tmp/bgw-sysupgrade.log"
			bgw_log "W3: last error: $last"
			echo "sysupgrade-abort: W3 mdata bump failed: $last" >&2
			exit 3
		fi
	else
		bgw_log "W3-PENDING: /lib/upgrade/mdata-bump.sh absent (S5 tool not installed yet)"
		bgw_log "W1/W2 written + verified; mdata NOT touched; NOT rebooting."
		bgw_log "Old slot remains committed and selected (ROM picks by mdata seq)."
		exit 2
	fi
}

platform_copy_config() {
	# stage2 context: RAM root, p14 not mounted. Park the backup tar on p14;
	# preinit restores it from /tmp/.bgw-p14/sysupgrade.tar (80_mount_root).
	# The backup set itself is the stock whitelist: /etc/sysupgrade.conf +
	# /lib/upgrade/keep.d (tar.sh builds $UPGRADE_BACKUP), NOT a whole-copy.
	local up="${UPGRADE_BACKUP:-}" cand
	if [ -z "$up" ] || [ ! -f "$up" ]; then
		for cand in /tmp/sysupgrade.tgz /tmp/sysupgrade.tar; do
			if [ -f "$cand" ]; then up="$cand"; break; fi
		done
	fi
	[ -n "$up" ] && [ -f "$up" ] || { bgw_log "no config backup tar found; nothing to park"; return 0; }
	mkdir -p /mnt 2>/dev/null
	if mount -t ext4 -o rw,noatime /dev/mmcblk0p14 /mnt 2>/dev/null; then
		cp "$up" /mnt/sysupgrade.tar 2>/dev/null && sync
		umount /mnt 2>/dev/null
		bgw_log "config backup parked on p14 (restored by preinit)"
	else
		bgw_log "WARN: p14 not mountable; config backup NOT parked"
	fi
}
