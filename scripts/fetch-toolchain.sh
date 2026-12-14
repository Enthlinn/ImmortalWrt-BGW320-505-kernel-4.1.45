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
ISL_SHA256=7f0a81e458df5e9648252bf3a76ffd57f366a0ddcab5290a9c3bb5bc0c79e513
MPFR_URL=https://archive.debian.org/debian/pool/main/m/mpfr4/libmpfr4_3.1.5-1_amd64.deb
MPFR_SHA256=95730a4709b898ffaf677f9b3ab6f6ebef5a96866589a8cf5f775448b3413a98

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

# The kernel.org tarball only ships the "aarch64-linux-" prefix.  The SDK
# build (and therefore every Makefile here) uses "aarch64-buildroot-linux-gnu-",
# so add the aliases the local SDK toolchain has.
BIN=$DEST/gcc-5.5.0-nolibc/aarch64-linux/bin
if [ -x "$BIN/aarch64-linux-gcc" ]; then
	for f in "$BIN"/aarch64-linux-*; do
		n=$(basename "$f")
		ln -sf "$n" "$BIN/aarch64-buildroot-linux-gnu-${n#aarch64-linux-}"
	done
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
"$DEST/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-buildroot-linux-gnu-gcc" --version
