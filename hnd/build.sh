#!/bin/bash
# stage-aware build wrapper with per-round logging and artifact capture.
#
#   ./build.sh <stage-label> [make-args...]
#
# <stage-label> is only the log/artifact name; pass the actual stage through
# make, e.g.:
#   ./build.sh stageA-final                          # log logs/stageA-final.log
#   ./build.sh stageB-final DHD_STAGE=B              # logs/stageB-final.log
#   ./build.sh stageC-final DHD_STAGE=C              # logs/stageC-final.log
#   ./build.sh stageBC-final DHD_STAGE=BC            # logs/stageBC-final.log
#
# On success the built dhd.ko is copied to ../hnd17-port-artifacts/dhd-<stage>.ko
# (kbuild's `clean` recurses inside M=, so artifacts must live outside this dir).
set -u
cd "$(dirname "$0")"
STAGE="${1:-stageA}"; shift || true
export LD_LIBRARY_PATH=/home/enthlinn/bgw-cfe/work/toolchains/hostlibs/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}
LOGDIR=logs
mkdir -p "$LOGDIR"
LOG="$LOGDIR/${STAGE}.log"
KVERMAGIC=$(awk '/^VERSION/{v=$3} /^PATCHLEVEL/{p=$3} /^SUBLEVEL/{s=$3} END{print v"."p"."s}' \
	/home/enthlinn/bgw-cfe/work/sdk-build-41/kernel/linux-4.1/Makefile)
rm -f dhd.ko
touch .build-marker
make KDIR=/home/enthlinn/bgw-cfe/work/sdk-build-41/kernel/linux-4.1 \
     CROSS=/home/enthlinn/bgw-cfe/work/toolchains/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-linux- \
     ARCH=arm64 "$@" 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}
echo "---- rc=$rc  errors=$(grep -c 'error:' "$LOG" || true) warnings=$(grep -c 'warning:' "$LOG" || true)" | tee -a "$LOG"
echo "---- sdk-build-41 files touched since build start:"
find /home/enthlinn/bgw-cfe/work/sdk-build-41 -newer .build-marker -type f 2>/dev/null | head -20
if [ "$rc" -eq 0 ] && [ -f dhd.ko ]; then
	ART=../hnd17-port-artifacts
	mkdir -p "$ART"
	DST="$ART/${ARTIFACT_NAME:-dhd-${STAGE%%-*}.ko}"
	cp -f dhd.ko "$DST"
	{ echo "---- artifact: $DST"
	  echo "---- md5 $(md5sum dhd.ko | awk '{print $1}')  size=$(stat -c %s dhd.ko)"
	  echo "---- vermagic: $(strings dhd.ko | grep -m1 vermagic || echo MISSING) (kernel $KVERMAGIC)"
	} | tee -a "$LOG"
fi
exit $rc
