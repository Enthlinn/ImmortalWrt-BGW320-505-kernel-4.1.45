#!/usr/bin/env bash
# build-image.sh -- assemble the BGW320-505 ImmortalWrt rootfs image.
#
# Inputs (all repo-relative):
#   cache/<base>.tar.gz            upstream ImmortalWrt 25.12.2 armsr/armv8 rootfs
#                                  (scripts/fetch-base.sh; or --base FILE)
#   files/                         our device overlay (config, init scripts, LuCI, ...)
#   prebuilt/modules/4.1.45-extra.tar.gz   self-built / vendor 4.1.45 modules
#   scripts/deletions.txt          base paths removed from the device image
#   scripts/modes.txt              non-0644/0755 modes (git cannot store them)
#
# Output:
#   out/install-rootfs-owrt2512-v22.6.img   squashfs (xz, 128K blocks) padded
#                                           to exactly 201,326,592 bytes
#   out/BUILD-INFO.txt                      tool versions + hashes for the run
#
# Reproducibility profiles:
#   auto (default)       exact when .repro/overlay or local/repro-overlay
#                        exists (local reproduction), else sanitized (CI).
#   sanitized            builds from the public tree.  Personal identifiers in
#                        the overlay were redacted and build-machine identifiers
#                        in prebuilt/ were scrubbed to equal length, so the md5
#                        intentionally differs from the historical v22.6 image;
#                        content equivalence is checked by scripts/verify.sh
#                        against manifests/v22.6-sanitized.tree.md5.
#   exact                additionally overlays a directory of the original
#                        (un-redacted) files supplied by the operator via
#                        --repro-overlay.  Because prebuilt/ is now the scrubbed
#                        set, the result is EXPECTED_MD5 below, not the
#                        historical 5bec532b...; the latter is only reproducible
#                        with the un-scrubbed prebuilt binaries.  The overlay
#                        directory is never part of the repo.
#
# Usage:
#   scripts/build-image.sh [--base FILE] [--out-dir DIR] [--profile PROFILE]
#                          [--repro-overlay DIR] [--determinism]
#
# Environment:
#   BGW_BASE_TARBALL   base rootfs tarball (same as --base)
#   BGW_BASE_SHA256    expected sha256 of that tarball; default is the official
#                      upstream 25.12.2 base.  Set this when building from a
#                      self-compiled base (see work/rootfs-plan/).
#   BGW_OUT_DIR        output directory (default: repo/out)
#   BGW_PROFILE        auto|exact|sanitized
#   BGW_REPRO_OVERLAY  overlay directory for the exact profile
#   BGW_DETERMINISM    1 to verify byte-for-byte determinism
set -euo pipefail
umask 022

ROOT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BASE_NAME="immortalwrt-25.12.2-armsr-armv8-rootfs.tar.gz"
BASE_SHA256="${BGW_BASE_SHA256:-406f7fd685eb33440afa4cbab1bc87a715cad7e4639569e8d31b25333f5c8b36}"
IMAGE_NAME="install-rootfs-owrt2512-v22.6.img"
IMAGE_SIZE=201326592
# md5 with the equal-length-scrubbed prebuilt/ set + exact (.repro) overlay
EXPECTED_MD5="a791cd6354abaa3cfd8b00d90a4001cc"
# md5 with the equal-length-scrubbed prebuilt/ set + public (sanitized) overlay
EXPECTED_SANITIZED_MD5="6eefcf76ff2df960e026a94d94c18054"
# historical v22.6 release image, only reproducible with the un-scrubbed prebuilt
HISTORICAL_MD5="5bec532b0a37ee436a7e966fb73b91d0"

BASE_TARBALL="${BGW_BASE_TARBALL:-${ROOT_DIR}/cache/${BASE_NAME}}"
OUT_DIR="${BGW_OUT_DIR:-${ROOT_DIR}/out}"
PROFILE="${BGW_PROFILE:-auto}"
REPRO_OVERLAY="${BGW_REPRO_OVERLAY:-}"
DETERMINISM="${BGW_DETERMINISM:-0}"

while [ $# -gt 0 ]; do
	case "$1" in
		--base)           BASE_TARBALL="$2"; shift 2 ;;
		--out-dir)        OUT_DIR="$2"; shift 2 ;;
		--profile)        PROFILE="$2"; shift 2 ;;
		--repro-overlay)  REPRO_OVERLAY="$2"; shift 2 ;;
		--determinism)    DETERMINISM=1; shift ;;
		-h|--help)        sed -n '2,52p' "$0"; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

# auto: use the exact profile when an operator-provided redaction overlay is
# present (local reproduction of the historical image), otherwise build the
# public sanitized tree (this is what CI does).
if [ "$PROFILE" = auto ]; then
	if [ -n "$REPRO_OVERLAY" ]; then
		PROFILE=exact
	elif [ -d "${ROOT_DIR}/.repro/overlay" ]; then
		REPRO_OVERLAY="${ROOT_DIR}/.repro/overlay"; PROFILE=exact
	elif [ -d "${ROOT_DIR}/local/repro-overlay" ]; then
		REPRO_OVERLAY="${ROOT_DIR}/local/repro-overlay"; PROFILE=exact
	else
		PROFILE=sanitized
	fi
fi
case "$PROFILE" in
	sanitized|exact) ;;
	*) echo "FATAL: --profile must be auto, sanitized or exact" >&2; exit 2 ;;
esac
if [ "$PROFILE" = exact ] && [ -z "$REPRO_OVERLAY" ]; then
	echo "FATAL: --profile exact also needs --repro-overlay DIR (original files)" >&2
	exit 2
fi

for tool in tar gzip md5sum sha256sum mksquashfs truncate; do
	command -v "$tool" >/dev/null 2>&1 || { echo "FATAL: missing tool: $tool" >&2; exit 1; }
done

[ -f "$BASE_TARBALL" ] || {
	echo "FATAL: base rootfs not found: $BASE_TARBALL" >&2
	echo "       run scripts/fetch-base.sh first (or pass --base FILE)" >&2
	exit 1
}
got=$(sha256sum "$BASE_TARBALL" | cut -d' ' -f1)
[ "$got" = "$BASE_SHA256" ] || {
	echo "FATAL: base rootfs sha256 mismatch" >&2
	echo "       got      $got" >&2
	echo "       expected $BASE_SHA256" >&2
	exit 1
}

mkdir -p "$OUT_DIR"
WORK="${OUT_DIR}/.rootfs"
IMG="${OUT_DIR}/${IMAGE_NAME}"

echo "== 1/7 unpack base rootfs ($(stat -c%s "$BASE_TARBALL") bytes)"
rm -rf "$WORK" "$IMG"
mkdir -p "$WORK"
chmod 0755 "$WORK"
tar -xzf "$BASE_TARBALL" -C "$WORK"

echo "== 2/7 remove base paths the device does not keep"
while IFS= read -r p; do
	case "$p" in ''|'#'*) continue ;; esac
	case "$p" in /*|*..*) echo "FATAL: unsafe deletion path: $p" >&2; exit 1 ;; esac
	rm -rf -- "${WORK:?}/$p"
done < "${ROOT_DIR}/scripts/deletions.txt"

echo "== 3/7 overlay device files"
cp -a "${ROOT_DIR}/files/." "$WORK/"

echo "== 4/7 install prebuilt kernel modules"
for t in "${ROOT_DIR}/prebuilt/modules/4.1.45-extra.tar.gz"; do
	[ -f "$t" ] || { echo "FATAL: missing $t" >&2; exit 1; }
	tar -xzf "$t" -C "$WORK"
done

if [ "$PROFILE" = exact ]; then
	echo "== 4b/7 exact profile: restore operator-supplied original files"
	[ -d "$REPRO_OVERLAY" ] || { echo "FATAL: --repro-overlay is not a directory" >&2; exit 1; }
	cp -a "${REPRO_OVERLAY}/." "$WORK/"
fi

echo "== 4c/7 apply repository modes (git stores only 0644/0755 and no dir bits)"
while IFS= read -r line; do
	case "$line" in ''|'#'*) continue ;; esac
	set -- $line
	rel="$1"; mode="$2"
	[ -e "$WORK/$rel" ] || { echo "FATAL: mode manifest path missing: $rel" >&2; exit 1; }
	chmod "$mode" "$WORK/$rel"
done < "${ROOT_DIR}/scripts/modes.txt"
# cp -a of "files/." also applies the source directory's mode to the image
# root; the squashfs root must stay 0755.
chmod 0755 "$WORK"

# The original pipeline pins a few module hashes; keep that gate here too so a
# swapped/wrong prebuilt tarball cannot silently produce a different image.
check_md5() {
	[ -f "$WORK/$1" ] || { echo "FATAL: expected file missing: $1" >&2; exit 1; }
	local g
	g=$(md5sum "$WORK/$1" | cut -c1-32)
	[ "$g" = "$2" ] || { echo "FATAL: $1 md5 $g != $2" >&2; exit 1; }
}
check_md5 "lib/modules/4.1.45/extra/bcm_enet.ko"  57ad641ba829b384957f16b75ecf3567
check_md5 "lib/modules/4.1.45/extra/pktflow.ko"   6bdd77ebff2caf6b60c75ca02437cc83
# rdpa.ko: prebuilt/patches/mk-rdpa-noprint.py turns bgw_txh_summary() into a
# plain "ret" so the per-2s "bgw-txh:" summary stops flooding the console and
# /dev/kmsg (the data path is untouched).  The rebuilt rdpa from the source tree
# breaks eth4 TX, so the fix is a 4-byte patch on the shipped binary.
# Override with BGW_EXPECT_RDPA_MD5 to build the unpatched variant.
check_md5 "lib/modules/4.1.45/extra/rdpa.ko"      "${BGW_EXPECT_RDPA_MD5:-5ad0f0f32095e20b327449c584a95ee9}"
# dhd17.ko is the v22.2 board build in the sanitized tree; the historical
# (exact) image carries the same bytes, so this pin holds in both profiles.
check_md5 "lib/modules/4.1.45/extra/dhd17.ko"     a8b59d2dcc9f7b71bb824bd9fe50ba03

echo "== 5/7 normalize mtimes (epoch 0)"
find "$WORK" -exec touch -h -d @0 {} +

echo "== 6/7 mksquashfs (xz, 128K, all-root, no xattrs, mkfs-time 0)"
MSQ_VER=$(mksquashfs -version 2>&1 | head -1)
SQUASH_ARGS=(-comp xz -b 128K -noappend -all-root -no-xattrs -mkfs-time 0
             -quiet -no-progress -no-recovery)
mksquashfs "$WORK" "$IMG" "${SQUASH_ARGS[@]}"
if [ "$DETERMINISM" = 1 ]; then
	mksquashfs "$WORK" "${IMG}.det" "${SQUASH_ARGS[@]}"
	cmp -s "$IMG" "${IMG}.det" || { echo "FATAL: squashfs build is not deterministic" >&2; exit 1; }
	rm -f "${IMG}.det"
	echo "   determinism: OK (two runs byte-identical)"
fi
SQRAW=$(stat -c%s "$IMG")

echo "== 7/7 pad to full p7/p3 slot size"
truncate -s "$IMAGE_SIZE" "$IMG"
[ "$(stat -c%s "$IMG")" = "$IMAGE_SIZE" ] || { echo "FATAL: image size mismatch" >&2; exit 1; }

IMD5=$(md5sum "$IMG" | cut -c1-32)
ISHA=$(sha256sum "$IMG" | cut -d' ' -f1)

echo
echo "   image      $IMG"
echo "   size       $IMAGE_SIZE (squashfs data: $SQRAW)"
echo "   md5        $IMD5"
echo "   sha256     $ISHA"
echo "   mksquashfs $MSQ_VER"
echo "   profile    $PROFILE"

{
	echo "image=$IMAGE_NAME"
	echo "size=$IMAGE_SIZE"
	echo "squashfs_bytes=$SQRAW"
	echo "md5=$IMD5"
	echo "sha256=$ISHA"
	echo "profile=$PROFILE"
	echo "mksquashfs=$MSQ_VER"
	echo "base_tarball=$BASE_NAME"
	echo "base_sha256=$BASE_SHA256"
	echo "built_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
} > "${OUT_DIR}/BUILD-INFO.txt"

if [ "$PROFILE" = exact ] && [ -n "${BGW_EXPECT_MD5+set}" ]; then
	# New base (e.g. self-compiled rootfs): the reference md5s in this file
	# describe the official 25.12.2 base.  Set BGW_EXPECT_MD5=<md5> (or to the
	# empty string to just skip this gate) when building from another base.
	if [ -n "${BGW_EXPECT_MD5}" ] && [ "$IMD5" != "${BGW_EXPECT_MD5}" ]; then
		echo "FATAL: md5 $IMD5 != BGW_EXPECT_MD5=$BGW_EXPECT_MD5" >&2
		exit 1
	fi
	echo "   md5 gate: BGW_EXPECT_MD5=${BGW_EXPECT_MD5:-<skipped>}"
elif [ "$PROFILE" = exact ]; then
	if [ "$IMD5" = "$EXPECTED_MD5" ]; then
		echo "   EXACT MATCH: md5 identical to the reference scrubbed-prebuilt build"
	elif [ "$IMD5" = "$HISTORICAL_MD5" ]; then
		echo "   EXACT MATCH: historical v22.6 md5 (un-scrubbed prebuilt binaries)"
	else
		echo "FATAL: exact profile md5 $IMD5 != $EXPECTED_MD5" >&2
		echo "       usually a different squashfs-tools version; see BUILD-PLAN.md" >&2
		exit 1
	fi
fi
if [ "$PROFILE" = sanitized ] && [ "$IMD5" != "$EXPECTED_SANITIZED_MD5" ]; then
	echo "   NOTE: sanitized md5 $IMD5 != reference $EXPECTED_SANITIZED_MD5" >&2
	echo "         tree identity is still checked by scripts/verify.sh" >&2
fi
