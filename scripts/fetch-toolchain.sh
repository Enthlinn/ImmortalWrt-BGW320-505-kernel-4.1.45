#!/bin/bash
# fetch-toolchain.sh -- download the aarch64 gcc 5.5.0 nolibc cross toolchain
# from kernel.org and the two host libraries its cc1 needs, into .toolchain/.
#
#   scripts/fetch-toolchain.sh [DEST]        # DEST defaults to <repo>/.toolchain
#
# Layout produced:
#   .toolchain/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-buildroot-linux-gnu-*
#   .toolchain/hostlibs/usr/lib/x86_64-linux-gnu/libisl.so.15*
#   .toolchain/hostlibs/usr/lib/x86_64-linux-gnu/libmpfr.so.4*
#
# The nolibc cross compiler is statically built for the target only; its own
# cc1/cc1plus are linked against the *host* libisl/libmpfr sonames of the
# machine it was built on (isl 0.18, mpfr 3.1.5), which current distributions
# no longer ship.  Those two libraries are taken from the Debian archive.
set -euo pipefail

REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
DEST=${1:-${TOOLCHAIN_ROOT:-$REPO/.toolchain}}

TC_URL=https://cdn.kernel.org/pub/tools/crosstool/files/bin/x86_64/5.5.0/x86_64-gcc-5.5.0-nolibc-aarch64-linux.tar.xz
TC_SHA256=1c7f11ca0ed902fd1ed4ee754a3291433043d6b0ff9c1a9509551cfa6d01c923
ISL_URL=https://archive.debian.org/debian/pool/main/i/isl/libisl15_0.18-1_amd64.deb
ISL_SHA256=ce56ffe40f0d722f4722b36263e7c74ae43e12fe846765e5323bf66ff41ade37
MPFR_URL=https://archive.debian.org/debian/pool/main/m/mpfr4/libmpfr4_3.1.5-1_amd64.deb
MPFR_SHA256=09d8a57b9111469af30cc4ff7b41a4affb6c02d081c07cf8e6cd5a3c221a7b72

fetch() { # url sha256 outfile
	if [ -f "$3" ] && echo "$2  $3" | sha256sum -c --status -; then
		echo "cached  $3"
		return
	fi
	echo "fetch   $1"
	curl -fsSL --retry 5 --retry-delay 3 -o "$3" "$1"
	echo "$2  $3" | sha256sum -c --status - || {
		echo "FATAL: sha256 mismatch for $3" >&2
		exit 1
	}
}

mkdir -p "$DEST" "$DEST/hostlibs/usr/lib/x86_64-linux-gnu"
cd "$DEST"

fetch "$TC_URL"   "$TC_SHA256"   x86_64-gcc-5.5.0-nolibc-aarch64-linux.tar.xz
fetch "$ISL_URL"  "$ISL_SHA256"  libisl15.deb
fetch "$MPFR_URL" "$MPFR_SHA256" libmpfr4.deb

if [ ! -x gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-linux-gcc ]; then
	echo "extract toolchain"
	tar xJf x86_64-gcc-5.5.0-nolibc-aarch64-linux.tar.xz
fi

echo "extract host libraries"
for d in libisl15.deb libmpfr4.deb; do
	rm -rf ".x-$d"
	dpkg-deb -x "$d" ".x-$d"
	cp -a ".x-$d"/usr/lib/x86_64-linux-gnu/libisl.so.15* \
	      ".x-$d"/usr/lib/x86_64-linux-gnu/libmpfr.so.4* \
	      hostlibs/usr/lib/x86_64-linux-gnu/ 2>/dev/null || true
	rm -rf ".x-$d"
done
ls -l hostlibs/usr/lib/x86_64-linux-gnu/

echo
echo "toolchain : $DEST/gcc-5.5.0-nolibc"
echo "host libs : $DEST/hostlibs"
"$DEST/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-buildroot-linux-gnu-gcc" --version | head -1 || true
