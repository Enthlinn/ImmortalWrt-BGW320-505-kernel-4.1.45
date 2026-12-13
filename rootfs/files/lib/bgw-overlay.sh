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

BGW_OVERLAY_DEV=/dev/mmcblk0p14
P14MP=/tmp/.bgw-p14
BGW_OVERLAY_MIN_KB=16384
# Context carried into bgw_ov_wipe_overlays() for the audit log (v18).  Set by
# bgw_ov_pending_reset() right before each call.
BGW_OV_WIPE_CTX="trigger=unknown"

bgw_ov_kmsg() {
	echo "bgw-overlay: $1" > /dev/kmsg 2>/dev/null
	echo "bgw-overlay: $1" > /dev/console 2>/dev/null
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
	# no explicit sync: bgw_ov_wipe_overlays syncs right after the wipe.
	echo "$ts uptime=$up $*" >> "$f" 2>/dev/null
	return 0
}

bgw_ov_root_fstype() {
	awk '$2=="/" {f=$3} END{print f}' /proc/mounts 2>/dev/null
}

bgw_ov_root_device() {
	awk '$2=="/" {d=$1} END{print d}' /proc/mounts 2>/dev/null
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
bgw_ov_mount_p14() {
	[ -b "$BGW_OVERLAY_DEV" ] || return 1
	mkdir -p "$P14MP" 2>/dev/null || return 1
	grep -q " $P14MP " /proc/mounts 2>/dev/null && umount "$P14MP" 2>/dev/null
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

# Factory reset, honored in preinit (v13, m11228 + m11927).
#
# Two independent triggers, both parked as small files on p14 by user space:
#   .factory-reset-requested  explicit request: /sbin/firstboot (LuCI's
#                             "Perform reset" button sends "-r -y"). Always
#                             honored.
#   .factory-reset-pending    button intent from bgw-resetd. The 4.1.51 button
#                             driver cold-resets the box 1-11 s after ANY press
#                             (dhd PCIe BAR bus abort, work/release/RESET-BUTTON.md),
#                             so the daemon refreshes held_ms every 500 ms; the
#                             reset is honored only if it reached the threshold.
# Called with p14 mounted, before the overlay is mounted, so the wipe is atomic
# with respect to boot: the new boot simply finds empty uppers. Wiping a LIVE
# overlay (what v12's firstboot did) leaves the running system half-configured.
# The backing ext4 (scratchpad, system/, everything CFE reads) is preserved.
bgw_ov_wipe_overlays() {
	local d n s rc bs
	bs=$(bgw_ov_slot)
	bgw_ov_kmsg "FACTORY RESET ($1): wiping upper/work of slot1 and slot2"
	bgw_ov_log "wipe-start boot_slot=$bs reason=$1 $BGW_OV_WIPE_CTX"
	for d in "$P14MP/overlay/slot1" "$P14MP/overlay/slot2"; do
		[ -d "$d" ] || continue
		# Do NOT use "find ... -delete": busybox find (v1.37.0 on this image)
		# has no -delete action -- it fails with "find: unrecognized: -delete"
		# and, with stderr discarded, the wipe silently became a no-op while
		# still logging "factory reset done" (m12056 regression, caught on
		# hardware).  Nothing is mounted on these dirs yet in preinit, so a
		# plain rm -rf is both correct and atomic w.r.t. boot.
		rm -rf "$d/upper" "$d/work"
		mkdir -p "$d/upper" "$d/work"
		# Count each directory separately: "ls -A a b" would emit the
		# directory headers as lines and make an empty tree look non-empty
		# (m12056 follow-up: the first version of this check false-alarmed).
		n=$(ls -A "$d/upper" 2>/dev/null | wc -l)
		n=$((n + $(ls -A "$d/work" 2>/dev/null | wc -l)))
		if [ "$n" -ne 0 ]; then
			bgw_ov_kmsg "WARNING: wipe of $d left $n residual entry(s)"
		fi
		# v18 audit line: slot identity, trigger file, rc (0 = clean wipe).
		# Placed AFTER the residual check so it can never mask it.
		s=${d##*/slot}
		rc=0
		[ "$n" -eq 0 ] || rc=1
		bgw_ov_log "wipe slot=$s boot_slot=$bs rc=$rc residual=$n $BGW_OV_WIPE_CTX"
	done
	rm -f "$P14MP/sysupgrade.tar" 2>/dev/null
	sync
	bgw_ov_kmsg "factory reset done in preinit; booting factory config"
	bgw_ov_log "wipe-done boot_slot=$bs $BGW_OV_WIPE_CTX"
}

bgw_ov_pending_reset() {
	local req="$P14MP/.factory-reset-requested"
	local f="$P14MP/.factory-reset-pending" held thr
	if [ -f "$req" ]; then
		BGW_OV_WIPE_CTX="trigger=explicit-request file=$req"
		bgw_ov_wipe_overlays "explicit request"
		rm -f "$req" 2>/dev/null
		sync
	fi
	[ -f "$f" ] || return 0
	held=$(sed -n 's/^held_ms=//p' "$f" 2>/dev/null | tr -dc '0-9')
	thr=$(sed -n 's/^threshold_ms=//p' "$f" 2>/dev/null | tr -dc '0-9')
	[ -n "$held" ] || held=0
	[ -n "$thr" ] || thr=3000
	if [ "$held" -ge "$thr" ]; then
		BGW_OV_WIPE_CTX="trigger=pending file=$f held_ms=$held threshold_ms=$thr"
		bgw_ov_wipe_overlays "button held ${held}ms >= ${thr}ms"
	else
		bgw_ov_kmsg "pending reset dropped: button held only ${held}ms (< ${thr}ms)"
		bgw_ov_log "pending-dropped file=$f held_ms=$held threshold_ms=$thr (no wipe)"
	fi
	rm -f "$f" 2>/dev/null
	sync
	return 0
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
	grep -q " /tmp " /proc/mounts 2>/dev/null || mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs /tmp 2>/dev/null
	# ladder rung 1: p14, per-slot upper
	if bgw_ov_mount_p14; then
		bgw_ov_pending_reset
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
	grep -q " /rom " /proc/mounts 2>/dev/null && return 0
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

case "$1" in
start) bgw_ov_start ;;
*) echo "usage: bgw-overlay.sh start" >&2; exit 2 ;;
esac