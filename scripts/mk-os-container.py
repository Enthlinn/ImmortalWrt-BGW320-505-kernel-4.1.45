#!/usr/bin/env python3
# mk-os-container.py -- 生成并嵌入 rootfs 分区里的「内核 + DTB」容器。
#
# CFE 0033 起，引导内核和 DTB 不再只从 bootfs 容器（p2/p6）读：CFE 先看同一槽
# 的 rootfs 分区（p3/p7）里固定偏移 OFFSET（缺省 0x08000000 = 128 MiB）处的
# 容器；容器不存在/CRC 不对时再回退到 bootfs 里的 vmlinux.lz / 96858.dtb。
# 所以 rootfs.img = [squashfs @0][…][OS 容器 @128 MiB]，刷 rootfs 就顺带换了内核
# （sysupgrade / LuCI 上传 / dd 都走这一条），bootfs 只剩 CFE + 回退内核。
#
# 容器格式与 bootfs 容器相同（见 scripts/mk-bootfs.py 头部注释）：
#   条目头 4 个 BE u32（nextEntryOffset / dataOffset / dataLength / hdrCrc）、
#   fileName（NUL 结尾，零填充到 dataOffset）、data、dataCrc；16 B 对齐，
#   链尾 16 B 零。条目顺序固定：vmlinux.lz、96858.dtb。
#   bcrc = Broadcom CFE 的 lib_get_crc32（无 init/final xor，初值 0xFFFFFFFF）。
#
# 用法：
#   scripts/mk-os-container.py --kernel-lz out/vmlinux.lz \
#       --out out/os-container.bin --json out/os-container.json
#   scripts/mk-os-container.py --kernel-lz out/vmlinux.lz \
#       --out out/os-container.bin --embed rootfs.img        # 原地写到 128 MiB
#   scripts/mk-os-container.py --check rootfs.img            # 独立校验镜像内嵌容器
#
# 退出码：0 全部检查通过；1 有检查失败。
import argparse
import hashlib
import json
import os
import struct
import sys
import zlib

# 必须与 CFE 源码 dev_bcm63xx_emmc.c 的 BGW_ROOTFS_OS_OFFSET 一致。
DEFAULT_OFFSET = 0x08000000
# rootfs 分区大小（p3 / p7）= 192 MiB；squashfs 数据必须落在 OFFSET 之前。
PART_SIZE = 201326592
ENTRY_HDR = 16
NAME_OFF = 0x10
DATA_ALIGN = 16
END_BLOCK = 16
PAD_ALIGN = 512

# prebuilt/96858-bootfs.dtb（= 板上现役 bootfs 的 96858.dtb，3969 B）
FACTORY_DTB_MD5 = "56efa65bd6cf5804e5352aaa172d57f7"

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_DTB = os.path.join(REPO_ROOT, "prebuilt", "96858-bootfs.dtb")

# vmlinux.lz（BRCM 20 B 头 + LZMA）缺省加载地址，和 mk-vmlinux-lz.py 的 --la 一致
DEFAULT_LA = 0x80000


class ContainerError(Exception):
    pass


def bcrc(data, crc=0xFFFFFFFF):
    """Broadcom CFE CRC-32（lib_get_crc32 语义，无 init/final xor）。"""
    return (zlib.crc32(data, crc ^ 0xFFFFFFFF) ^ 0xFFFFFFFF) & 0xFFFFFFFF


def _bcrc_table(data, crc=0xFFFFFFFF):
    """逐字节参考实现（仅用于启动自检）。"""
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (0xEDB88320 ^ (c >> 1)) if (c & 1) else (c >> 1)
        table.append(c & 0xFFFFFFFF)
    for b in data:
        crc = ((crc >> 8) ^ table[(crc ^ b) & 0xFF]) & 0xFFFFFFFF
    return crc


def _selftest():
    # 已知答案：lib_get_crc32("123456789", 0xFFFFFFFF) == 0x340BC6D9
    if bcrc(b"123456789") != 0x340BC6D9:
        raise ContainerError("bcrc zlib selftest failed")
    if _bcrc_table(b"123456789") != 0x340BC6D9:
        raise ContainerError("bcrc table selftest failed")


def scan(buf):
    """解析条目链，返回条目列表（含 CRC 是否通过、数据 md5/sha256）。"""
    out, off = [], 0
    for _ in range(64):
        if off + ENTRY_HDR > len(buf):
            raise ContainerError("条目头 0x%x 越过缓冲区末尾" % off)
        n, d, ln, hc = (int.from_bytes(buf[off + i:off + i + 4], "big")
                        for i in (0, 4, 8, 12))
        if n == 0 or d == 0 or ln == 0 or hc == 0:
            break
        data = off + d + 8
        if data + ln + 4 > len(buf):
            raise ContainerError("条目 0x%x 数据 0x%x+%d 越过缓冲区末尾" % (off, data, ln))
        name = buf[off + NAME_OFF:data].split(b"\x00", 1)[0].decode("latin1")
        hdr_calc = bcrc(buf[off:off + 12])
        data_calc = bcrc(buf[off + NAME_OFF:data + ln])
        data_crc = int.from_bytes(buf[data + ln:data + ln + 4], "big")
        payload = buf[data:data + ln]
        out.append(dict(name=name, entry=off, data=data, length=ln,
                        next=off + n + 4,
                        hdrCrc=hc, hdrCrcOk=hc == hdr_calc,
                        dataCrc=data_crc, dataCrcOk=data_crc == data_calc,
                        md5=hashlib.md5(payload).hexdigest(),
                        sha256=hashlib.sha256(payload).hexdigest()))
        off = off + n + 4
    else:
        raise ContainerError("链在 64 个条目内没有结束")
    if not out:
        raise ContainerError("没找到任何条目")
    return out


def pack(entries, align=DATA_ALIGN):
    """按厂商布局打包条目链（与 mk-bootfs.py 的 pack() 相同）。"""
    buf = bytearray()
    for name, data in entries:
        name_b = name.encode("latin1") + b"\x00"
        e = len(buf)
        buf += b"\x00" * ENTRY_HDR
        buf += name_b
        while (len(buf) - e - 8) % align:
            buf += b"\x00"
        data_off = len(buf)
        buf += data
        crc_off = len(buf)
        buf += b"\x00" * 4
        next_off = len(buf)
        while (next_off - e) % align:
            next_off += 1
        buf += b"\x00" * (next_off - len(buf))
        buf[e + 0:e + 4] = (next_off - e - 4).to_bytes(4, "big")
        buf[e + 4:e + 8] = (data_off - e - 8).to_bytes(4, "big")
        buf[e + 8:e + 12] = len(data).to_bytes(4, "big")
        buf[e + 12:e + 16] = bcrc(bytes(buf[e:e + 12])).to_bytes(4, "big")
        buf[crc_off:crc_off + 4] = bcrc(bytes(buf[e + NAME_OFF:data_off + len(data)])).to_bytes(4, "big")
    buf += b"\x00" * END_BLOCK
    if len(buf) % PAD_ALIGN:
        buf += b"\x00" * (PAD_ALIGN - len(buf) % PAD_ALIGN)
    return bytes(buf)


def check_kernel_lz(data, la=DEFAULT_LA):
    problems = []
    if len(data) < 20:
        return ["vmlinux.lz 短于 20 B 头"]
    la_g, ent_g, clen_g, magic_g, unc_g = struct.unpack("<5I", data[:20])
    if magic_g != 0x4D435242:
        problems.append("vmlinux.lz magic 不是 'BRCM'（0x%08x）" % magic_g)
    if la_g != la or ent_g != la:
        problems.append("vmlinux.lz la/entry 0x%x/0x%x != 0x%x" % (la_g, ent_g, la))
    if unc_g != 0:
        problems.append("vmlinux.lz len_uncomp=%d（LZMA 必须为 0）" % unc_g)
    if magic_g == 0x4D435242 and clen_g != len(data) - 20:
        problems.append("vmlinux.lz len=%d 但负载是 %d B" % (clen_g, len(data) - 20))
    return problems


def check_dtb(data):
    problems = []
    if len(data) < 40:
        return ["dtb 短于 40 B"]
    magic = int.from_bytes(data[0:4], "big")
    total = int.from_bytes(data[4:8], "big")
    if magic != 0xD00DFEED:
        problems.append("dtb magic 不是 0xD00DFEED（0x%08x）" % magic)
    if total > len(data):
        problems.append("dtb totalsize=%d > 文件 %d B（截断）" % (total, len(data)))
    elif len(data) - total > 1024:
        problems.append("dtb 尾部多出 %d B 填充（>1024）" % (len(data) - total))
    return problems


def load_dtb(spec):
    if spec == "factory":
        with open(DEFAULT_DTB, "rb") as f:
            dtb = f.read()
        md5 = hashlib.md5(dtb).hexdigest()
        if md5 != FACTORY_DTB_MD5:
            raise ContainerError("prebuilt/96858-bootfs.dtb md5 %s != %s" % (md5, FACTORY_DTB_MD5))
        return dtb, "factory", md5
    with open(spec, "rb") as f:
        dtb = f.read()
    return dtb, spec, hashlib.md5(dtb).hexdigest()


def build_container(kernel_lz, dtb):
    entries = [("vmlinux.lz", kernel_lz), ("96858.dtb", dtb)]
    buf = pack(entries)
    got = scan(buf)
    if [e["name"] for e in got] != ["vmlinux.lz", "96858.dtb"]:
        raise ContainerError("packed container entry names/order wrong")
    for e in got:
        if not (e["hdrCrcOk"] and e["dataCrcOk"]):
            raise ContainerError("packed container CRC check failed for %s" % e["name"])
    return buf, got


def embed(img_path, container, offset):
    size = os.path.getsize(img_path)
    if offset % 512:
        raise ContainerError("offset 0x%x not 512-byte aligned" % offset)
    if offset + len(container) > size:
        raise ContainerError("container (%d B) at 0x%x does not fit in %d B image"
                             % (len(container), offset, size))
    with open(img_path, "rb+") as f:
        f.seek(0)
        magic = f.read(4)
        if magic != b"hsqs":
            raise ContainerError("image does not start with a squashfs (magic %r)" % magic)
        # 128 MiB offset must lie beyond the squashfs data: read what is there
        # now (build-image.sh pads with zeros, so a non-zero byte means the
        # squashfs grew past OFFSET and we must refuse).
        f.seek(offset)
        existing = f.read(len(container))
        if any(existing):
            raise ContainerError("non-zero bytes at 0x%x: squashfs data would be overwritten" % offset)
        f.seek(offset)
        f.write(container)
        f.flush()
        os.fsync(f.fileno())


def find_container(img_path, offset):
    """从镜像 offset 处读容器并解析；返回 (entries, errors)。"""
    errors = []
    size = os.path.getsize(img_path)
    with open(img_path, "rb") as f:
        f.seek(offset)
        head = f.read(ENTRY_HDR)
        if len(head) < ENTRY_HDR:
            return None, ["image too small for header at 0x%x" % offset]
        n = int.from_bytes(head[0:4], "big")
        if n == 0:
            return None, ["no container at 0x%x (nextEntryOffset=0)" % offset]
        # read generously: entries + payload; compute from header chain sizes
        # first pass reads small chunks step by step
        entries = []
        off = offset
        for _ in range(64):
            f.seek(off)
            h = f.read(ENTRY_HDR)
            if len(h) < ENTRY_HDR:
                errors.append("truncated header at 0x%x" % off)
                break
            n, d, ln, hc = (int.from_bytes(h[i:i + 4], "big") for i in (0, 4, 8, 12))
            if n == 0 or d == 0 or ln == 0 or hc == 0:
                break
            name_off = off + NAME_OFF
            data_off = off + d + 8
            f.seek(name_off)
            name_raw = f.read(data_off - name_off)
            name = name_raw.split(b"\x00", 1)[0].decode("latin1")
            f.seek(off)
            hdr = f.read(12)
            hdr_ok = bcrc(hdr) == hc
            f.seek(name_off)
            payload = f.read(data_off - name_off + ln)
            data_crc = int.from_bytes(f.read(4), "big")
            data_ok = bcrc(payload) == data_crc
            body = payload[data_off - name_off:]
            entries.append(dict(name=name, entry=off, data=data_off, length=ln,
                                hdrCrcOk=hdr_ok, dataCrcOk=data_ok,
                                md5=hashlib.md5(body).hexdigest(),
                                sha256=hashlib.sha256(body).hexdigest()))
            off = off + n + 4
        if not entries:
            return None, errors or ["no entries at 0x%x" % offset]
        return entries, errors


def main():
    ap = argparse.ArgumentParser(
        prog="mk-os-container.py",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="打包 rootfs 分区内的内核+DTB 容器（CFE 0033 在 0x08000000 读取），\n"
                    "可选直接嵌入 rootfs.img，或校验镜像里已嵌入的容器。")
    ap.add_argument("--kernel-lz", metavar="PATH",
                    help="mk-vmlinux-lz.py 产出的 vmlinux.lz（BRCM 20 B 头 + LZMA）")
    ap.add_argument("--dtb", default="factory", metavar="factory|PATH",
                    help="96858.dtb 来源（缺省 factory = prebuilt/96858-bootfs.dtb）")
    ap.add_argument("--out", metavar="PATH",
                    help="输出容器二进制（例如 out/os-container.bin）")
    ap.add_argument("--embed", metavar="IMG",
                    help="把容器原地写入该 rootfs.img 的 --offset 处")
    ap.add_argument("--offset", default=hex(DEFAULT_OFFSET), metavar="ADDR",
                    help="嵌入偏移（缺省 0x08000000，必须与 CFE 的 BGW_ROOTFS_OS_OFFSET 一致）")
    ap.add_argument("--la", default=hex(DEFAULT_LA), metavar="ADDR",
                    help="vmlinux.lz 头里应有的加载地址（缺省 0x80000）")
    ap.add_argument("--check", metavar="IMG",
                    help="校验镜像 --offset 处已嵌入的容器，不写任何文件")
    ap.add_argument("--json", metavar="PATH", default=None,
                    help="可选：把报告写成 JSON")
    args = ap.parse_args()

    try:
        _selftest()
        offset = int(args.offset, 0)
        la = int(args.la, 0)
    except (ContainerError, ValueError) as e:
        ap.error(str(e))

    report = dict(offset=hex(offset))
    problems = []

    if args.check:
        entries, errs = find_container(args.check, offset)
        problems += errs
        if entries is not None:
            names = [e["name"] for e in entries]
            if names != ["vmlinux.lz", "96858.dtb"]:
                problems.append("unexpected entry list: %s" % names)
            for e in entries:
                if not e["hdrCrcOk"]:
                    problems.append("%s hdrCrc mismatch" % e["name"])
                if not e["dataCrcOk"]:
                    problems.append("%s dataCrc mismatch" % e["name"])
            report["entries"] = entries
            if names and names[0] == "vmlinux.lz":
                with open(args.check, "rb") as f:
                    f.seek(offset)
                    # kernel header lives at the entry's data offset
                    f.seek(entries[0]["data"])
                    klz_head = f.read(20)
                if len(klz_head) == 20:
                    la_g, ent_g, clen_g, magic_g, unc_g = struct.unpack("<5I", klz_head)
                    report["kernel"] = dict(la=hex(la_g), entry=hex(ent_g), len=clen_g,
                                            magic=hex(magic_g), len_uncomp=unc_g)
                    if magic_g != 0x4D435242:
                        problems.append("kernel magic is not BRCM")
                    if la_g != la or ent_g != la:
                        problems.append("kernel la/entry 0x%x/0x%x != 0x%x" % (la_g, ent_g, la))
                    if unc_g != 0:
                        problems.append("kernel len_uncomp != 0")
        report["check"] = args.check
    else:
        if not args.kernel_lz:
            ap.error("--kernel-lz is required unless --check is used")
        if not args.out and not args.embed:
            ap.error("give --out and/or --embed")
        with open(args.kernel_lz, "rb") as f:
            klz = f.read()
        problems += check_kernel_lz(klz, la)
        try:
            dtb, dtb_src, dtb_md5 = load_dtb(args.dtb)
        except (ContainerError, OSError) as e:
            raise SystemExit("mk-os-container: %s" % e)
        problems += check_dtb(dtb)
        if problems:
            for p in problems:
                print("FAIL: %s" % p, file=sys.stderr)
            return 1
        container, entries = build_container(klz, dtb)
        report.update(kernel_lz=args.kernel_lz, kernel_lz_size=len(klz),
                      kernel_lz_md5=hashlib.md5(klz).hexdigest(),
                      kernel_lz_sha256=hashlib.sha256(klz).hexdigest(),
                      dtb_source=dtb_src, dtb_md5=dtb_md5, dtb_size=len(dtb),
                      container_size=len(container),
                      container_md5=hashlib.md5(container).hexdigest(),
                      container_sha256=hashlib.sha256(container).hexdigest(),
                      entry_count=len(entries),
                      checks_all_ok=True)
        if args.out:
            with open(args.out, "wb") as f:
                f.write(container)
            report["out"] = args.out
            print("container: %s (%d B, md5 %s)" % (args.out, len(container), report["container_md5"]))
        if args.embed:
            embed(args.embed, container, offset)
            entries2, errs = find_container(args.embed, offset)
            problems += errs
            if entries2 is None or [e["name"] for e in entries2] != ["vmlinux.lz", "96858.dtb"]:
                problems.append("embedded container re-parse failed")
            else:
                for e in entries2:
                    if not (e["hdrCrcOk"] and e["dataCrcOk"]):
                        problems.append("embedded %s CRC mismatch" % e["name"])
                if entries2[0]["md5"] != report["kernel_lz_md5"]:
                    problems.append("embedded vmlinux.lz md5 mismatch")
                if entries2[1]["md5"] != dtb_md5:
                    problems.append("embedded dtb md5 mismatch")
            if problems:
                for p in problems:
                    print("FAIL: %s" % p, file=sys.stderr)
                return 1
            report["embedded"] = args.embed
            report["embedded_size"] = os.path.getsize(args.embed)
            report["embedded_md5"] = hashlib.md5(open(args.embed, "rb").read()).hexdigest()
            print("embedded : %s @ %s (image md5 %s)" % (args.embed, hex(offset), report["embedded_md5"]))

    report["problems"] = problems
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1, sort_keys=True)
    for p in problems:
        print("FAIL: %s" % p, file=sys.stderr)
    if not problems:
        print("ALL CHECKS OK")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
