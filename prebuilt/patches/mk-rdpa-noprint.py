#!/usr/bin/env python3
"""Silence rdpa's per-2s "bgw-txh:" summary line by patching the deployed binary.

Target: the rdpa.ko currently installed on the board (md5 0dd7deb1ce53f183b42884b28b7551ce,
4,590,712 B).  The source tree in work/rnr-port does NOT rebuild to this binary, and a
rebuilt rdpa breaks eth4 TX (tx_packets stays 0), so we patch the shipped bytes instead.

Patch: bgw_txh_summary() at .text+0x8ba0 (file 0x8c08) starts with
          0xd10583ff  sub sp, sp, #0x160
       we replace it with
          0xd65f03c0  ret
       The function only reads counters, resets them and calls pr_info(); it is called
       from the backup-drain kthread under a jiffies test.  Returning immediately drops
       the periodic line and keeps every counter; the data path is untouched.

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
