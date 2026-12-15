#!/usr/bin/env python3
# mk-vmlinux-lz.py -- 把 raw arm64 Image 打成 CFE 能引导的 bootfs 条目
# vmlinux.lz（Broadcom 20 B 头 + LZMA_ALONE 流），并解压回来自证。
#
#   scripts/mk-vmlinux-lz.py --kernel arch/arm64/boot/Image --out vmlinux.lz
#   scripts/mk-vmlinux-lz.py --kernel Image --out vmlinux.lz --json lz.json
#
# 为什么要本脚本、而不是 hostTools/cmplzma：
#   cmplzma 吃的是 ELF（vmlinux），产出的 .lz 与板上 bootfs 里那份不是同一
#   编码路径；本脚本严格按 CFE 的解析规则产出「BRCM 20 B 头 + LZMA_ALONE」，
#   这是 4.1.45 这条 bootfs（p2/p6）里 vmlinux.lz 条目的实际格式。
#
# CFE 真值（SDK 的 cfe 树）：
#   board/bcm63xx_ram/src/dev_bcm63xx_emmc.c:3504-3600 emmc_boot_os_image()
#   board/bcm63xx_ram/include/bcm63xx_util.h:167-173    bcm_image_hdr_t
#   lzma/dcapi.c:10-52                                  decompressLZMA()
#
# 头部 = 5 个 little-endian u32（20 B，"new format"）：
#   +0  la          解压后镜像的加载地址
#   +4  entrypt     跳转地址（arm64 Image 的入口 == 它的基址）
#   +8  len         紧随其后的 LZMA 流长度
#   +12 magic       'BRCM'（LE u32 0x4D435242）；缺这个 magic 时头部只有 16 B
#   +16 len_uncomp  !=0 => LZ4；==0 => LZMA（本平台）
# 负载 = LZMA_ALONE 流：5 B 属性 + 8 B LE 未压缩长度 + LZMA1 数据。
# CFE 要求该长度字段的第 4..7 字节为 0（按 32 位长度解码），随后精确解出
# `origsize` 字节。Python 的 FORMAT_ALONE 写的是 0xFFFF_FFFF_FFFF_FFFF，
# 所以这里把长度字段就地改掉（长度字段不在任何 LZMA 校验覆盖范围内）。
#
# 负载必须是 **raw arm64 Image**（偏移 56 处有 "ARM\x64" magic，偏移 8 处是
# text_offset），不是 ELF，也不需要 mkimage/uImage 头 —— Broadcom 这 20 B
# 头就是 uImage 头的替代品。
#
# la（关键约束）：
#   * 缺省 0x80000 = 4.1.45 这个 Image 的 text_offset（CFE 把内核解到 512 KiB）。
#   * 板上的 4.1.45 bootfs（md5 a560d075…）用的就是 0x80000，本脚本缺省值即由
#     此而来；4.19 那条产线的 0x1800000（24 MiB）规则在这里不适用。
#   * 传统工具要求 la 按 2 MiB 对齐；本内核 0x80000 并不对齐，脚本允许，但会
#     打印提示（这是 4.1.45 的预期行为，不是错误）。
#   * la != Image 的 text_offset 时同样打印提示（CFE 会解到 la，内核入口按
#     text_offset 自洽，两者不一致通常意味着拿错了 Image）。
#
# 依赖：只用 Python 3 标准库（lzma/struct/hashlib/json/argparse），无外部工具。
# 产出是确定性的：同样的 Image + 同样的 la => 同样的 vmlinux.lz 字节
# （LZMA_ALONE 不含时间戳/文件名字段）。这也是 CI 能用 md5 断言 bootfs 的前提。
import argparse
import hashlib
import json
import lzma
import os
import struct
import sys

# 'BRCM' 的 little-endian u32
BRCM = 0x4D435242
# 板上 bootfs 里 vmlinux.lz 的 la；同时是 4.1.45 Image 的 text_offset
LA_DEFAULT = 0x80000
# LZMA1 字典大小：4 MiB（与板上那份一致；改它就会改压缩后的字节）
LZMA_DICT = 4 << 20
# arm64 Image 的固定特征
ARM64_MAGIC_OFF = 56
ARM64_MAGIC = b"ARMd"          # "ARM\x64"


def md5(b):
    return hashlib.md5(b).hexdigest()


def mkdirs(path):
    """给输出文件建父目录（CI 里 out/ 存在、build/ 不一定）。"""
    d = os.path.dirname(os.path.abspath(path))
    if d:
        os.makedirs(d, exist_ok=True)


def compress_alone(data):
    """把 data 压成 LZMA_ALONE 流，并把长度字段改写成 CFE 认可的形式。"""
    filters = [{"id": lzma.FILTER_LZMA1, "dict_size": LZMA_DICT, "preset": 6}]
    stream = bytearray(lzma.compress(data, format=lzma.FORMAT_ALONE, filters=filters))
    # LZMA_ALONE = props[5] + size[8]（LE）。liblzma 写 0xFFFF…FF 表示「未知」，
    # 而 CFE 是按 32 位长度去解的，必须写真实长度且高 32 位为 0。
    if stream[5:13] != b"\xff" * 8:
        got = struct.unpack_from("<Q", stream, 5)[0]
        if got != len(data):
            struct.pack_into("<Q", stream, 5, len(data))
    else:
        struct.pack_into("<Q", stream, 5, len(data))
    return bytes(stream)


def build(kernel, la):
    """Image -> (vmlinux.lz 字节, Image 头信息 dict)。"""
    if kernel[:4] == b"\x7fELF":
        sys.exit("mk-vmlinux-lz: kernel 是 ELF；CFE 要的是 raw arm64 Image")
    if len(kernel) < ARM64_MAGIC_OFF + 4 or kernel[ARM64_MAGIC_OFF:ARM64_MAGIC_OFF + 4] != ARM64_MAGIC:
        sys.exit("mk-vmlinux-lz: 偏移 56 没有 arm64 Image 的 \"ARM\\x64\" magic"
                 "（这不是 raw Image；ELF 请先 objcopy -O binary）")
    text_offset = struct.unpack_from("<Q", kernel, 8)[0]
    image_size = struct.unpack_from("<Q", kernel, 16)[0]
    if la % (2 << 20):
        print("注意: la 0x%x 不是 2 MiB 对齐 —— 4.1.45 的 la 就是 0x80000"
              "（Image 的 text_offset），这是预期值" % la)
    if text_offset and la != text_offset:
        print("注意: la 0x%x != Image 的 text_offset 0x%x"
              "（CFE 会解到 la；通常说明 --la 或 Image 拿错了）" % (la, text_offset))
    stream = compress_alone(kernel)
    hdr = struct.pack("<5I", la, la, len(stream), BRCM, 0)
    return hdr + stream, dict(kernel_size=len(kernel), kernel_md5=md5(kernel),
                              kernel_text_offset=text_offset,
                              kernel_image_size=image_size, la=la)


def verify(blob, kernel, la):
    """独立复析产出的字节：头部字段 + 解压比对，任何不符直接抛错。"""
    if len(blob) < 20:
        raise SystemExit("mk-vmlinux-lz: 产出的 blob 短于 20 B 头")
    la_g, ent_g, clen_g, magic_g, unc_g = struct.unpack("<5I", blob[:20])
    if magic_g != BRCM:
        raise SystemExit("mk-vmlinux-lz: bad magic 0x%08x" % magic_g)
    if la_g != la or ent_g != la:
        raise SystemExit("mk-vmlinux-lz: la/entry 0x%x/0x%x != 0x%x" % (la_g, ent_g, la))
    if unc_g != 0:
        raise SystemExit("mk-vmlinux-lz: len_uncomp=%d（LZMA 必须是 0）" % unc_g)
    if clen_g != len(blob) - 20:
        raise SystemExit("mk-vmlinux-lz: len 字段 %d != 负载 %d" % (clen_g, len(blob) - 20))
    stream = blob[20:]
    usize = struct.unpack_from("<Q", stream, 5)[0]
    if stream[9:13] != b"\x00\x00\x00\x00":
        raise SystemExit("mk-vmlinux-lz: LZMA 长度字段高 32 位必须为 0")
    if usize != len(kernel):
        raise SystemExit("mk-vmlinux-lz: 编码长度 %d != kernel %d" % (usize, len(kernel)))
    dec = lzma.decompress(stream, format=lzma.FORMAT_ALONE)
    if dec != kernel:
        raise SystemExit("mk-vmlinux-lz: 解压结果与输入 Image 不一致")
    return dict(la=la_g, entry=ent_g, comp_len=clen_g, uncomp=len(dec),
                lzma_props=stream[:5].hex(), lz_blob_md5=md5(blob))


def main():
    ap = argparse.ArgumentParser(
        prog="mk-vmlinux-lz.py",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="把 raw arm64 Image 打成 CFE bootfs 的 vmlinux.lz 条目"
                    "（BRCM 20 B 头 + LZMA_ALONE），并解压回来自证。",
        epilog="例：\n"
               "  scripts/mk-vmlinux-lz.py --kernel out/Image --out out/vmlinux.lz\n"
               "  scripts/mk-vmlinux-lz.py --kernel Image --out lz.bin --la 0x80000 \\\n"
               "      --json lz.json\n\n"
               "产出确定性：同一 Image + 同一 la => 同一字节（可被 CI md5 断言）。")
    ap.add_argument("--kernel", required=True, metavar="PATH",
                    help="raw arm64 Image（偏移 56 有 \"ARM\\x64\" magic；不是 vmlinux/ELF）")
    ap.add_argument("--out", required=True, metavar="PATH",
                    help="输出 vmlinux.lz 的路径")
    ap.add_argument("--la", default="0x%x" % LA_DEFAULT, metavar="ADDR",
                    help="解压后加载地址，接受 0x 前缀（缺省 0x%x = 4.1.45 Image 的"
                         " text_offset，也是板上 bootfs 的取值；允许非 2 MiB 对齐，"
                         "但会打印提示）" % LA_DEFAULT)
    ap.add_argument("--json", metavar="PATH",
                    help="可选：把报告写成 JSON（字段含 md5、大小、la、text_offset）")
    args = ap.parse_args()

    try:
        la = int(args.la, 0)
    except ValueError:
        ap.error("--la 不是合法整数: %r" % args.la)
    if la <= 0 or la >= (1 << 32):
        ap.error("--la 超出 u32 范围: %s" % args.la)

    with open(args.kernel, "rb") as f:
        kernel = f.read()
    blob, rep = build(kernel, la)
    rep.update(verify(blob, kernel, la))
    mkdirs(args.out)
    with open(args.out, "wb") as f:
        f.write(blob)

    rep.update(blob_size=len(blob), out=args.out, kernel=args.kernel)
    print("=== vmlinux.lz ===")
    for k in ("kernel", "out", "kernel_size", "kernel_md5", "blob_size",
              "lz_blob_md5", "la", "entry", "comp_len", "uncomp",
              "kernel_text_offset", "kernel_image_size", "lzma_props"):
        v = rep[k]
        print("  %-20s %s" % (k, hex(v) if isinstance(v, int) and k in
                              ("la", "entry", "kernel_text_offset",
                               "kernel_image_size") else v))
    print("  解压回读自证: 通过（逐字节等于输入 Image）")
    if args.json:
        mkdirs(args.json)
        with open(args.json, "w") as f:
            json.dump(rep, f, indent=1)
        print("  报告: %s" % args.json)
    return 0


if __name__ == "__main__":
    sys.exit(main())
