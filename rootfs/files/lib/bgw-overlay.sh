#!/bin/sh
# /lib/bgw-overlay.sh -- task-72 (v12, rev per PLAN-V13): root overlay setup.
# Called by /lib/preinit/80_mount_root with argument "start", BEFORE fstools
# ever gets a chance to decide the overlay (it would pick volatile tmpfs:
# vendor GPT has no rootfs_data volume for it to find).
#
# Root fstype = LAST /proc/mounts line with mountpoint "/" (the "rootfs" pseudo
# entry sorts first; the real root comes later):
#   ext4     : v11 whole-root image. Remount rw and return (v11-compatible).
#   squashfs : v12 image. Overlay lowerdir=/, upper+work on p14 (/data),
#              PER-SLOT: /data/overlay/slot1 or slot2 (Lead rev: keep
#              /lib/apk/db and /etc from polluting across A/B slots).
#   other    : treated like squashfs (generic read-only root).
#
# Slot detection (preinit context): root device in /proc/mounts is
# /dev/mmcblk0p3 -> slot1, /dev/mmcblk0p7 -> slot2; anything else (netboot RAM
# root, unknown) -> slot1. BGW_SLOT=1|2 overrides for testing.
#
# Ladder:
#   1. p14 ext4 rw + healthy (write test, >= 16384 KB free) -> per-slot upper
#   2. p14 unusable -> tmpfs upper/work in /tmp/.bgw-ov, DEGRADED banner
#   3. overlay mount fails -> stay on read-only root, return 1 (degraded boot)
#
# Guarantees kept from v11 (task-71):
#   - p14 stays a plain ext4 filesystem (CFE liveness reads the superblock,
#     REPORT-slot-safety.md:1786). The overlay is only a directory inside it.
#   - S09bgw-data still mounts p14 at /data on its own (same device mounted
#     twice is fine); its three /data degradation modes are untouched.
#   - noanonmount trio still required under squashfs: zz-bgw-noanonmount,
#     10-mount no-op, 11-anonmount deleted (all v11 recipe steps, carried over).
#
# 2026-12-15 语义变更（恢复出厂 = 清空整个 /data 分区，不再只是删 overlay）：
#   - 旧实现（bgw_ov_wipe_overlays）只 rm -rf 两槽 upper/work，p14 底层
#     （rdpa*.ko、bootfs/rootfs 备份镜像、日志、用户文件）全部保留。
#   - 新实现（bgw_ov_wipe_data）：preinit 早期把 p14 umount 后整分区
#     mkfs.ext4 -F，再重挂并重建最小目录 /data/system 与
#     /data/overlay/slot{1,2}/{upper,work}；旧 /data 上的一切（含我们放的
#     备份与日志）随格式化一起消失——这是本需求的预期行为。
#   - 触发条件与短按语义不变：.factory-reset-requested 必做；
#     .factory-reset-pending 仅 held_ms >= threshold_ms（10 s 阈值由
#     bgw-resetbtn -t 10000 落盘）才做，不足阈值只丢弃、不擦除。
#   - 失败绝不 brick：umount/guard/mkfs/重挂失败都保留（或回退 tmpfs）
#     正常开机，并写 /tmp/.bgw-reset-status 与 kmsg/串口/日志；详见
#     bgw_ov_wipe_data 头部注释。
#
# Post-pivot geometry (stock OpenWrt pivot dance, /lib/functions/preinit.sh):
#   /             = overlay (lowerdir=/rom)
#   /rom          = old squashfs root
#   /tmp          = tmpfs mounted by /lib/preinit/01_bgw_tmp; the pivot does
#                   "mount -o move /tmp /tmp", so the tmpfs CONTENTS (and any
#                   child mount under them) move into the new root
#   /tmp/.bgw-p14 = p14 backing ext4. Mounted here BEFORE the pivot; the move
#                   carries the child mount along, so this single path is
#                   valid both pre- and post-pivot (P0-2 single constant).
#   /data         = bind of /tmp/.bgw-p14, set up after the pivot in p14 mode
#                   only, for the /data consumers (bgw-data-ensure S09,
#                   bgw-commit state file)
#
# State file /tmp/.bgw-overlay-mode: p14 | tmpfs | ro-root | ext4-rw
# Consumed by /sbin/firstboot (v12); useful for diagnostics.

# ---- 设备与测试钩子 --------------------------------------------------------
# 下面都是生产默认值；env 覆盖只给离线 selftest / 单元测试用，开机脚本不设置。
#   BGW_OVERLAY_DEV             /data 分区设备（生产只允许 /dev/mmcblk0p14）
#   BGW_OVERLAY_P14MP           p14 挂载点（默认 /tmp/.bgw-p14）
#   BGW_MOUNTS                  挂载表（默认 /proc/mounts；测试用假表）
#   BGW_OVERLAY_ALLOW_REGULAR=1 允许目标为普通文件（仅测试）
#   BGW_OVERLAY_NO_MAIN=1       只加载函数、不执行 start（仅测试）
#   BGW_OVERLAY_MIN_KB          p14 最小空闲 KB（默认 16384）
#   BGW_RESET_LOG               重置过程日志（默认 /tmp/bgw-reset.log，tmpfs）
#   BGW_RESET_STATUS            重置结果标记（默认 /tmp/.bgw-reset-status）
#   BGW_KMSG_DEV/BGW_CONSOLE_DEV 日志落点（默认 /dev/kmsg、/dev/console）
BGW_OVERLAY_DEV=${BGW_OVERLAY_DEV:-/dev/mmcblk0p14}
P14MP=${BGW_OVERLAY_P14MP:-/tmp/.bgw-p14}
BGW_MOUNTS=${BGW_MOUNTS:-/proc/mounts}
BGW_OVERLAY_MIN_KB=${BGW_OVERLAY_MIN_KB:-16384}
BGW_RESET_LOG=${BGW_RESET_LOG:-/tmp/bgw-reset.log}
BGW_RESET_STATUS=${BGW_RESET_STATUS:-/tmp/.bgw-reset-status}
BGW_KMSG_DEV=${BGW_KMSG_DEV:-/dev/kmsg}
BGW_CONSOLE_DEV=${BGW_CONSOLE_DEV:-/dev/console}
# 厂商内核是 Linux 4.1.x：mke2fs 1.47.3 的默认特征（orphan_file、
# metadata_csum、64bit、flex_bg...）4.1 内核不认识，挂载会直接失败。
# 下面这组与 work/emmc-install/build.sh 给 ext4 rootfs 用的限制一致：只留
# 4.1 能挂的 has_journal/ext_attr/resize_inode/filetype/extent/sparse_super/
# large_file（ext_attr/resize_inode 由 mkfs.ext4 自动补上）。不传 -O 就会
# 出现「mkfs 成功、挂载失败」的砖机路径，改这里务必先看 build.sh:22 与
# BUILD-emmc-install.md §9。
BGW_DATA_FEATURES="has_journal,^dir_index,^metadata_csum,^64bit,^orphan_file,^flex_bg,^huge_file,^dir_nlink,^extra_isize"
BGW_DATA_MKFS=${BGW_DATA_MKFS:-mkfs.ext4}
# 清空 /data 时的触发上下文（写入审计日志）。
BGW_OV_WIPE_CTX="trigger=unknown"

bgw_ov_kmsg() {
	# 用 >>：/dev/kmsg 与 /dev/console 是字符设备，追加写等价于逐条记录；
	# 测试里重定向到普通文件时也不会互相覆盖。
	echo "bgw-overlay: $1" >> "$BGW_KMSG_DEV" 2>/dev/null
	echo "bgw-overlay: $1" >> "$BGW_CONSOLE_DEV" 2>/dev/null
}

# 挂载表查询：bgw_ov_mp_mounted <mp> [fstype]
bgw_ov_mp_mounted() {
	local mp="$1" fs="${2:-}"
	if [ -n "$fs" ]; then
		awk -v mp="$mp" -v fs="$fs" '$2==mp && $3==fs {f=1} END{exit !f}' "$BGW_MOUNTS" 2>/dev/null
	else
		awk -v mp="$mp" '$2==mp {f=1} END{exit !f}' "$BGW_MOUNTS" 2>/dev/null
	fi
}

# 读设备/文件的 ext4 UUID（仅做日志，失败返回空）。
bgw_ov_uuid() {
	local out=""
	if command -v blkid >/dev/null 2>&1; then
		out=$(blkid "$1" 2>/dev/null | sed -n 's/.*UUID="\([^"]*\)".*/\1/p' | head -n 1)
		[ -n "$out" ] || out=$(blkid -p -s UUID -o value "$1" 2>/dev/null | head -n 1)
	fi
	printf '%s' "$out"
}

# 重建 /data 后的最小目录：/data/system 与两槽 overlay 的 upper/work。
# /data/scratchpad 不在这里造：S09 bgw-data 发现缺失时会从镜像内
# /etc/bgw/factory/scratchpad.seed 重新播种（见 bgw-data-ensure.sh）。
bgw_ov_data_min_dirs() {
	mkdir -p "$P14MP/system" \
	         "$P14MP/overlay/slot1/upper" "$P14MP/overlay/slot1/work" \
	         "$P14MP/overlay/slot2/upper" "$P14MP/overlay/slot2/work" 2>/dev/null
}

# ---- 重置过程日志（/tmp + kmsg + 串口 + 新 /data 审计） --------------------
# 清空 /data 后旧的 /data/system 日志随分区一起消失，所以过程日志先写
# /tmp（tmpfs；pivot 后会跟着搬到新 root，直到下次重启）并同步打 kmsg 与
# 串口；重挂新 /data 后再往 /data/system/bgw-overlay.log 落一份持久摘要。
bgw_reset_log() {
	local ts up
	ts=$(date '+%Y-%m-%dT%H:%M:%S' 2>/dev/null)
	[ -n "$ts" ] || ts="epoch-$(date +%s 2>/dev/null)"
	up=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)
	printf '%s uptime=%s %s\n' "$ts" "$up" "$*" >> "$BGW_RESET_LOG" 2>/dev/null
	echo "bgw-overlay: reset: $*" >> "$BGW_KMSG_DEV" 2>/dev/null
	echo "bgw-overlay: reset: $*" >> "$BGW_CONSOLE_DEV" 2>/dev/null
	return 0
}

# 把 /tmp 状态复制到当前挂载的 p14（仅当 p14 确实挂载着且 system 可写）。
bgw_reset_persist_status() {
	[ -f "$BGW_RESET_STATUS" ] || return 0
	bgw_ov_mp_mounted "$P14MP" ext4 || return 0
	[ -d "$P14MP/system" ] || return 0
	[ -w "$P14MP/system" ] || return 0
	cp "$BGW_RESET_STATUS" "$P14MP/system/bgw-reset-status" 2>/dev/null
	return 0
}

# 结果标记：/tmp/.bgw-reset-status（本次开机内有效；失败也能查），并尽量在
# /data/system/bgw-reset-status 留一份持久副本（新 /data 可写时）。
# state: ok | failed-kept-old | failed-unmounted | failed-minimal | dropped-short-press
bgw_reset_status() {
	local state="$1" reason="$2" detail="$3"
	{
		echo "state=$state"
		echo "reason=$reason"
		echo "detail=$detail"
		echo "epoch=$(date +%s 2>/dev/null)"
		echo "uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)"
		echo "slot=$(bgw_ov_slot 2>/dev/null)"
		echo "dev=$BGW_OVERLAY_DEV"
		echo "log=$BGW_RESET_LOG"
	} > "$BGW_RESET_STATUS" 2>/dev/null
	bgw_reset_persist_status
	return 0
}

# ----------------------------------------------------------------- v18 (O3)
# p14-side audit log: $P14MP/system/bgw-overlay.log, i.e. /data/system/
# bgw-overlay.log after the pivot.  It lives on the p14 backing ext4, NOT in the
# overlay upper, so it survives the very wipe it records.  Rationale (O3 in
# work/resetbtn-verify-report.md): the only current evidence that a factory wipe
# happened is "the intent file was consumed"; kmsg gets flooded by bgw-txh and
# is gone by the time anyone looks.  This adds a text trace, nothing else.
#
# STRICTLY OBSERVATIONAL: every failure path returns 0, no decision in this file
# reads it, and it is only called from the wipe paths.  Preinit runs before
# /data is bind-mounted, hence $P14MP.
BGW_OV_LOG_MAX=65536
bgw_ov_log() {
	local f ts sz up
	[ -n "$P14MP" ] || return 0
	[ -d "$P14MP/system" ] || return 0
	[ -w "$P14MP/system" ] || return 0
	f="$P14MP/system/bgw-overlay.log"
	if [ -f "$f" ]; then
		sz=$(wc -c < "$f" 2>/dev/null)
		case "$sz" in ''|*[!0-9]*) sz=0 ;; esac
		if [ "$sz" -gt "$BGW_OV_LOG_MAX" ]; then
			rm -f "$f.1" 2>/dev/null
			mv "$f" "$f.1" 2>/dev/null
		fi
	fi
	ts=$(date '+%Y-%m-%dT%H:%M:%S' 2>/dev/null)
	[ -n "$ts" ] || ts=epoch-$(date +%s 2>/dev/null)
	up=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)
	# 调用方（bgw_ov_wipe_data / pending_reset）在关键步骤后 sync。
	echo "$ts uptime=$up $*" >> "$f" 2>/dev/null
	return 0
}

bgw_ov_root_fstype() {
	awk '$2=="/" {f=$3} END{print f}' "$BGW_MOUNTS" 2>/dev/null
}

bgw_ov_root_device() {
	awk '$2=="/" {d=$1} END{print d}' "$BGW_MOUNTS" 2>/dev/null
}

# 1 or 2; BGW_SLOT overrides; netboot/unknown root defaults to slot1.
# The old code read /proc/mounts '$2=="/" -> $1' and got "/dev/root" for a
# CFE rootfs (the kernel mounts the cmdline device through that alias), so a
# slot2 boot was silently overlaid onto slot1's upper -- A/B config isolation
# gone (V4 third run, 2026-11-20). A 0-byte rootfs here would also have hit
# the same string compare and defaulted to slot1. Resolve in this order:
# (a) the block device behind the still-raw root mount (preinit: no overlay
# yet), (b) kernel cmdline root= (authoritative), (c) /proc/mounts fallback.
bgw_ov_slot() {
	case "$BGW_SLOT" in
	1|2) echo "$BGW_SLOT"; return 0 ;;
	esac
	local dev name w
	dev=$(awk '$5=="/" && $3 !~ /^0:/ {print $3; exit}' /proc/self/mountinfo 2>/dev/null)
	if [ -n "$dev" ]; then
		name=$(basename "$(readlink -f "/sys/dev/block/$dev" 2>/dev/null)" 2>/dev/null)
		case "$name" in
		mmcblk0p3) echo 1; return 0 ;;
		mmcblk0p7) echo 2; return 0 ;;
		esac
	fi
	dev=""
	for w in $(cat /proc/cmdline 2>/dev/null); do
		case "$w" in
		root=*) dev=$(echo "$w" | cut -d= -f2-) ;;
		esac
	done
	case "$dev" in
	rootfs1|/dev/mmcblk0p3) echo 1; return 0 ;;
	rootfs2|/dev/mmcblk0p7) echo 2; return 0 ;;
	esac
	dev=$(bgw_ov_root_device)
	case "$dev" in
	/dev/mmcblk0p3) echo 1 ;;
	/dev/mmcblk0p7) echo 2 ;;
	*) echo 1 ;;
	esac
}

# Mount p14 rw with health checks. Returns 0 with p14 mounted at $P14MP.
# 生产要求 /dev/mmcblk0p14 是块设备；BGW_OVERLAY_ALLOW_REGULAR=1 仅 selftest
# 用来把普通文件当 p14（挂载由假 mount 命令模拟）。
bgw_ov_mount_p14() {
	if [ ! -b "$BGW_OVERLAY_DEV" ]; then
		if [ "$BGW_OVERLAY_ALLOW_REGULAR" != 1 ] || [ ! -f "$BGW_OVERLAY_DEV" ]; then
			return 1
		fi
	fi
	mkdir -p "$P14MP" 2>/dev/null || return 1
	bgw_ov_mp_mounted "$P14MP" && umount "$P14MP" 2>/dev/null
	mount -t ext4 -o rw,noatime "$BGW_OVERLAY_DEV" "$P14MP" 2>/dev/null || return 1
	if ! ( : > "$P14MP/.bgw-ov-test" 2>/dev/null ); then
		bgw_ov_kmsg "p14 mounted but not writable"
		umount "$P14MP" 2>/dev/null
		return 1
	fi
	rm -f "$P14MP/.bgw-ov-test"
	local free
	free=$(df -k "$P14MP" 2>/dev/null | awk 'NR==2{print $4}')
	if [ -z "$free" ]; then
		bgw_ov_kmsg "p14 mounted but free space unknown"
		umount "$P14MP" 2>/dev/null
		return 1
	fi
	if [ "$free" -lt "$BGW_OVERLAY_MIN_KB" ]; then
		bgw_ov_kmsg "p14 mounted but only $free KB free (< $BGW_OVERLAY_MIN_KB)"
		umount "$P14MP" 2>/dev/null
		return 1
	fi
	return 0
}

# ============================================================================
# 恢复出厂 = 清空整个 /data 分区（p14），2026-12-15 新语义
# ============================================================================
# 触发（与旧实现相同，均由用户态把意图文件落在 p14 上）：
#   .factory-reset-requested  显式请求：/sbin/firstboot（LuCI「执行重置」发
#                             "-r -y"）写入，永远执行。
#   .factory-reset-pending    物理 RESET 长按意图：bgw-resetbtn 在
#                             held_ms >= 10000 ms 时落盘并立即 reboot；不足
#                             阈值（短按）不落盘，或残留文件只丢弃不擦除。
# 执行时机：preinit 挂好 p14 之后、mount overlay 之前；此时 p14 只有 $P14MP
# 一个挂载点。动作：
#   1. 把旧 /data 顶层条目与日志尾记到 /tmp/bgw-reset.log（新 /data 不再有）
#   2. umount $P14MP
#   3. mkfs.ext4 -F 只对 $BGW_OVERLAY_DEV（生产只能 /dev/mmcblk0p14；绝不碰
#      rootfs p3/p7、bootfs p2/p6、mdata p4/p5/p8/p9）。特征集限制为 Linux
#      4.1 可挂载的那组（见 BGW_DATA_FEATURES 注释）。
#   4. 重挂 p14，重建最小目录 /data/system 与 /data/overlay/slot{1,2}/{upper,work}
#   5. 写 /tmp/bgw-reset.log + kmsg + 串口；新 /data 落
#      /data/system/bgw-overlay.log 与 /data/system/bgw-reset-status 摘要
#
# 注意（用户明确要求）：/data 上的一切会随格式化一起消失，包括我们放的
# rdpa*.ko、bootfs/rootfs 备份镜像、日志、配置和用户文件；脚本日志与注释
# 都显式记录这一点，不再像旧实现那样保留 p14 底层。
# 唯一例外：板级射频校准 `nvram-unit{0,1,2}.txt`（每台板子 3×BCM43684 的 PA/天线
# 开关/增益，丢了 WiFi 掉速 15–25% 且无法从别的分区重建）。它们在 umount 前
# 复制到 /tmp 的临时目录、mkfs + 重挂后原样放回 /data（md5 不变）。
#
# 兜底（任何一步失败都不 brick，继续正常开机）：
#   - 目标异常 / 多挂载点 / mkfs 命令缺失 / umount 失败：拒绝格式化，保留旧
#     /data，删掉本次意图文件（避免每次开机重试），state=failed-kept-old。
#   - mkfs 失败：尝试重挂旧 /data；成功 => 保留旧数据正常开机（删意图，
#     state=failed-kept-old）；失败 => 返回 1，bgw_ov_prepare_p14 让上层落
#     tmpfs overlay（state=failed-unmounted）。
#   - mkfs 成功但重挂失败：同上，落 tmpfs overlay（state=failed-unmounted）。
# 幂等：意图文件在成功格式化后随 /data 一起消失；无意图时本函数不动 p14。
bgw_ov_wipe_data() {
	local reason="$1" bs old_uuid new_uuid err="" others="" missing="" rc=0 i
	bs=$(bgw_ov_slot 2>/dev/null)
	[ -n "$bs" ] || bs=1
	old_uuid=$(bgw_ov_uuid "$BGW_OVERLAY_DEV")

	bgw_reset_log "FACTORY RESET start: reason=$reason slot=$bs dev=$BGW_OVERLAY_DEV ctx=$BGW_OV_WIPE_CTX"
	bgw_reset_log "WARNING: 将清空整个 /data 分区(p14)：rdpa*.ko、bootfs/rootfs 备份镜像、日志、配置与用户文件全部丢失（预期行为）"
	bgw_reset_log "pre-wipe: old_uuid=${old_uuid:-unknown}"
	# 旧 /data 顶层清单 + 旧日志尾只留在 /tmp（新 /data 里不会再有）
	{
		echo "--- pre-wipe /data top-level entries (erased with p14) ---"
		ls -A "$P14MP" 2>/dev/null | sed 's/^/  top: /'
		for i in "$P14MP/system/bgw-overlay.log" "$P14MP/system/bgw-resetbtn.log"; do
			if [ -f "$i" ]; then
				echo "--- old tail $i ---"
				tail -n 15 "$i" 2>/dev/null
			fi
		done
	} >> "$BGW_RESET_LOG" 2>/dev/null

	# 旧 p14 审计日志先记一条（mkfs 失败还能保住；成功则随格式化消失）
	bgw_ov_log "data-wipe-start boot_slot=$bs reason=$reason dev=$BGW_OVERLAY_DEV old_uuid=${old_uuid:-unknown} $BGW_OV_WIPE_CTX"
	bgw_ov_kmsg "FACTORY RESET ($reason): erasing /data partition $BGW_OVERLAY_DEV (all /data incl. backups will be lost)"

	# 安全闸门 1：生产只允许 /dev/mmcblk0p14；普通文件必须有测试开关
	if [ "$BGW_OVERLAY_DEV" != "/dev/mmcblk0p14" ]; then
		if [ "$BGW_OVERLAY_ALLOW_REGULAR" != 1 ] || [ ! -f "$BGW_OVERLAY_DEV" ]; then
			err="refusing unexpected target '$BGW_OVERLAY_DEV' (only /dev/mmcblk0p14 allowed)"
			bgw_reset_log "ERROR: $err"
			bgw_ov_kmsg "ERROR: $err"
			bgw_reset_log "fallback: target refused, no wipe; booting normally"
			bgw_reset_status "failed-kept-old" "$reason" "$err"
			return 1
		fi
	fi
	# 安全闸门 2：p14 必须正挂在 $P14MP（ext4），且没有其它挂载点用同一设备
	if ! bgw_ov_mp_mounted "$P14MP" ext4; then
		err="p14 is not mounted as ext4 at $P14MP; refusing to erase"
		bgw_reset_log "ERROR: $err"
		bgw_reset_status "failed-unmounted" "$reason" "$err"
		return 1
	fi
	others=$(awk -v dev="$BGW_OVERLAY_DEV" -v mp="$P14MP" '$1==dev && $2!=mp {printf "%s ", $2}' "$BGW_MOUNTS" 2>/dev/null)
	if [ -n "$others" ]; then
		err="refusing: $BGW_OVERLAY_DEV is also mounted at: $others"
		bgw_reset_log "ERROR: $err"
		bgw_reset_log "fallback: old /data kept; booting normally"
		rm -f "$P14MP/.factory-reset-requested" "$P14MP/.factory-reset-pending" 2>/dev/null
		sync
		bgw_ov_log "data-wipe-failed: $err (old /data kept, request consumed)"
		bgw_reset_status "failed-kept-old" "$reason" "$err"
		return 1
	fi
	# 安全闸门 3：mkfs 工具必须在；否则不必 umount，直接保留旧 /data
	if ! command -v "$BGW_DATA_MKFS" >/dev/null 2>&1; then
		err="mkfs tool '$BGW_DATA_MKFS' not found"
		bgw_reset_log "ERROR: $err"
		bgw_reset_log "fallback: old /data kept; booting normally"
		rm -f "$P14MP/.factory-reset-requested" "$P14MP/.factory-reset-pending" 2>/dev/null
		sync
		bgw_ov_log "data-wipe-failed: $err (old /data kept, request consumed)"
		bgw_reset_status "failed-kept-old" "$reason" "$err"
		return 1
	fi

	# --- 0) 保住板级射频校准（nvram-unit*.txt）---------------------------
	# 只保这一类文件：它们是 dongle 的 per-unit PA/校准参数，丢了 WiFi 掉速
	# 15–25%（2026-12-15 实测 5.8G 574→1012 Mbps），且没有别的来源可重建。
	keep_dir=/tmp/bgw-reset-keep-nvram
	keep_list=""
	rm -rf "$keep_dir" 2>/dev/null
	mkdir -p "$keep_dir" 2>/dev/null
	for i in "$P14MP"/nvram-unit*.txt; do
		[ -f "$i" ] || continue
		cp -p "$i" "$keep_dir/" 2>/dev/null && keep_list="${keep_list}${keep_list:+ }$(basename "$i")"
	done
	[ -n "$keep_list" ] && bgw_reset_log "keep (survive wipe): $keep_list"

	# --- 1) umount -------------------------------------------------------
	sync
	if ! umount "$P14MP" 2>/dev/null; then
		err="umount $P14MP failed (busy?); refusing to mkfs a mounted device"
		bgw_reset_log "ERROR: $err"
		bgw_reset_log "fallback: old /data kept; booting normally"
		rm -f "$P14MP/.factory-reset-requested" "$P14MP/.factory-reset-pending" 2>/dev/null
		sync
		bgw_ov_log "data-wipe-failed: $err (old /data kept, request consumed)"
		bgw_reset_status "failed-kept-old" "$reason" "$err"
		return 1
	fi

	# --- 2) mkfs.ext4 -F（Linux 4.1 可挂载特征集） ------------------------
	bgw_reset_log "mkfs: $BGW_DATA_MKFS -F -t ext4 -b 4096 -L data -O $BGW_DATA_FEATURES -E lazy_itable_init=0,lazy_journal_init=0 $BGW_OVERLAY_DEV"
	rm -f /tmp/bgw-mkfs.err 2>/dev/null
	if "$BGW_DATA_MKFS" -F -t ext4 -b 4096 -L data \
		-O "$BGW_DATA_FEATURES" \
		-E lazy_itable_init=0,lazy_journal_init=0 \
		"$BGW_OVERLAY_DEV" > /tmp/bgw-mkfs.err 2>&1; then
		sync
	else
		rc=$?
		err="mkfs.ext4 failed rc=$rc: $(tail -n 2 /tmp/bgw-mkfs.err 2>/dev/null | tr '\n' ' ')"
		bgw_reset_log "ERROR: $err"
		bgw_reset_log "fallback: trying to remount old /data (data not intentionally erased)"
		if bgw_ov_mount_p14; then
			bgw_reset_log "fallback: old /data remounted; booting with OLD data (reset FAILED)"
			bgw_reset_status "failed-kept-old" "$reason" "$err"
			rm -f "$P14MP/.factory-reset-requested" "$P14MP/.factory-reset-pending" 2>/dev/null
			sync
			bgw_ov_log "data-wipe-failed: $err (old /data kept + remounted, request consumed)"
			bgw_reset_persist_status
			return 1
		fi
		bgw_reset_log "fallback: old /data NOT remountable; continue boot with tmpfs overlay ladder"
		bgw_reset_status "failed-unmounted" "$reason" "$err"
		return 1
	fi

	# --- 3) 重挂新 /data + 最小目录 ---------------------------------------
	if ! bgw_ov_mount_p14; then
		err="mkfs succeeded but fresh /data mount failed"
		bgw_reset_log "ERROR: $err; continue boot with tmpfs overlay ladder"
		bgw_reset_status "failed-unmounted" "$reason" "$err"
		return 1
	fi
	bgw_ov_data_min_dirs
	# 放回板级射频校准（mkfs 前存到 /tmp 的那几份）；顺手 chmod 0644
	restored_nv=""
	if [ -n "$keep_list" ]; then
		for i in "$keep_dir"/*; do
			[ -f "$i" ] || continue
			cp -p "$i" "$P14MP/$(basename "$i")" 2>/dev/null && restored_nv="${restored_nv}${restored_nv:+ }$(basename "$i")"
		done
		chmod 0644 "$P14MP"/nvram-unit*.txt 2>/dev/null
	fi
	[ -n "$restored_nv" ] && bgw_reset_log "kept nvram restored: $restored_nv"
	rm -rf "$keep_dir" 2>/dev/null
	new_uuid=$(bgw_ov_uuid "$BGW_OVERLAY_DEV")
	for i in "$P14MP/system" "$P14MP/overlay/slot1/upper" "$P14MP/overlay/slot1/work" \
	         "$P14MP/overlay/slot2/upper" "$P14MP/overlay/slot2/work"; do
		[ -d "$i" ] || missing="${missing}${i#$P14MP} "
	done
	if [ -n "$missing" ]; then
		err="minimal dirs missing after mkfs:$missing"
		bgw_reset_log "WARN: $err (overlay mount may fall back to tmpfs)"
		bgw_ov_log "data-wipe-warn: $err"
		bgw_reset_status "failed-minimal" "$reason" "$err"
		sync
		return 1
	fi

	# --- 4) 成功：/tmp + kmsg + 串口 + 新 /data 审计 ----------------------
	bgw_ov_kmsg "factory reset done: /data reformatted (minimal dirs recreated); booting factory config"
	bgw_reset_log "factory reset done: reason=$reason dev=$BGW_OVERLAY_DEV old_uuid=${old_uuid:-unknown} new_uuid=${new_uuid:-unknown} dirs=system,overlay/slot{1,2}/{upper,work}"
	bgw_reset_log "note: /data/scratchpad will be re-seeded by S09 bgw-data from /etc/bgw/factory/scratchpad.seed"
	bgw_ov_log "data-wipe-done boot_slot=$bs reason=$reason dev=$BGW_OVERLAY_DEV old_uuid=${old_uuid:-unknown} new_uuid=${new_uuid:-unknown} restored_dirs=system,overlay/slot1/{upper,work},overlay/slot2/{upper,work},nvram-unit*.txt backup_lost=rdpa-ko,bootfs-rootfs-img,logs $BGW_OV_WIPE_CTX"
	bgw_reset_status "ok" "$reason" "old_uuid=${old_uuid:-unknown} new_uuid=${new_uuid:-unknown}"
	sync
	return 0
}

# 处理用户态落在 p14 上的重置意图（在 overlay 挂载之前调用）。
#   - .factory-reset-requested 存在 => 必做
#   - .factory-reset-pending 读 held_ms/threshold_ms，held >= thr 才做，
#     否则只丢弃文件并记日志（短按不擦，保留原有 10 s 阈值语义）
#   - 两者同时存在只格式化一次
# 返回 0 表示流程已处理；是否真的擦除成功看 p14 是否仍可用及状态文件。
bgw_ov_pending_reset() {
	local req="$P14MP/.factory-reset-requested"
	local f="$P14MP/.factory-reset-pending"
	local held="" thr="" reason="" do_reset=0 ctx=""
	if [ -f "$req" ]; then
		do_reset=1
		reason="explicit request"
		ctx="trigger=explicit-request file=$req"
	fi
	if [ -f "$f" ]; then
		held=$(sed -n 's/^held_ms=//p' "$f" 2>/dev/null | tr -dc '0-9')
		thr=$(sed -n 's/^threshold_ms=//p' "$f" 2>/dev/null | tr -dc '0-9')
		[ -n "$held" ] || held=0
		[ -n "$thr" ] || thr=3000
		if [ "$held" -ge "$thr" ]; then
			do_reset=1
			if [ -n "$reason" ]; then
				reason="$reason + button held ${held}ms >= ${thr}ms"
				ctx="$ctx; trigger=pending file=$f held_ms=$held threshold_ms=$thr"
			else
				reason="button held ${held}ms >= ${thr}ms"
				ctx="trigger=pending file=$f held_ms=$held threshold_ms=$thr"
			fi
		else
			bgw_ov_kmsg "pending reset dropped: button held only ${held}ms (< ${thr}ms)"
			bgw_ov_log "pending-dropped file=$f held_ms=$held threshold_ms=$thr (no wipe)"
			bgw_reset_log "pending reset dropped: held_ms=$held < threshold_ms=$thr (no wipe; /data untouched)"
			bgw_reset_status "dropped-short-press" "button held ${held}ms < ${thr}ms" "file=$f"
		fi
	fi
	if [ "$do_reset" = 1 ]; then
		BGW_OV_WIPE_CTX="$ctx"
		# 意图文件保留到真正开始格式化（此刻断电下次仍会重试）；成功格式化
		# 后随 /data 一起消失。
		bgw_ov_wipe_data "$reason"
	fi
	# 兜底：任何提前返回且 p14 仍挂着旧 fs 的路径，补删意图文件，避免每次
	# 开机重复触发；成功格式化后新 p14 上本来就没有这些文件。p14 挂不回来
	# 时（failed-unmounted）这里删不到，保持原样，等 p14 恢复后再试。
	if bgw_ov_mp_mounted "$P14MP" ext4; then
		rm -f "$P14MP/.factory-reset-requested" "$P14MP/.factory-reset-pending" 2>/dev/null
	fi
	sync
	return 0
}

# 挂 p14 -> 处理待办重置 -> 确认 p14 仍可用。返回 0 表示 $P14MP 上是 ext4。
# 重置失败且旧 p14 也挂不回来时返回 1，让调用方直接走 tmpfs overlay，
# 避免把 /tmp 下的普通目录误当成 p14 的 upper。
bgw_ov_prepare_p14() {
	bgw_ov_mount_p14 || return 1
	bgw_ov_pending_reset
	if bgw_ov_mp_mounted "$P14MP" ext4; then
		return 0
	fi
	bgw_ov_kmsg "p14 not available after reset attempt; falling back to tmpfs overlay"
	umount "$P14MP" 2>/dev/null
	return 1
}

# Mount overlay at $1 (lowerdir=/). Try module name "overlay", then "overlayfs".
# A dirty work dir from an unclean prior mount is repaired by wiping ONLY the
# work dir (never upper -- that is user data) and retrying once.
#
# SOURCE NAME = "overlayfs:/overlay", on purpose (v13, m11927): LuCI decides
# whether to show the "Perform reset" button in System -> Backup / Flash
# Firmware with
#   has_rootfs_data = /proc/mtd matches "rootfs_data"
#                  || /proc/mounts matches "overlayfs:/overlay / "
# (see /www/luci-static/resources/view/system/flash.js).  This box has no mtd
# and no rootfs_data volume, so the mount line is the only signal -- with our
# old private name (overlayfs:bgw-ov) the reset button simply never rendered.
# Using the stock fstools name also makes the overlay indistinguishable from a
# stock OpenWrt one for other consumers.
bgw_ov_mount_overlay() {
	local mp="$1" upper="$2" work="$3"
	mkdir -p "$mp" "$upper" "$work" 2>/dev/null
	if mount -o noatime,lowerdir=/,upperdir=$upper,workdir=$work -t overlay overlayfs:/overlay "$mp" 2>/dev/null; then return 0; fi
	if mount -o noatime,lowerdir=/,upperdir=$upper,workdir=$work -t overlayfs overlayfs:/overlay "$mp" 2>/dev/null; then return 0; fi
	bgw_ov_kmsg "overlay mount failed; wiping work dir and retrying once"
	rm -rf "$work" 2>/dev/null
	mkdir -p "$work" 2>/dev/null
	if mount -o noatime,lowerdir=/,upperdir=$upper,workdir=$work -t overlay overlayfs:/overlay "$mp" 2>/dev/null; then return 0; fi
	return 1
}

# Stock OpenWrt pivot (lib/functions/preinit.sh) with /proc recovery.
bgw_ov_pivot() {
	# put_old ($1$2, i.e. /mnt/rom) must exist as a directory under new_root.
	# We deliberately do NOT ship /rom in the squashfs: a static /rom dir in
	# the image is indistinguishable from the post-pivot mount point and once
	# short-circuited this whole preinit path on real hardware (2026-11-20).
	# $1 is the overlay mount (writable), so mkdir lands in the slot upper.
	mkdir -p "$1$2" 2>/dev/null
	mkdir -p "$1/proc" "$1/dev" "$1/tmp" "$1/sys" 2>/dev/null
	/bin/mount -o noatime,move /proc "$1/proc" 2>/dev/null || return 1
	if pivot_root "$1" "$1$2"; then
		/bin/mount -o move "$2/dev" /dev 2>/dev/null
		/bin/mount -o move "$2/tmp" /tmp 2>/dev/null
		/bin/mount -o move "$2/sys" /sys 2>/dev/null
		return 0
	fi
	/bin/umount "$1/proc" 2>/dev/null
	/bin/mount -t proc proc /proc 2>/dev/null
	return 1
}

bgw_ov_overlay_start() {
	local mode="" slot
	slot=$(bgw_ov_slot)
	# make sure /tmp is tmpfs (01_bgw_tmp normally did this)
	grep -q " /tmp " "$BGW_MOUNTS" 2>/dev/null || mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs /tmp 2>/dev/null
	# ladder rung 1: p14, per-slot upper. prepare_p14 内处理待办重置
	# （可能是整分区格式化）；失败/旧 p14 挂不回来时返回 1，直接落 rung 2。
	if bgw_ov_prepare_p14; then
		if bgw_ov_mount_overlay /mnt "$P14MP/overlay/slot$slot/upper" "$P14MP/overlay/slot$slot/work"; then
			mode=p14
		else
			bgw_ov_kmsg "p14 OK but overlay mount failed; falling back to tmpfs"
			umount "$P14MP" 2>/dev/null
		fi
	fi
	# ladder rung 2: tmpfs upper/work
	if [ -z "$mode" ]; then
		mkdir -p /tmp/.bgw-ov/upper /tmp/.bgw-ov/work 2>/dev/null
		if bgw_ov_mount_overlay /mnt /tmp/.bgw-ov/upper /tmp/.bgw-ov/work; then
			mode=tmpfs
			bgw_ov_kmsg "DEGRADED: volatile tmpfs overlay (p14 unusable), configs lost on reboot"
		fi
	fi
	# ladder rung 3: no overlay at all -> stay read-only
	if [ -z "$mode" ]; then
		bgw_ov_kmsg "FATAL: no overlay possible; staying on read-only root"
		echo ro-root > /tmp/.bgw-overlay-mode 2>/dev/null
		return 1
	fi
	if bgw_ov_pivot /mnt /rom; then
		cd /
		echo "$mode" > /tmp/.bgw-overlay-mode 2>/dev/null
		if [ "$mode" = p14 ]; then
			# publish p14 at /data too (bgw-data-ensure S09, bgw-commit state);
			# bind of the existing mount, not a second mount of the device
			mkdir -p /data 2>/dev/null
			mount -o bind "$P14MP" /data 2>/dev/null || \
				bgw_ov_kmsg "WARN: bind $P14MP -> /data failed; /data consumers use their own mount"
			bgw_ov_kmsg "overlay: slot$slot lower=/rom upper=p14:/overlay/slot$slot/upper (persistent); p14 backing at /tmp/.bgw-p14 (bind-mounted at /data too)"
		else
			bgw_ov_kmsg "overlay: slot$slot lower=/rom upper=tmpfs (volatile)"
		fi
		return 0
	fi
	bgw_ov_kmsg "FATAL: pivot_root failed; staying on read-only root"
	echo ro-root > /tmp/.bgw-overlay-mode 2>/dev/null
	return 1
}

bgw_ov_start() {
	# Already pivoted? /rom is a MOUNT POINT only after pivot_root (it is the
	# old root moved aside). Testing "[ -d /rom ]" was the v12 first-release
	# bug: the base rootfs tarball already ships an empty /rom, so the guard
	# fired before doing anything (real device 2026-11-20: p14 never mounted,
	# no /tmp/.bgw-overlay-mode, root stayed ro -> board.json/dropbear failed).
	grep -q " /rom " "$BGW_MOUNTS" 2>/dev/null && return 0
	local fstype
	fstype=$(bgw_ov_root_fstype)
	case "$fstype" in
	ext4)
		if mount -o remount,rw / 2>/dev/null; then
			bgw_ov_kmsg "root is ext4 (v11-style); remounted rw, no overlay"
			echo ext4-rw > /tmp/.bgw-overlay-mode 2>/dev/null
			return 0
		fi
		bgw_ov_kmsg "root is ext4 but remount rw failed; trying overlay path"
		bgw_ov_overlay_start
		return $?
		;;
	squashfs)
		bgw_ov_overlay_start
		return $?
		;;
	*)
		bgw_ov_kmsg "root fstype '$fstype' (neither ext4 nor squashfs); trying overlay path"
		bgw_ov_overlay_start
		return $?
		;;
	esac
}

if [ "${BGW_OVERLAY_NO_MAIN:-0}" = 1 ]; then
	: # selftest：只加载函数，不执行 start
else
	case "${1:-}" in
	start) bgw_ov_start ;;
	*) echo "usage: bgw-overlay.sh start" >&2; exit 2 ;;
	esac
fi