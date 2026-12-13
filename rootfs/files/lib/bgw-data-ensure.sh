#!/bin/sh
# bgw-data-ensure.sh - shared /data readiness for BGW320-505 eMMC install.
# Sourced by /etc/init.d/bgw-data (S09), bgw-modules (S11), bgw-wifi (S15).
#
# WHY (task-50 root cause): vendor rdpa_mw requires a WRITABLE /data/scratchpad
# at insmod time. Without it: rdpa_mw fails to init -> bcmbrfp/rdpa_cmd report
# "Unknown symbol rdpa_mw_*" -> bcm_enet_init fails -> bcm_enet cleanup path
# NULL-derefs (kthread_stop <- dynamic_meters_uninit) -> BTRM reset.
#
# v11 (task-71, user m09066: "data里怎么能放运行必须的文件 ... 恢复出厂设置不是要直接变砖"):
# /data is no longer a boot REQUIREMENT. The two per-unit files that used to
# live only on p14 now also ship inside the image as factory seeds:
#   /etc/bgw/factory/scratchpad.seed       8192B  vendor roadrunner/gpon cfg
#   /etc/bgw/factory/kernel_nvram.setting 20799B  per-instance nvram
# so a wiped / reformatted / unreadable p14 cannot brick the unit: the module
# chain runs on a tmpfs /data seeded from the image. A factory reset now costs
# log persistence and A/B liveness bookkeeping, never bootability.
#
# Strategy (idempotent):
#   0. /data already mounted rw + writable  -> use it.
#   1. rw mount p14 (journal replay allowed) + writable -> use it.
#   2. Fallback (broken/absent p14): ro,noload peek p14 at /mnt/data, copy
#      scratchpad out, umount, mount tmpfs on /data.
#   3. ALWAYS (all three cases): ensure /data/scratchpad exists, seeding it from
#      (live p14 copy) -> (image factory seed). This is the v11 gap fix: a p14
#      that mounts fine but lost/never had scratchpad used to leave rdpa_mw dead.
#   4. ALWAYS: ensure /data/system exists for the bgw-* logs.
# Result: 0 = /data usable, 1 = FAILED (no ext4 and no tmpfs).
# Side effects: mounts/unmounts only /data, /mnt/data; never blocks callers.
# Test hooks (never set by the boot scripts): BGW_DATA_DEV, BGW_DATA_DIR,
# BGW_DATA_SEED_DIR. BGW_DATA_DIR lets the whole fallback logic be exercised in
# a throwaway directory on a live unit without unmounting the real /data.

BGW_DATA_DEV="${BGW_DATA_DEV:-/dev/mmcblk0p14}"
BGW_DATA_DIR="${BGW_DATA_DIR:-/data}"
BGW_DATA_SEED_DIR="${BGW_DATA_SEED_DIR:-/etc/bgw/factory}"
BGW_DATA_MP="${BGW_DATA_STAGE:-/mnt/data}"

bgw_data_state() {
	# ext4 rw | tmpfs | none   (single-line /proc/mounts entry or "none")
	grep " $BGW_DATA_DIR " /proc/mounts 2>/dev/null | head -1 || true
}

bgw_data_mounted() {
	grep -q " $BGW_DATA_DIR " /proc/mounts 2>/dev/null
}

bgw_data_writable() {
	mkdir -p "$BGW_DATA_DIR" 2>/dev/null
	mkdir "$BGW_DATA_DIR/.bgww" 2>/dev/null || return 1
	rmdir "$BGW_DATA_DIR/.bgww" 2>/dev/null
	return 0
}

bgw_seed_scratchpad() {
	# idempotent: only ever CREATES a missing /data/scratchpad, never clobbers
	[ -f "$BGW_DATA_DIR/scratchpad" ] && return 0
	src=""
	# a) copy taken from a ro peek at p14 earlier in this call
	[ -s /tmp/sp.seed ] && src=/tmp/sp.seed
	# b) live p14 peek (cheap, exact, only when we have not looked yet)
	if [ -z "$src" ] && [ -b "$BGW_DATA_DEV" ]; then
		mkdir -p "$BGW_DATA_MP" 2>/dev/null
		if mount -t ext4 -o ro,noload "$BGW_DATA_DEV" "$BGW_DATA_MP" 2>/dev/null; then
			[ -s "$BGW_DATA_MP/scratchpad" ] && src="$BGW_DATA_MP/scratchpad"
			if [ -z "$src" ]; then
				umount "$BGW_DATA_MP" 2>/dev/null
			fi
		fi
	fi
	# c) image factory seed (v11: the copy that makes /data optional)
	if [ -z "$src" ] && [ -s "$BGW_DATA_SEED_DIR/scratchpad.seed" ]; then
		src="$BGW_DATA_SEED_DIR/scratchpad.seed"
	fi
	if [ -z "$src" ]; then
		echo "BGW-DATA: WARN no scratchpad seed anywhere (rdpa_mw will fail)" > /dev/kmsg 2>/dev/null
		grep -q " $BGW_DATA_MP " /proc/mounts 2>/dev/null && umount "$BGW_DATA_MP" 2>/dev/null
		return 1
	fi
	if cp "$src" "$BGW_DATA_DIR/scratchpad" 2>/dev/null; then
		sync 2>/dev/null
		echo "BGW-DATA: seeded /data/scratchpad from $src" > /dev/kmsg 2>/dev/null
	fi
	grep -q " $BGW_DATA_MP " /proc/mounts 2>/dev/null && umount "$BGW_DATA_MP" 2>/dev/null
	[ -s "$BGW_DATA_DIR/scratchpad" ] && return 0
	return 1
}

bgw_data_finish() {
	mkdir -p "$BGW_DATA_DIR/system" 2>/dev/null
	bgw_seed_scratchpad
	return 0
}

bgw_logdir() {
	# echo a writable log directory: /data/system when available, else /tmp
	if bgw_data_writable 2>/dev/null; then
		if [ -d "$BGW_DATA_DIR/system" ] || mkdir -p "$BGW_DATA_DIR/system" 2>/dev/null; then
			echo "$BGW_DATA_DIR/system"
			return 0
		fi
	fi
	echo /tmp
	return 0
}

bgw_data_ensure() {
	mkdir -p "$BGW_DATA_DIR" 2>/dev/null
	# 0) already good? (bgw-data at S09 normally leaves it this way)
	if bgw_data_mounted && bgw_data_writable; then
		bgw_data_finish
		return 0
	fi
	if bgw_data_mounted; then
		umount "$BGW_DATA_DIR" 2>/dev/null
	fi
	# 1) rw mount of p14 (ext4, journal replay allowed)
	if mount -t ext4 "$BGW_DATA_DEV" "$BGW_DATA_DIR" 2>/dev/null && bgw_data_writable; then
		bgw_data_finish
		return 0
	fi
	# 2) p14 unusable -> tmpfs /data, seeded from a ro peek or the image
	rm -f /tmp/sp.seed 2>/dev/null
	mkdir -p "$BGW_DATA_MP" 2>/dev/null
	if mount -t ext4 -o ro,noload "$BGW_DATA_DEV" "$BGW_DATA_MP" 2>/dev/null; then
		[ -f "$BGW_DATA_MP/scratchpad" ] && cp "$BGW_DATA_MP/scratchpad" /tmp/sp.seed 2>/dev/null
		umount "$BGW_DATA_MP" 2>/dev/null
	fi
	bgw_data_mounted && umount "$BGW_DATA_DIR" 2>/dev/null
	mkdir -p "$BGW_DATA_DIR" 2>/dev/null
	if ! mount -t tmpfs -o size=64m tmpfs "$BGW_DATA_DIR" 2>/dev/null; then
		return 1
	fi
	bgw_data_finish
	echo "BGW-DATA: /data is volatile tmpfs (p14 unusable) -- logs not persistent" > /dev/kmsg 2>/dev/null
	return 0
}
