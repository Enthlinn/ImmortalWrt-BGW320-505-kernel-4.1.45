#!/usr/bin/env python3
# mk-bootfs.py -- 用 prebuilt/p2slot-cfe34.img（CFE 0034 bootfs 基线）重打
# BGW320-505 的 10 MiB bootfs 镜像：只替换 vmlinux.lz（以及可选的 96858.dtb），
# 其余条目逐字节保留并逐条复核 CRC。
#
# 说明：CFE 0033 起（0034 保持同一布局），内核与 DTB 的权威副本在 rootfs 分区 0x08000000 处
# （scripts/mk-os-container.py 打包进 rootfs.img）；bootfs 里的 vmlinux.lz /
# 96858.dtb 只作为旧 rootfs 镜像的回退。
#
#   scripts/mk-bootfs.py --kernel-lz out/vmlinux.lz --out out/bootfs.img
#   scripts/mk-bootfs.py --kernel-lz out/vmlinux.lz --dtb factory \
#       --out out/bootfs.img --json out/bootfs.json \
#       --expect-md5 0e6da9f65100777c7a11d0438b28eb33
#
# ---------------------------------------------------------------------------
# bootfs 容器格式（BIG-endian；真值：CFE 的
#   board/common/src/dev_bcm63xx_emmc_common.c   parse_emmc_bootfs_common()
#   board/bcm63xx_ram/src/dev_bcm63xx_emmc.c     emmc_boot_os_image()）
#
#   条目头（E 起 4 个 BE u32）：
#     E+0x00 nextEntryOffset   下一个头在 E + 值 + 4
#     E+0x04 dataOffset        数据从    E + 值 + 8 开始
#     E+0x08 dataLength
#     E+0x0c hdrCrc            = bcrc(E .. E+12)
#     E+0x10 fileName[]        NUL 结尾，零填充到 dataOffset
#     data .. dataLength 字节
#     +len   u32 BE dataCrc    = bcrc(E+0x10 .. data+len)
#   四个头字段任一为 0 即链尾。数据区 16 B 对齐，链尾补 16 B 零，再补零到 10 MiB。
#
#   bcrc = Broadcom CFE 的 lib_get_crc32：标准反射表（poly 0xEDB88320），但
#   没有 init/final xor；等价于 zlib.crc32(data, init ^ 0xFFFFFFFF) ^ 0xFFFFFFFF，
#   初值 0xFFFFFFFF。本脚本用 zlib 快路径实现，启动时自检一次。
#
# 基线镜像 prebuilt/p2slot-cfe34.img（10,485,760 B，md5 484b7421…）是
# CFE 0034 的 bootfs（work/cfe-0033/out/p2slot-0034.img / deliverables/CFE-0034）：cferam.000 是自编
# CFE 0034（读取 rootfs 0x08000000 内核/DTB 的布局同 0033，并新增网页裸 rootfs 上传/槽切换/运行槽显示等），其余条目（secram.000 / secmfg.000 /
# hashes.* / vmlinux.lz / 96858.dtb 等）与板上 p6 模板一致，**只对
# BGW320-505（BCM96858）有意义**，不要拿到别的机器上写。重打时只替换
# vmlinux.lz（与 --dtb factory 时的 96858.dtb），其余条目一个字节都不动。
#
# 历史对照：v1.0.0/v1.0.1 用出厂基线 p2slot-v22.6.img 曾逐字节复现旧 bootfs（a560d075…）；
# v1.0.2–v1.0.7 用旧 0033 基线 prebuilt/p2slot-cfe33.img（md5 40b8cd5f…，仍保留作历史备份）。
# 现基线换成 CFE 0034 后 md5 变为本地参考值 0e6da9f6…（取决于 runner 的 liblzma）。
# 结构：
#   * Image（本仓 4.1.45 内核）经 scripts/mk-vmlinux-lz.py --la 0x80000 压出的
#     vmlinux.lz 是确定的（3,046,663 B，md5 eaed3309…）；
#   * 其余 13 个条目（含 cferam.000 等）来自基线 prebuilt/p2slot-cfe34.img，
#     原样保留并逐条复核 CRC（该基线的 CRC 已是重算过的规范值；历史出厂
#     基线 p2slot-v22.6.img 里 cferam 的 dataCrc 是陈旧值，会在重打时被重算）；
#   * 96858.dtb：基线的 96858.dtb 条目来自旧出厂镜像（3882 B），而板上现役
#     bootfs 用的是同一棵设备树经 4.1.45 树的 dtc 重新编码后的 3969 B
#     （md5 56efa65b…），仓库里放在 prebuilt/96858-bootfs.dtb：
#       --dtb base     不替换 dtb（缺省；保持基线里的出厂字节，最保守）
#       --dtb factory  换成 prebuilt/96858-bootfs.dtb（3969 B，缺省用）
#       --dtb PATH     用给定文件（例如本仓 dts/96858.dts 新编出来的 out/96858.dtb，
#                      它带 console=ttyS0 串口参数，是另一套 bootargs）
#     用本仓当前 Image + `--dtb factory` => md5 a560d0758a5bb1e2c6fb7468a1f51cf8
#     （板上现役 p2/p6 的 bootfs），CI 的 bootfs job 就是拿它做断言。
#
# 依赖：只用 Python 3 标准库（zlib/base64/hashlib/json/argparse），无外部工具。
# ---------------------------------------------------------------------------
import argparse
import base64
import hashlib
import json
import os
import struct
import sys
import zlib

PART_SIZE = 10 * 1024 * 1024          # p2/p6 分区大小，固定 10 MiB
ENTRY_HDR = 16
NAME_OFF = 0x10
DATA_ALIGN = 16
END_BLOCK = 16

# 基线 bootfs（出厂 v22.6）的 md5 / 大小
BASE_MD5 = "484b74214c93350e3a8a87c4294aaa5b"   # prebuilt/p2slot-cfe34.img (CFE 0034)
BASE_SIZE = PART_SIZE

# 现役 bootfs（板上 p2/p6）的 md5 —— CI/本地验收目标
SHIPPING_MD5 = "0e6da9f65100777c7a11d0438b28eb33"  # local reference: CFE 0034 base + current kernel (liblzma dependent)

# dtb 预算（CFE 的 fdt_prepare / fdt_open_into）：
#   len + BLPARMS_LEN(1024) <= CFG_DTB_MAX_SIZE(0x10000)
#   len + BLPARMS_LEN + sizeof(NVRAM_DATA)(1024) <= 0x10000
DTB_BUDGET_HARD = 0x10000 - 1024
DTB_BUDGET_FDT = 0x10000 - 1024 - 1024

# 内嵌的 96858.dtb（3969 B，md5 56efa65bd6cf5804e5352aaa172d57f7）：
# 现役 bootfs a560d075 的 96858.dtb 条目。与基线镜像里 3882 B 的出厂 DTB
# 是同一棵设备树（反编译后逐节点相同），只是由 4.1.45 树的 dtc 重新编码。
# 下面存的是 zlib + base64，启动时解压并核对 md5，不对就直接报错。
FACTORY_DTB_MD5 = "56efa65bd6cf5804e5352aaa172d57f7"
# 现役 bootfs（a560d075）里的 96858.dtb（3969 B）作为仓库文件放在
# prebuilt/96858-bootfs.dtb；与基线镜像里 3882 B 的出厂 DTB 逐节点相同，
# 只是 4.1.45 树的 dtc 重新编码过。用文件而不是内嵌常量，便于 review。
REPO_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FACTORY_DTB_PATH = os.path.join(REPO_DIR, "prebuilt", "96858-bootfs.dtb")
FACTORY_DTB_MD5 = "56efa65bd6cf5804e5352aaa172d57f7"


# --------------------------------------------------------------------- 校验和
def _bcrc_table(data, crc=0xFFFFFFFF):
    """lib_get_crc32 的逐字节实现（仅用于启动自检，慢）。"""
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (0xEDB88320 ^ (c >> 1)) if (c & 1) else (c >> 1)
        table.append(c & 0xFFFFFFFF)
    for b in data:
        crc = ((crc >> 8) ^ table[(crc ^ b) & 0xFF]) & 0xFFFFFFFF
    return crc


def bcrc(data, crc=0xFFFFFFFF):
    """Broadcom CFE CRC-32（lib_get_crc32 语义，无 init/final xor）。"""
    return (zlib.crc32(data, crc ^ 0xFFFFFFFF) ^ 0xFFFFFFFF) & 0xFFFFFFFF


def mkdirs(path):
    """给输出文件建父目录（CI 里 out/ 存在、build/ 不一定）。"""
    d = os.path.dirname(os.path.abspath(path))
    if d:
        os.makedirs(d, exist_ok=True)


def _selftest():
    # 已知答案：lib_get_crc32("123456789", 0xFFFFFFFF) == 0x340BC6D9
    if bcrc(b"123456789") != 0x340BC6D9:
        raise SystemExit("mk-bootfs: bcrc 自检失败（zlib 等价性）")
    if _bcrc_table(b"123456789") != 0x340BC6D9:
        raise SystemExit("mk-bootfs: bcrc 查表实现自检失败")


# ----------------------------------------------------------------- 容器读写
class BootfsError(Exception):
    pass


def scan(buf):
    """解析 bootfs 链，返回条目列表（含 CRC 是否通过、数据 sha256）。"""
    out, off = [], 0
    for _ in range(256):
        if off + ENTRY_HDR > len(buf):
            raise BootfsError("条目头 0x%x 越过缓冲区末尾" % off)
        n, d, ln, hc = (int.from_bytes(buf[off + i:off + i + 4], "big")
                        for i in (0, 4, 8, 12))
        if n == 0 or d == 0 or ln == 0 or hc == 0:
            break
        data = off + d + 8
        if data + ln + 4 > len(buf):
            raise BootfsError("条目 0x%x 数据 0x%x+%d 越过缓冲区末尾" % (off, data, ln))
        name = buf[off + NAME_OFF:data].split(b"\x00", 1)[0].decode("latin1")
        hdr_calc = bcrc(buf[off:off + 12])
        data_calc = bcrc(buf[off + NAME_OFF:data + ln])
        data_crc = int.from_bytes(buf[data + ln:data + ln + 4], "big")
        out.append(dict(name=name, entry=off, data=data, length=ln,
                        next=off + n + 4,
                        hdrCrc=hc, hdrCrcOk=hc == hdr_calc,
                        dataCrc=data_crc, dataCrcOk=data_crc == data_calc,
                        sha256=hashlib.sha256(buf[data:data + ln]).hexdigest()))
        off = off + n + 4
    else:
        raise BootfsError("链在 256 个条目内没有结束")
    if not out:
        raise BootfsError("没找到任何 bootfs 条目")
    return out


def pack(entries, align=DATA_ALIGN):
    """按厂商布局重排条目链：表头、文件名、对齐、数据、CRC、对齐。
    entries 为 (name, data) 的可迭代对象，顺序即链顺序。"""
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
    return bytes(buf)


def replace(base, replacements, size):
    """用 replacements（name -> bytes）替换基线里的同名条目，重排并补零到
    size。返回 (image, 替换前条目表, 替换后条目表)。"""
    before = scan(base)
    names = [e["name"] for e in before]
    for n in replacements:
        if n not in names:
            raise BootfsError("基线里没有条目 %r；现有: %s" % (n, names))
    entries = []
    for e in before:
        data = replacements.get(e["name"])
        if data is None:
            data = base[e["data"]:e["data"] + e["length"]]
        entries.append((e["name"], data))
    out = pack(entries)
    if len(out) > size:
        raise BootfsError("容器 %d B 装不进 %d B" % (len(out), size))
    out = out + b"\x00" * (size - len(out))
    after = scan(out)
    if [e["name"] for e in after] != names:
        raise BootfsError("条目名/顺序变了")
    return out, before, after


# ------------------------------------------------------------------ FDT 检查
FDT_MAGIC = 0xD00DFEED


def fdt_nodes(blob):
    """解析 FDT，返回 ({路径: [属性名]}, memreserve 列表)。"""
    magic, total, off_struct, off_strings, off_rsv, ver, last, bcpu, sz_str, sz_st = \
        struct.unpack_from(">10I", blob, 0)
    if magic != FDT_MAGIC:
        raise ValueError("不是 FDT（magic 0x%08x）" % magic)
    rsv, p = [], off_rsv
    while True:
        a, s = struct.unpack_from(">QQ", blob, p)
        if a == 0 and s == 0:
            break
        rsv.append((a, s))
        p += 16
    strings = blob[off_strings:off_strings + sz_str]
    nodes, stack = {}, []
    p = off_struct
    while True:
        tok, = struct.unpack_from(">I", blob, p)
        p += 4
        if tok == 1:      # BEGIN_NODE
            end = blob.index(b"\x00", p)
            name = blob[p:end].decode()
            p = (end + 4) & ~3
            stack.append("" if name == "" else name)
            path = "/" + "/".join(x for x in stack if x)
            nodes[path] = []
        elif tok == 2:    # END_NODE
            stack.pop()
        elif tok == 3:    # PROP
            ln, noff = struct.unpack_from(">II", blob, p)
            p += 8
            nm = strings[noff:strings.index(b"\x00", noff)].decode()
            path = "/" + "/".join(x for x in stack if x)
            nodes.setdefault(path, []).append(nm)
            p = (p + ln + 3) & ~3
        elif tok == 4:    # NOP
            continue
        elif tok == 9:    # END
            break
        else:
            raise ValueError("坏的 FDT token %d" % tok)
    return nodes, rsv


def check_dtb(blob, label):
    """按 CFE 在 EL2 引导 4.1.45 内核的约束检查 DTB。
    返回 (problems 硬错误列表, notes 提示列表, 报告 dict)。"""
    problems, notes = [], []
    try:
        nodes, rsv = fdt_nodes(blob)
    except Exception as e:  # noqa: BLE001 - 任何解析失败都按硬错误报
        return ["%s: 解析 FDT 失败: %s" % (label, e)], notes, dict(size=len(blob))
    # CFE 把内核放在 EL2；带 /psci 或 /firmware(optee) 的 DTB 会走 SMC，
    # 在 CFE 下是未定义指令 -> 必须没有。
    if "/psci" in nodes:
        problems.append("%s: 有 /psci（CFE EL2 下 SMC 会 UNDEFINED）" % label)
    if "/firmware" in nodes:
        problems.append("%s: 有 /firmware（optee/smc）" % label)
    cpus = [n for n in nodes if n.startswith("/cpus/cpu@")]
    if len(cpus) != 4:
        problems.append("%s: 期望 4 个 cpu 节点，实际 %d 个" % (label, len(cpus)))
    # 4.1.45 的板级 DTS 没有 enable-method（那是 4.19/PSCI 才需要的字段），
    # 所以这里只提示、不判错；带 /psci 时缺 enable-method 才算错（上面已拦）。
    for c in cpus:
        if "enable-method" not in nodes.get(c, []):
            notes.append("%s: %s 没有 enable-method（4.1.45 板级 DTS 的正常形态）"
                         % (label, c))
    if "/reserved-memory" not in nodes:
        notes.append("%s: 没有 /reserved-memory（CFE 引导区 0..0x10000 可能被内核覆盖）"
                     % label)
    if not any(s >= 0x10000 for _, s in rsv):
        notes.append("%s: memreserve 没有覆盖 CFE 引导区 0..0x10000" % label)
    chosen = nodes.get("/chosen", [])
    for bad in ("linux,initrd-start", "linux,initrd-end"):
        if bad in chosen:
            problems.append("%s: /chosen 里有 %s（eMMC 引导不能继承 initrd）"
                            % (label, bad))
    if len(blob) + 1024 > DTB_BUDGET_HARD:
        problems.append("%s: 长度 %d + BLPARMS 1024 > 65536" % (label, len(blob)))
    if len(blob) + 2048 > DTB_BUDGET_FDT:
        problems.append("%s: 长度 %d + 1024 + NVRAM 1024 > 65536" % (label, len(blob)))
    rep = dict(size=len(blob), cpus=len(cpus), memreserve=rsv,
               has_psci="/psci" in nodes, has_optee="/firmware" in nodes,
               chosen_props=chosen,
               headroom_bytes=DTB_BUDGET_FDT - len(blob))
    return problems, notes, rep


# ---------------------------------------------------------------- 内嵌出厂 DTB
def factory_dtb():
    """读取 prebuilt/96858-bootfs.dtb（现役 a560d075 用的那份），并核对 md5。"""
    try:
        raw = open(FACTORY_DTB_PATH, "rb").read()
    except OSError as e:
        raise SystemExit("mk-bootfs: 读不到 %s: %s" % (FACTORY_DTB_PATH, e))
    got = hashlib.md5(raw).hexdigest()
    if got != FACTORY_DTB_MD5:
        raise SystemExit("mk-bootfs: %s md5 %s != %s"
                         % (FACTORY_DTB_PATH, got, FACTORY_DTB_MD5))
    return raw


def load_base(path, expect_md5):
    """读基线并校验大小/md5。返回 (bytes, report dict)。"""
    try:
        with open(path, "rb") as f:
            base = f.read()
    except OSError as e:
        raise SystemExit("mk-bootfs: 读不了基线 %s: %s" % (path, e))
    md5 = hashlib.md5(base).hexdigest()
    if len(base) != BASE_SIZE:
        raise SystemExit("mk-bootfs: 基线 %s 是 %d B，应为 %d B（10 MiB）"
                         % (path, len(base), BASE_SIZE))
    if expect_md5 and md5 != expect_md5:
        raise SystemExit("mk-bootfs: 基线 md5 不符: 实际 %s，期望 %s\n"
                         "  （想用别的基线请显式给 --base-md5，或 --base-md5 '' 跳过）"
                         % (md5, expect_md5))
    return base, dict(base=path, base_size=len(base), base_md5=md5)


def main():
    ap = argparse.ArgumentParser(
        prog="mk-bootfs.py",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="用 prebuilt/p2slot-cfe34.img（CFE 0034 bootfs 基线）重打 10 MiB\n"
                    "bootfs：替换 vmlinux.lz（可选替换 96858.dtb），其余条目逐字节保留。",
        epilog="dtb 选择（--dtb）：\n"
               "  base     不换 dtb，保留基线里的出厂 3882 B 条目（缺省，最保守）\n"
               "  factory  换成 prebuilt/96858-bootfs.dtb（3969 B，现役 bootfs 里的 96858.dtb，\n"
               "           同一棵设备树、4.1.45 dtc 重新编码）\n"
               "  PATH     用给定文件（例如本仓 dts 新编出的 out/96858.dtb）\n\n"
               "验收（本仓当前 Image）：\n"
               "  scripts/mk-vmlinux-lz.py --kernel out/Image --out out/vmlinux.lz --la 0x80000\n"
               "  scripts/mk-bootfs.py --kernel-lz out/vmlinux.lz --dtb factory \\\n"
               "      --out out/bootfs.img --json out/bootfs.json \\\n"
               "      --expect-md5 0e6da9f65100777c7a11d0438b28eb33\n\n"
               "退出码：0 全部检查通过；1 有检查失败（见 problems / JSON 报告）。")
    ap.add_argument("--kernel-lz", required=True, metavar="PATH",
                    help="scripts/mk-vmlinux-lz.py 产出的 vmlinux.lz（BRCM 20 B 头 + LZMA）")
    ap.add_argument("--out", required=True, metavar="PATH",
                    help="输出 bootfs 镜像路径（固定 10,485,760 B）")
    ap.add_argument("--json", metavar="PATH", default=None,
                    help="可选：把完整报告写成 JSON（条目表、CRC、md5、检查项）")
    ap.add_argument("--dtb", default="factory", metavar="factory|base|PATH",
                    help="96858.dtb 的来源（缺省 factory = prebuilt/96858-bootfs.dtb，"
                         "也就是 board 现役 bootfs 用的那份；base = 不替换，保留基线里的"
                         " 3882 B 出厂条目）")
    ap.add_argument("--base", default="prebuilt/p2slot-cfe34.img", metavar="PATH",
                    help="bootfs 基线镜像（缺省 prebuilt/p2slot-cfe34.img，内含 CFE 0034）")
    ap.add_argument("--base-md5", default=BASE_MD5, metavar="HEX",
                    help="基线的期望 md5（缺省 %s；传 '' 跳过校验）" % BASE_MD5)
    ap.add_argument("--la", default="0x80000", metavar="ADDR",
                    help="vmlinux.lz 头里应有的加载地址（缺省 0x80000 = 4.1.45 Image 的"
                         " text_offset；必须与 mk-vmlinux-lz.py 的 --la 一致）")
    ap.add_argument("--expect-md5", default="", metavar="HEX",
                    help="可选：断言产出镜像的 md5 必须等于该值（如现役 %s）；"
                         "不符则判失败、退出码 1" % SHIPPING_MD5)
    args = ap.parse_args()

    try:
        la = int(args.la, 0)
    except ValueError:
        ap.error("--la 不是合法整数: %r" % args.la)

    _selftest()
    problems, notes = [], []

    base, rep = load_base(args.base, args.base_md5)
    try:
        with open(args.kernel_lz, "rb") as f:
            klz = f.read()
    except OSError as e:
        raise SystemExit("mk-bootfs: 读不了 --kernel-lz %s: %s" % (args.kernel_lz, e))

    # ---- vmlinux.lz 自检（只看头；完整解压比对由 mk-vmlinux-lz.py 负责）
    if len(klz) < 20:
        problems.append("vmlinux.lz 短于 20 B 头")
    else:
        la_g, ent_g, clen_g, magic_g, unc_g = struct.unpack("<5I", klz[:20])
        if magic_g != 0x4D435242:
            problems.append("vmlinux.lz magic 不是 'BRCM'（0x%08x）" % magic_g)
        if la_g != la or ent_g != la:
            problems.append("vmlinux.lz la/entry 0x%x/0x%x != --la 0x%x"
                            "（mk-vmlinux-lz.py 的 --la 要与这里一致）"
                            % (la_g, ent_g, la))
        if unc_g != 0:
            problems.append("vmlinux.lz len_uncomp=%d（LZMA 必须为 0）" % unc_g)
        if magic_g == 0x4D435242 and clen_g != len(klz) - 20:
            problems.append("vmlinux.lz len=%d 但负载是 %d B" % (clen_g, len(klz) - 20))

    # ---- dtb 选择与检查
    dtb = None
    dtb_rep = None
    if args.dtb == "base":
        e = next(e for e in scan(base) if e["name"] == "96858.dtb")
        dtb_in_base = base[e["data"]:e["data"] + e["length"]]
        p, n, dtb_rep = check_dtb(dtb_in_base, "96858.dtb(基线)")
        problems += p
        notes += n
        dtb_rep.update(source="base", md5=hashlib.md5(dtb_in_base).hexdigest())
    elif args.dtb == "factory":
        dtb = factory_dtb()
        p, n, dtb_rep = check_dtb(dtb, "96858.dtb(factory)")
        problems += p
        notes += n
        dtb_rep.update(source="factory", md5=FACTORY_DTB_MD5)
    else:
        try:
            with open(args.dtb, "rb") as f:
                dtb = f.read()
        except OSError as e:
            raise SystemExit("mk-bootfs: 读不了 --dtb %s: %s" % (args.dtb, e))
        p, n, dtb_rep = check_dtb(dtb, "96858.dtb")
        problems += p
        notes += n
        dtb_rep.update(source=args.dtb, md5=hashlib.md5(dtb).hexdigest())

    # ---- 重打
    repl = {"vmlinux.lz": klz}
    if dtb is not None:
        repl["96858.dtb"] = dtb
    try:
        img, before, _after = replace(base, repl, PART_SIZE)
    except BootfsError as e:
        raise SystemExit("mk-bootfs: 重打失败: %s" % e)
    mkdirs(args.out)
    with open(args.out, "wb") as f:
        f.write(img)

    # ---- 独立复析写出的字节
    raw = open(args.out, "rb").read()
    if len(raw) != PART_SIZE:
        problems.append("输出大小 %d != %d" % (len(raw), PART_SIZE))
    out = scan(raw)
    if [e["name"] for e in out] != [e["name"] for e in before]:
        problems.append("条目名/顺序变了")
    for e in out:
        if not (e["hdrCrcOk"] and e["dataCrcOk"]):
            problems.append("CRC 不对: %s (hdr=%s data=%s)"
                            % (e["name"], e["hdrCrcOk"], e["dataCrcOk"]))
    if raw[-4096:] != b"\x00" * 4096:
        problems.append("末尾 4096 B 不全为 0")
    untouched_ok = True
    for b_e, o_e in zip(before, out):
        if o_e["name"] in repl:
            continue
        if o_e["sha256"] != b_e["sha256"]:
            untouched_ok = False
            problems.append("未改条目 %s 的内容变了" % o_e["name"])
    first_changed = next(i for i, e in enumerate(before) if e["name"] in repl)
    offsets_prefix_ok = all(before[i]["entry"] == out[i]["entry"] and
                            before[i]["data"] == out[i]["data"]
                            for i in range(first_changed))
    if not offsets_prefix_ok:
        problems.append("首个替换条目之前的条目偏移变了")
    if dtb is not None:
        n = next(e for e in out if e["name"] == "96858.dtb")
        if raw[n["data"]:n["data"] + n["length"]] != dtb:
            problems.append("96858.dtb 字节 != 输入 DTB")
    last = out[-1]
    if last["name"] != "vmlinux.lz":
        problems.append("vmlinux.lz 不是最后一个条目")
    if raw[last["data"]:last["data"] + last["length"]] != klz:
        problems.append("vmlinux.lz 字节 != 输入文件")

    out_md5 = hashlib.md5(raw).hexdigest()
    if args.expect_md5 and out_md5 != args.expect_md5.lower():
        problems.append("产出 md5 %s != --expect-md5 %s" % (out_md5, args.expect_md5))

    used = len(pack([(e["name"], raw[e["data"]:e["data"] + e["length"]]) for e in out]))
    rep.update(
        out=args.out, out_size=len(raw), out_md5=out_md5,
        out_sha256=hashlib.sha256(raw).hexdigest(),
        kernel_lz=args.kernel_lz, kernel_lz_size=len(klz),
        kernel_lz_md5=hashlib.md5(klz).hexdigest(),
        la=hex(la), entry_count=len(out),
        entries=[dict(name=e["name"], entry=e["entry"], data=e["data"],
                      length=e["length"], sha256=e["sha256"][:16],
                      hdrCrcOk=e["hdrCrcOk"], dataCrcOk=e["dataCrcOk"])
                 for e in out],
        untouched_entries_identical=untouched_ok,
        offsets_prefix_identical=offsets_prefix_ok,
        dtb=dtb_rep,
        container_bytes_used=used, container_free_bytes=PART_SIZE - used,
        expect_md5=args.expect_md5 or None,
        notes=notes, problems=problems)
    rep["checks_all_ok"] = not problems
    rep["md5_matches_shipping"] = out_md5 == SHIPPING_MD5
    if args.json:
        mkdirs(args.json)
        with open(args.json, "w") as f:
            json.dump(rep, f, indent=1, ensure_ascii=False)

    print("=== bootfs ===")
    for k in ("base", "base_md5", "out", "out_size", "out_md5", "out_sha256",
              "kernel_lz_size", "kernel_lz_md5", "la", "entry_count",
              "untouched_entries_identical", "offsets_prefix_identical",
              "container_bytes_used", "container_free_bytes"):
        print("  %-28s %s" % (k, rep[k]))
    print("  dtb: %s（%d B，md5 %s，headroom %d B）"
          % (dtb_rep.get("source"), dtb_rep.get("size", 0),
             dtb_rep.get("md5"), dtb_rep.get("headroom_bytes", 0)))
    for e in rep["entries"]:
        print("    %-20s entry=%-8d data=%-8d len=%-8d %s"
              % (e["name"], e["entry"], e["data"], e["length"], e["sha256"]))
    for n_ in notes:
        print("  note: " + n_)
    if args.json:
        print("  报告: %s" % args.json)
    if problems:
        for p_ in problems:
            print("  ! " + p_)
        print("  结果: 失败（%d 项检查未通过）" % len(problems))
        return 1
    if rep["md5_matches_shipping"]:
        print("  结果: 通过 —— md5 与板上现役 bootfs（%s）逐字节一致" % SHIPPING_MD5)
    elif args.expect_md5:
        print("  结果: 通过 —— md5 == --expect-md5 %s" % args.expect_md5)
    else:
        print("  结果: 通过（未指定 --expect-md5；md5 与现役 %s %s）"
              % (SHIPPING_MD5, "一致" if rep["md5_matches_shipping"] else "不同"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
