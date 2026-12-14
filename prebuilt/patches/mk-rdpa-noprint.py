#!/usr/bin/env python3
"""Silence rdpa's per-2s "bgw-txh:" summary line by patching a shipped binary.

SUPERSEDED -- kept for the record; do not use for new images.  The silence is
now compiled in from source: work/sdk-build-41 (the tree the board's rdpa
actually came from) carries bgw_txhold.c with a bgw_txh_print_ms parameter
(default 0), and its rebuild reproduces the board's binary once the two local
"optimisation" reversions are applied.  New images ship that build
(rdpa.ko md5 5ad0f0f32095e20b327449c584a95ee9) instead of 0dd7deb1 + this patch.

History, for anyone reviving the approach: the board's rdpa was
0dd7deb1ce53f183b42884b28b7551ce (4,590,712 B).  bgw_txh_summary() lives at
.text+0x8ba0 (file 0x8c08) and opens with

            0xd10583ff   sub sp, sp, #0x160

The function only reads counters, resets them and calls pr_info(); it is the
body of the backup-drain thread's "if (time_after_eq(...))" branch.  Replacing
the first instruction with a bare ret stops the periodic line and leaves every
other line of the hold path untouched (cmp -l: four bytes differ, nothing else).

Usage: python3 mk-rdpa-noprint.py rdpa.0dd7deb1.ko [out.ko]
"""
import hashlib
import sys

EXPECT = "0dd7deb1ce53f183b42884b28b7551ce"
OFF = 0x8C08
OLD = bytes.fromhex("ff8305d1")   # sub sp, sp, #0x160
NEW = bytes.fromhex("c0035fd6")   # ret


def main() -> int:
    src = sys.argv[1] if len(sys.argv) > 1 else "rdpa.0dd7deb1.ko"
    dst = sys.argv[2] if len(sys.argv) > 2 else src.rsplit(".ko", 1)[0] + ".noprint.ko"
    data = bytearray(open(src, "rb").read())
    got = hashlib.md5(data).hexdigest()
    if got != EXPECT:
        print(f"unexpected input md5 {got} (want {EXPECT})", file=sys.stderr)
        return 2
    if data[OFF:OFF + 4] != OLD:
        print(f"unexpected bytes at 0x{OFF:x}: {data[OFF:OFF+4].hex()}", file=sys.stderr)
        return 3
    data[OFF:OFF + 4] = NEW
    open(dst, "wb").write(data)
    print(f"wrote {dst}  md5={hashlib.md5(data).hexdigest()}  patch=0x{OFF:x} {OLD.hex()}->{NEW.hex()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
