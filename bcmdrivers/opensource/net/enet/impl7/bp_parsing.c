/*
   Copyright (c) 2015 Broadcom Corporation
   All Rights Reserved

    <:label-BRCM:2015:DUAL/GPL:standard

    Unless you and Broadcom execute a separate written software license
    agreement governing use of this software, this software is licensed
    to you under the terms of the GNU General Public License version 2
    (the "GPL"), available at http://www.broadcom.com/licenses/GPLv2.php,
    with the following added to such license:

       As a special exception, the copyright holders of this software give
       you permission to link this software with independent modules, and
       to copy and distribute the resulting executable under terms of your
       choice, provided that you also meet, for each linked independent
       module, the terms and conditions of the license of that module.
       An independent module is a module which is not derived from this
       software.  The special exception does not apply to any modifications
       of the software.

    Not withstanding the above, under no circumstances may you combine
    this software in any way with any other Broadcom software provided
    under a license other than the GPL, without Broadcom's express prior
    written consent.

:>
*/

/*
 *  Created on: Dec 2015
 *      Author: yuval.raviv@broadcom.com
 */

#include "bp_parsing.h"
#include "enet_dbg.h"
#include "phy_drv.h"
#include "mac_drv.h"
#include "phy_bp_parsing.h"
#include "boardparms.h"
#include "drivers/bcm_chip_arch.c"
#include <crossbar_dev.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include "bgw_lport_phy_parse.h"

#define SWITCH_UNIT_ROOT 0
#define SWITCH_UNIT_EXTERNAL 1

/*---------------------------------------------------------------------------
 * BGW320-505 2.5G LAN口 (port4 / eth4) 外部 NBASE-T PHY 强制 attach
 *
 * 本板 port4 = LPORT + 外部 NBASE-T PHY (MDIO addr 30, XFI/10G host 侧)。
 * 板参里这个口写成 MAC_IF_XGAE_SERDES (boardparms.c 里 g_bcm968580xsv 的
 * 第一条 bp_ulPhyId4 = 0x07000000)，而本 SDK 的 6858 映射
 * (shared/opensource/drv/phys/phy_bp_parsing_6858.c 的 bp_parse_phy_type /
 * bp_parse_mac_priv) 没有 XGAE_SERDES/QSGMII 的 case，于是：
 *   - bp_parse_phy_dev() -> PHY_TYPE_UNKNOWN -> 返回 NULL，端口没有 PHY；
 *   - bp_parse_mac_priv() -> PORT_UNAVAIL，LPORT mux 没设。
 * 结果 eth4 是空壳 (carrier 常 on、没有 phydev、speed EINVAL)。
 *
 * 这个参数在 bp_parse_port() 里把该口的 phy_id 合成成
 * MAC_IF_{XFI,HSGMII,SGMII} | PHY_EXTERNAL | addr，之后全部走 SDK 既有代码:
 * PHY_TYPE_EXT3 (外部 BCM8486x/8488x, clause45)、BUS_TYPE_6858_LPORT、
 * LPORT mux=PORT_XFI/HSGMII/SGMII、merlin serdes lane init、
 * 10G TX disable GPIO 处理、EXT3 固件下载。
 *
 * 默认不传 = 完全不 arm (bgw_lport_phy_port = -1)，行为与原来逐字节一致。
 * 用法:
 *   insmod bcm_enet.ko bgw_lport_phy=4:30:xfi
 *   insmod bcm_enet.ko bgw_lport_phy=4:30:hsgmii      (host 侧 2.5G, 备选)
 *   insmod bcm_enet.ko bgw_lport_phy=4:30:xfi:2500    (可选速率上限)
 *   insmod bcm_enet.ko bgw_lport_phy=4:30:xfi:c45     (第109版诊断: phy 驱动加载后
 *       用 clause-45 直接探一次 addr30 devad1 regad2/3, 并与 c22 对照)
 *-------------------------------------------------------------------------*/
/* #115: Blackfin start-sequence bisect knobs live in vmlinux (phy_drv_ext3.c)
 * and are EXPORT_SYMBOL'd; expose them as module parameters of this module so
 * they can be set with insmod on a board whose kernel cmdline is fixed.
 *   insmod bcm_enet.ko bgw_bf_start=0      (skip start, baseline)
 *   insmod bcm_enet.ko bgw_bf_start=N      (only the first N start writes, 1..9)
 *   insmod bcm_enet.ko bgw_bf_tgt=30       (send "global" start writes to PHY 0x1e)
 *   insmod bcm_enet.ko bgw_bf_delay_ms=200 (delay before the verify poll, ms)
 */
extern int bgw_bf_start;
extern int bgw_bf_tgt;
extern int bgw_bf_delay_ms;
module_param_named(bgw_bf_start, bgw_bf_start, int, 0644);
MODULE_PARM_DESC(bgw_bf_start, "Blackfin firmware start bisect: -1=all, 0=skip start, N=first N writes");
module_param_named(bgw_bf_tgt, bgw_bf_tgt, int, 0644);
MODULE_PARM_DESC(bgw_bf_tgt, "PHY address for the non per-PHY (global) Blackfin start writes; default 0");
module_param_named(bgw_bf_delay_ms, bgw_bf_delay_ms, int, 0644);
/* #116: c45 -> local (PMI) switch after the 0x4117 = 0xf001 write, and the new
 * local-register "running" criterion.
 *   insmod bcm_enet.ko ... bgw_bf_local=0        (keep everything on c45, old behaviour)
 *   insmod bcm_enet.ko ... bgw_bf_local_dev=1    (try another PMI device_type)
 *   insmod bcm_enet.ko ... bgw_bf_vrun=1|2       (alternate running criteria)
 */
extern int bgw_bf_local;
extern int bgw_bf_local_dev;
extern int bgw_bf_port;
extern int bgw_bf_vrun;
module_param_named(bgw_bf_local, bgw_bf_local, int, 0644);
MODULE_PARM_DESC(bgw_bf_local, "1=writes after start step 3 go via LPORT local PMI, 0=all c45");
module_param_named(bgw_bf_local_dev, bgw_bf_local_dev, int, 0644);
MODULE_PARM_DESC(bgw_bf_local_dev, "device_type used on the local PMI path (default 0x1e)");
module_param_named(bgw_bf_port, bgw_bf_port, int, 0644);
MODULE_PARM_DESC(bgw_bf_port, "LPORT port used for the local PMI path (default 4)");
module_param_named(bgw_bf_vrun, bgw_bf_vrun, int, 0644);
extern int lport_serdes_trace;
module_param_named(lport_serdes_trace, lport_serdes_trace, int, 0644);
extern int bgw_bf_reopen;
extern int bgw_bf_order;
module_param_named(bgw_bf_reopen, bgw_bf_reopen, int, 0644);
MODULE_PARM_DESC(bgw_bf_reopen, "0=off, 1=re-write 0x4117=0xf003 after start, 2=0xf005, 3=late 0xf003");
module_param_named(bgw_bf_order, bgw_bf_order, int, 0644);
/* #147 */
extern int bgw_bf_mb_dev;
module_param_named(bgw_bf_mb_dev, bgw_bf_mb_dev, int, 0644);
MODULE_PARM_DESC(bgw_bf_mb_dev, "devad for mailbox regs a81a/a819/a81b/a81c/a817/a010: 1 (default, vendor) or 30");
extern int bgw_bf_halt_set;
module_param_named(bgw_bf_halt_set, bgw_bf_halt_set, int, 0644);
/* #149: MDIO C45 write path A/B (see work/mdio45-diff.md) */
extern int bgw_mdio_mode;
module_param_named(bgw_mdio_mode, bgw_mdio_mode, int, 0644);
/* BGW: LPORT MDIO transaction timeout + self-heal.  The variables live in
 * shared/opensource/drv/lport/lport_mdio.c (built into vmlinux); registering
 * the params here puts the knobs under /sys/module/bcm_enet/parameters/.
 * See work/mdio-harden/README.md. */
extern int bgw_mdio_timeout_ms;
extern int bgw_mdio_recover;
extern int bgw_mdio_busy_reset;
module_param_named(bgw_mdio_timeout_ms, bgw_mdio_timeout_ms, int, 0644);
MODULE_PARM_DESC(bgw_mdio_timeout_ms, "LPORT MDIO completion timeout in ms; 0 = original code path");
module_param_named(bgw_mdio_recover, bgw_mdio_recover, int, 0644);
MODULE_PARM_DESC(bgw_mdio_recover, "1 = one self-heal retry (block re-arm + resend) after a completion timeout");
module_param_named(bgw_mdio_busy_reset, bgw_mdio_busy_reset, int, 0644);
MODULE_PARM_DESC(bgw_mdio_busy_reset, "consecutive busy/fail MDIO transactions before a block re-arm; 0 = off");
/* #157 */
extern int bgw_phy_vendor;
module_param_named(bgw_phy_vendor, bgw_phy_vendor, int, 0644);
MODULE_PARM_DESC(bgw_phy_vendor, "1=vendor-clean (no MDIO/PHY self tests, vendor load_5499x), 0=keep diagnostics");
/* #151 */
extern int bgw_bf_upaddr_each;
module_param_named(bgw_bf_upaddr_each, bgw_bf_upaddr_each, int, 0644);
/* #154 */
extern int bgw_bf_401x;
module_param_named(bgw_bf_401x, bgw_bf_401x, int, 0644);
MODULE_PARM_DESC(bgw_bf_401x, "1=run vendor 0x401a/0x401c enable writes before the halt leg, 0=skip");
MODULE_PARM_DESC(bgw_bf_upaddr_each, "0=vendor (offset written once), 1=rewrite a81a/a819 before every word");
MODULE_PARM_DESC(bgw_mdio_mode, "0=current (fail_clear+preload+arm), 1=vendor single write per phase");
MODULE_PARM_DESC(bgw_bf_halt_set, "0=load_5499x halt (4110/418c/4188), 1=add 4181/4186 set, 2=both");
extern int bgw_bf_trigger;
extern int bgw_bf_rdcmd;
module_param_named(bgw_bf_trigger, bgw_bf_trigger, int, 0644);
MODULE_PARM_DESC(bgw_bf_trigger, "value of the last 0x4117 write: 0xf001 (default) / 0xf000 / 0xf011 / 0xf003");
module_param_named(bgw_bf_rdcmd, bgw_bf_rdcmd, int, 0644);
extern int bgw_bf_upaddr;
extern int bgw_bf_bcast;
extern int bgw_bf_endian;
module_param_named(bgw_bf_upaddr, bgw_bf_upaddr, int, 0644);
MODULE_PARM_DESC(bgw_bf_upaddr, "PHY address for the firmware upload word writes (vendor: 0, try 30)");
module_param_named(bgw_bf_bcast, bgw_bf_bcast, int, 0644);
MODULE_PARM_DESC(bgw_bf_bcast, "1=open the broadcast window before halt (0x4117=0xf003, 0x4107=0x0401)");
module_param_named(bgw_bf_endian, bgw_bf_endian, int, 0644);
extern int bgw_bf_upaddr_mode;
module_param_named(bgw_bf_upaddr_mode, bgw_bf_upaddr_mode, int, 0644);
extern int bgw_bf_orderv;
module_param_named(bgw_bf_orderv, bgw_bf_orderv, int, 0644);
extern int bgw_bf_skip;
module_param_named(bgw_bf_skip, bgw_bf_skip, int, 0644);
MODULE_PARM_DESC(bgw_bf_skip, "stop after the n-th instrumented write and report PHY ID there (0 = run all)");
extern int bgw_bf_skip_upload;
module_param_named(bgw_bf_skip_upload, bgw_bf_skip_upload, int, 0644);
MODULE_PARM_DESC(bgw_bf_skip_upload, "1 = halt (+mailbox) only, no firmware upload, no start");
extern int bgw_bf_up_cmd;
module_param_named(bgw_bf_up_cmd, bgw_bf_up_cmd, int, 0644);
MODULE_PARM_DESC(bgw_bf_up_cmd, "upload command written to 0xa817 (vendor 0x38; try 0x30 / 0x34)");
extern int bgw_bf_up_first;
module_param_named(bgw_bf_up_first, bgw_bf_up_first, int, 0644);
extern int bgw_bf_mode;
module_param_named(bgw_bf_mode, bgw_bf_mode, int, 0644);
extern int bgw_bf_skipreset;
module_param_named(bgw_bf_skipreset, bgw_bf_skipreset, int, 0644);
extern int bgw_bf_reset_addr;
module_param_named(bgw_bf_reset_addr, bgw_bf_reset_addr, int, 0644);
extern int bgw_bf_release;
module_param_named(bgw_bf_release, bgw_bf_release, int, 0644);
MODULE_PARM_DESC(bgw_bf_release, "value written to 0x01:0x0000 in the start sequence: 0x8000 (vendor, default) | 0x0000 | 0x2040");
MODULE_PARM_DESC(bgw_bf_reset_addr, "addr for the two global start writes (0x8003/0x0000): 0 = vendor broadcast (default), 30 = real PHY");
MODULE_PARM_DESC(bgw_bf_skipreset, "1 = do not soft-reset the ext3 PHY (keeps a CFE-provisioned BCM54991L running)");
MODULE_PARM_DESC(bgw_bf_mode, "override host MII type: 0=keep (XFI), 1=XFI, 2=HSGMII, 3=SGMII");
MODULE_PARM_DESC(bgw_bf_up_first, "1 = write only the first upload word, report ID, then stop");
MODULE_PARM_DESC(bgw_bf_orderv, "0 = vendor order, 1 = re-write 0x4107/0x4186 as the last writes before the trigger");
MODULE_PARM_DESC(bgw_bf_upaddr_mode, "upload channel: 0=vendor addr0+dev0x01, 1=PHY addr+dev0x01, 2=PHY addr+dev0x1e");
extern int lport_mdio_preload;
extern int lport_mdio_datashift;
module_param_named(bgw_bf_preload, lport_mdio_preload, int, 0644);
MODULE_PARM_DESC(bgw_bf_preload, "1 (default) = latch CMD.DATA with START_BUSY=0 before arming (4.1.45 driver bug workaround)");
module_param_named(bgw_bf_datashift, lport_mdio_datashift, int, 0644);
extern int lport_mdio_dataoff;
module_param_named(bgw_bf_dataoff, lport_mdio_dataoff, int, 0644);
extern int bgw_lport_phy_init;
module_param_named(bgw_lport_phy_init, bgw_lport_phy_init, int, 0644);
MODULE_PARM_DESC(bgw_lport_phy_init, "0 (default) = path A: assume bootloader provisioned the PHY, skip ext3 init; 1 = path B: full ext3 sequence");
extern int bgw_bf_upmode;
module_param_named(bgw_bf_upmode, bgw_bf_upmode, int, 0644);
extern int bgw_bf_maskscan;
module_param_named(bgw_bf_maskscan, bgw_bf_maskscan, int, 0644);
extern int bgw_bf_dp_hi;
extern int bgw_bf_dp_lo;
module_param_named(bgw_bf_dp_hi, bgw_bf_dp_hi, int, 0644);
MODULE_PARM_DESC(bgw_bf_dp_hi, "hi 16-bit data port for the Blackfin upload (default 0x4192; try 0x4194/0x4196/0x4198)");
module_param_named(bgw_bf_dp_lo, bgw_bf_dp_lo, int, 0644);
int bgw_lport_force = 0;
module_param_named(bgw_lport_force, bgw_lport_force, int, 0644);
extern int bgw_bf_c45test;
module_param_named(bgw_bf_c45test, bgw_bf_c45test, int, 0644);
MODULE_PARM_DESC(bgw_bf_c45test, "1 (default) = clause-45 write-capability matrix (8 regs x addr{30,0} x devad{0x01,0x1e})");
MODULE_PARM_DESC(bgw_lport_force, "1 = keep port4 even if its PHY subsystem failed (register eth4 anyway)");
MODULE_PARM_DESC(bgw_bf_dp_lo, "lo 16-bit data port for the Blackfin upload (default 0x4190; paire with bgw_bf_dp_hi)");
MODULE_PARM_DESC(bgw_bf_maskscan, "1 (default) = walking-1/0 mask scan of 0x4180/0x4182 + windows 0x4188..0x41fe and 0x8000..0x800e");
MODULE_PARM_DESC(bgw_bf_upmode, "0 = mailbox a81c/a81b (vendor); 1 (default) = data ports 0x4182(hi)/0x4180(lo)");
MODULE_PARM_DESC(bgw_bf_dataoff, "-1 (default) = auto-probe the MDIO block for a hidden DATA register, >=0 = force that offset");
MODULE_PARM_DESC(bgw_bf_datashift, "0 (default) = payload in CMD[15:0]; 16 = payload in CMD[31:16]");
MODULE_PARM_DESC(bgw_bf_endian, "0=a81c(hi) then a81b(lo) (vendor), 1=swapped");
MODULE_PARM_DESC(bgw_bf_rdcmd, "mailbox read command written to 0xa817 for firmware read-back (default 0x0030)");
MODULE_PARM_DESC(bgw_bf_order, "0=vendor order, 1=mailbox first + 0x4117 as start trigger last");
MODULE_PARM_DESC(lport_serdes_trace, "1=print every local PMI access (port/lane/dev/off/rc/val)");
MODULE_PARM_DESC(bgw_bf_vrun, "running criterion: 0=0x400d CRC field, 1=0xa817 bit0, 2=0x4117==0xf001");
MODULE_PARM_DESC(bgw_bf_delay_ms, "Delay in ms between the last Blackfin start write and the verify poll");

static char *bgw_lport_phy;
module_param(bgw_lport_phy, charp, 0644);
MODULE_PARM_DESC(bgw_lport_phy,
    "force a PHY onto a port that board params leave unmanaged: "
    "port:mdio_addr:xfi|hsgmii|sgmii[:max_mbps]");

static int      bgw_lport_phy_port = -1;    /* -1 = 未 arm */
static uint32_t bgw_lport_phy_id;           /* 合成后的 EMAC phy_id */
static int      bgw_lport_phy_max_rate;     /* 可选 portMaxRate (Mbps) */
static int      bgw_lport_phy_addr;         /* MDIO 地址 (诊断用) */
static int      bgw_lport_phy_c45;          /* 参数第 4 段为 "c45" */

/* 已在 vmlinux 里 EXPORT_SYMBOL 的 LPORT MDIO 访问 (shared/opensource/drv/lport) */
extern int lport_mdio45_rd(uint16_t phyid, uint16_t devid, uint16_t addr, uint16_t *data);
extern int lport_mdio22_rd(uint16_t phyid, uint16_t addr, uint16_t *data);

#define BGW_LPORT_PHY_ADDR_M    0x1f

static const char *__init bgw_lport_phy_intf_str(uint32_t phy_id)
{
    switch (phy_id & MAC_IFACE)
    {
    case MAC_IF_XFI:            return "XFI/NBASE-T";
    case MAC_IF_HSGMII:         return "HSGMII/NBASE-T";
    case MAC_IF_SGMII:          return "SGMII";
    case MAC_IF_XGAE_SERDES:    return "XGAE_SERDES";
    case MAC_IF_QSGMII:         return "QSGMII/CL45GPHY";
    default:                    return "unknown";
    }
}

static void __init bgw_lport_phy_setup(void)
{
    bgw_lport_phy_cfg_t cfg;
    const char *err = bgw_lport_phy;
    uint32_t intf;

    if (!bgw_lport_phy || !bgw_lport_phy[0])
        return;

    /* 手工解析，不用 sscanf: 4.1 的 vsscanf 对 "%7[^:]" 处理与 glibc 不同，
     * 板上实测恒失败。见 bgw_lport_phy_parse.h。
     */
    if (bgw_lport_phy_parse(bgw_lport_phy, &cfg, &err) != 0)
    {
        enet_err("bgw_lport_phy: parse failed at '%s' "
                 "(want port:mdio_addr:xfi|hsgmii|sgmii[:max_mbps])\n",
                 (err && err[0]) ? err : bgw_lport_phy);
        return;
    }

    if (cfg.port >= BP_MAX_SWITCH_PORTS)
    {
        enet_err("bgw_lport_phy: port %d out of range (0..%d)\n",
                 cfg.port, BP_MAX_SWITCH_PORTS - 1);
        return;
    }

    switch (cfg.intf)
    {
    case BGW_LPORT_INTF_XFI:    intf = MAC_IF_XFI;    break;
    case BGW_LPORT_INTF_HSGMII: intf = MAC_IF_HSGMII; break;
    case BGW_LPORT_INTF_SGMII:  intf = MAC_IF_SGMII;  break;
    default:
        enet_err("bgw_lport_phy: intf %d not mapped\n", cfg.intf);
        return;
    }

    bgw_lport_phy_port     = cfg.port;
    bgw_lport_phy_id       = intf | PHY_EXTERNAL | (uint32_t)cfg.addr;
    bgw_lport_phy_max_rate = cfg.max_mbps;
    bgw_lport_phy_addr     = cfg.addr;
    bgw_lport_phy_c45      = cfg.c45;

    enet_err("bgw_lport_phy: armed port %d addr %d intf %s max %d c45=%d (phy_id=0x%08x)\n",
             cfg.port, cfg.addr, bgw_lport_phy_intf_str(bgw_lport_phy_id),
             cfg.max_mbps, cfg.c45, bgw_lport_phy_id);
}

/*
 * #109 诊断: 只在参数第 4 段写了 "c45" 时调用 (由 bcm_enet_init() 在
 * phy_drivers_init() 之后调用，此时 LPORT MDIO 已由 lport_init_driver() 初始化)。
 * 干两件事: 用 clause-45 读 8488x 的 PHY ID1/ID2，再用 clause-22 读同地址做对照。
 * 真正的逐字段打印 (devad/regad/cmd/data) 由 vmlinux 里 lport_mdio.c 的
 * MDIO-DBG 完成; 这里给出"参数路径能不能读到 PHY"的结论行。
 */
void bgw_lport_phy_probe(void)
{
    uint16_t id1 = 0, id2 = 0, v1 = 0, v2 = 0;
    int rc45a, rc45b, rc22a, rc22b;

    if (!bgw_lport_phy_c45 || bgw_lport_phy_port < 0)
        return;

    rc45a = lport_mdio45_rd((uint16_t)bgw_lport_phy_addr, 0x01, 0x0002, &id1);
    rc45b = lport_mdio45_rd((uint16_t)bgw_lport_phy_addr, 0x01, 0x0003, &id2);
    rc22a = lport_mdio22_rd((uint16_t)bgw_lport_phy_addr, 0x0002, &v1);
    rc22b = lport_mdio22_rd((uint16_t)bgw_lport_phy_addr, 0x0003, &v2);

    enet_err("bgw_lport_phy: C45 probe addr=%d devad=1 regad=2 rc=%d id1=0x%04x, "
             "regad=3 rc=%d id2=0x%04x | C22 reg=2 rc=%d 0x%04x, reg=3 rc=%d 0x%04x -> %s\n",
             bgw_lport_phy_addr, rc45a, id1, rc45b, id2, rc22a, v1, rc22b, v2,
             (!rc45a && !rc45b && id1 && id1 != 0xffff) ? "C45 ID READ OK" :
             (!rc22a && !rc22b && v1 && v1 != 0xffff) ? "C22 ID READ OK (c45 not)" :
             "NO PHY RESPONSE on either clause");
}

static int __init bp_parse_port(enetx_port_t *sw, const ETHERNET_MAC_INFO *emac_info, uint32_t port, uint32_t unit);

extern int unit_port_oam_idx_array[BP_MAX_ENET_MACS][COMPAT_MAX_SWITCH_PORTS];
static int __init bp_parse_port_cap(const ETHERNET_MAC_INFO *emac_info, uint32_t unit, uint32_t port, enetx_port_t *p)
{
    int port_flags = emac_info->sw.port_flags[port];
    int port_cap = -1;
    static char *cap2string[PORT_CAP_MAX] = 
                    {[PORT_CAP_NONE]="", 
                     [PORT_CAP_MGMT]="", 
                     [PORT_CAP_LAN_WAN]="LAN/WAN", 
                     [PORT_CAP_LAN_ONLY]="LAN Only", 
                     [PORT_CAP_WAN_ONLY]="WAN Only", 
                     [PORT_CAP_WAN_PREFERRED]="WAN Preferred"};

    if (port_flags & PORT_FLAG_MGMT)
        return PORT_CAP_MGMT;

    switch (port_flags & PORT_FLAG_LANWAN_M)
    {
        case PORT_FLAG_WAN_ONLY:
            if (chip_arch_lan_only_portmap[unit] & (1<<port))
                enet_err("ERROR: ****** Conflict WAN Only Defined on Switch %d, port %d:\n", unit, port);
            else
                port_cap = PORT_CAP_WAN_ONLY;
            break;
        case PORT_FLAG_WAN_PREFERRED:
            if ((chip_arch_lan_only_portmap[unit] & (1<<port)) ||
                    (chip_arch_wan_only_portmap[unit] & (1<<port)))
                enet_err("ERROR: ****** Conflict WAN Prefered Defined on Switch %d, port %d:\n", unit, port);
            else
                port_cap = PORT_CAP_WAN_PREFERRED;
            break;
        case PORT_FLAG_LAN_ONLY:
            if (chip_arch_lan_only_portmap[unit] & (1<<port))
                enet_err("ERROR: ****** Conflict LAN Only Defined on Switch %d, port %d:\n", unit, port);
            else
                port_cap = PORT_CAP_LAN_ONLY;
            break;
        default:
            break;
    }

    if (port_cap == -1)
    {
        if (chip_arch_lan_only_portmap[unit] & (1<<port))
            port_cap = PORT_CAP_LAN_ONLY;
        else if (chip_arch_wan_only_portmap[unit] & (1<<port))
            port_cap = PORT_CAP_WAN_ONLY;
        else if (chip_arch_wan_pref_portmap[unit] & (1<<port))
            port_cap = PORT_CAP_WAN_PREFERRED;
        else
            port_cap = PORT_CAP_LAN_WAN;
    }

    enet_dbg("Unit %d, Port %d, %s LAN/WAN Capability: %s\n", unit, port, p->dev->name, cap2string[port_cap]);
    return port_cap;
}

static enetx_port_t __init *bp_parse_attached_port(enetx_port_t *sw, int sid, const char *dev_name, uint32_t port)
{
    enetx_port_t *p;
    port_info_t port_info =
    {
        .port = sid,
    };

    if (!(p = port_create(&port_info, sw)))
    {
        enet_err("Failed to create g9991 port: port=%d sid=%d\n", port, sid);
        return NULL;
    }

    p->has_interface = 1;
    p->p.port_cap = PORT_CAP_LAN_ONLY;

    if (dev_name)
        strncpy(p->name, dev_name, IFNAMSIZ);
    else
        snprintf(p->name, IFNAMSIZ, "sid%d", sid);

    enet_dbg("Created g9991 port: name=%s port=%d sid=%d\n", dev_name, port, sid);

    /* Add translation arry - port-> unit,port */
    unit_port_array[0][sid] = p;
    enet_dbg("backward compat unit %d port %d -> %s\n", 0, sid, p->obj_name);
    /* keep backword compatible oam_idx mapping */
    unit_port_oam_idx_array[0][sid] = sid;
    enet_dbg("backward oam unit %d port %d -> %d\n", 0, sid, unit_port_oam_idx_array[0][sid]);

    return p;
}

static enetx_port_t *__init bp_create_sw(port_type_t type, char *name, enetx_port_t *parent_port)
{
    enetx_port_t *sw;

    if (!(sw = sw_create(type, parent_port)))
        return NULL;

    if (name)
    {
        sw->has_interface = 1;
        strncpy(sw->name, name, IFNAMSIZ);
    }

    return sw;
}

static int __init bp_parse_attached(enetx_port_t *parent_port, uint32_t port)
{
    int i;
    enetx_port_t *sw;
    BP_ATTACHED_INFO bp_attached_info;

    if (BpGetAttachedInfo(port, &bp_attached_info))
    {
        enet_err("Failed to get attached ports for port %d\n", port);
        return -1;
    }

    sw = bp_create_sw(PORT_TYPE_G9991_SW, NULL, parent_port);
    if (!sw)
        return -1;

    for (i = 0; i < BP_MAX_ATTACHED_PORTS; i++)
    {
        if (!(bp_attached_info.port_map & 1<<i))
            continue;

        if (!bp_parse_attached_port(sw, bp_attached_info.ports[i], bp_attached_info.devnames[i], port))
            return -1;
    }

    return 0;
}

static int __init bp_parse_unit(enetx_port_t *parent_port, int unit)
{
    ETHERNET_MAC_INFO *emac_info;
    port_type_t type;
    char *ifname = NULL;
    uint32_t port;
    enetx_port_t *sw;

    if ((emac_info = (ETHERNET_MAC_INFO *)BpGetEthernetMacInfoArrayPtr()) == NULL)
    {
        enet_err("Error reading Ethernet MAC info from board params\n");
        return -1;
    }

    switch (emac_info[unit].ucPhyType)
    {
        case BP_ENET_INTERNAL_PHY:
            type = PORT_TYPE_RUNNER_SW;
            ifname = "bcmsw";
            break;
        case BP_ENET_NO_PHY:
            /* note: DSL chips with runner use BP_ENET_NO_PHY as PhyType */
            type = PORT_TYPE_RUNNER_SW;
            ifname = "bcmsw";
            break;
        case BP_ENET_EXTERNAL_SWITCH:
#ifdef SF2_DEVICE
            /* DSL Star Fighter 2 external switch */
            type = PORT_TYPE_SF2_SW;
            break;
#endif
        case BP_ENET_SWITCH_VIA_INTERNAL_PHY:
            /* XXX No one uses this type */
        default:
            enet_err("cannot find sw object match for boardparms unit type %d\n", emac_info[unit].ucPhyType);
            return -1;
    }

    sw = bp_create_sw(type, ifname, parent_port);
    if (unit == SWITCH_UNIT_ROOT)
        root_sw = sw;

    if (!sw)
        return -1;

    for (port = 0; port < BP_MAX_SWITCH_PORTS; port++)
    {
        if (!(emac_info[unit].sw.port_map & (1<<port)))
            continue;

        if (bp_parse_port(sw, &emac_info[unit], port, unit))
            return -1;
    }

    return 0;
}

void bp_copy_port_info(const ETHERNET_MAC_INFO *emac_info, uint32_t port, EMAC_PORT_INFO *port_info)
{
    port_info->switch_port  = port;
    port_info->phy_id       = emac_info->sw.phy_id[port];
    port_info->phy_id_ext   = emac_info->sw.phy_id_ext[port];
    port_info->phyconn      = emac_info->sw.phyconn[port];
    port_info->phy_devName  = emac_info->sw.phy_devName[port];
    memcpy(&(port_info->ledInfo), &(emac_info->sw.ledInfo[port]), sizeof(port_info->ledInfo));
    port_info->phyinit      = emac_info->sw.phyinit[port];
    port_info->port_flags   = emac_info->sw.port_flags[port];
    port_info->phyReset     = emac_info->sw.phyReset[port];
    port_info->oamIndex     = emac_info->sw.oamIndex[port];
    port_info->portMaxRate  = emac_info->sw.portMaxRate[port];
}

int bp_parse_crossbar_phy_devs(ETHERNET_MAC_INFO *emac_info, uint32_t unit, uint32_t port, enetx_port_t *p, phy_dev_t *phy_dev_crossbar)
{
    int i;
    phy_dev_t *phy_dev = NULL;
    
    for (i = BP_MAX_CROSSBAR_EXT_PORTS-1; i >= 0; i--)
    {
        EMAC_PORT_INFO port_info;
        
        if (emac_info->sw.crossbar[i].switch_port != port)
            continue;

        /* copy crossbar info to port */
        port_info = emac_info->sw.crossbar[i];

        if ((phy_dev = bp_parse_phy_dev(&port_info)) == NULL)
        {
            enet_err("Failed to create crossbar phy devices: unit=%d port=%d cbe=%d\n", unit, port, i);
            return -1;
        }
        
        crossbar_phy_add(phy_dev_crossbar, phy_dev, i /* external_endpoint */);
        bp_parse_cascade_phy(&port_info, phy_dev);

        if (phy_dev->cascade_next)
            enet_dbgv("cascaded phyId=%x (%s) %pK",phy_dev->cascade_next->addr, phy_dev->cascade_next->phy_drv->name, phy_dev->cascade_next);
    }

    return 0;
}

static int __init bp_parse_port(enetx_port_t *sw, const ETHERNET_MAC_INFO *emac_info, uint32_t port, uint32_t unit)
{
    enetx_port_t *p;
    int port_flags = emac_info->sw.port_flags[port];
#if !defined(DSL_RUNNER_DEVICE)
    int is_wan_only = port_flags & PORT_FLAG_WAN_ONLY ? 1 : 0;
#endif
    int is_attached = port_flags & PORT_FLAG_ATTACHED ? 1 : 0;
    char *dev_name = emac_info->sw.phy_devName[port];
    int ext_switch = IsPortConnectedToExternalSwitch(emac_info->sw.phy_id[port]);
    int is_management = port_flags & PORT_FLAG_MGMT ? 1 : 0;
    int oam_idx = emac_info->sw.oamIndex[port];
    port_info_t port_info =
    {
        .port = port,
        .is_management = is_management,
        .is_attached = is_attached,
#if !defined(DSL_RUNNER_DEVICE)
        .is_detect = is_wan_only, /* Not equivalent in DSL platform. XXX: Should add detect flag to boardparms */
#endif
    };

    oam_idx = oam_idx; /* Satisfy compiler warning */

    p = port_create(&port_info, sw);

    // port in board param is not being used, move to next
    if (port_info.is_undef)
        return 0;

    if (!p)
    {
        enet_err("Failed to create unit %d port %d\n", unit, port);
        return -1;
    }

    {
        EMAC_PORT_INFO port_info = {};
        int cb = emac_info->sw.phy_id[port]; // workaround for testing
        
        bp_copy_port_info(emac_info, port, &port_info);

        if (bgw_lport_phy_port >= 0 && (int)port == bgw_lport_phy_port)
        {
            /* forced override; the saved "cb" above is restored at the end of
             * this block, so board params stay untouched globally.
             */
            ((ETHERNET_MAC_INFO *)emac_info)->sw.phy_id[port] = bgw_lport_phy_id;
            port_info.phy_id = bgw_lport_phy_id;
            if (bgw_lport_phy_max_rate)
                port_info.portMaxRate = bgw_lport_phy_max_rate;
            enet_err("port_%d:%d forced PHY addr %u (%s)\n", unit, port,
                     bgw_lport_phy_id & BGW_LPORT_PHY_ADDR_M,
                     bgw_lport_phy_intf_str(bgw_lport_phy_id));
        }
        else if (bgw_lport_phy_port < 0 &&
                 (((emac_info->sw.phy_id[port] & MAC_IFACE) == MAC_IF_XGAE_SERDES) ||
                  ((emac_info->sw.phy_id[port] & MAC_IFACE) == MAC_IF_QSGMII)))
        {
            /* 诊断(板参原生解析路径): 这个口因为板参用了本 SDK 不认识的接口编码
             * 而拿不到 PHY。默认不 arm 时只打这一行，不改任何行为。
             */
            uint32_t bp_phy_id = emac_info->sw.phy_id[port];

            enet_err("port_%d:%d board-param phy_id=0x%08x intf=0x%02x type=0x%02x "
                     "addr=0x%02x (%s) has no 6858 PHY mapping; "
                     "use bgw_lport_phy=%d:%d:xfi|hsgmii|sgmii to attach\n",
                     unit, port, bp_phy_id,
                     (unsigned)((bp_phy_id >> 23) & 0xf),
                     (unsigned)((bp_phy_id >> 24) & 0xff),
                     (unsigned)(bp_phy_id & BGW_LPORT_PHY_ADDR_M),
                     bgw_lport_phy_intf_str(bp_phy_id),
                     port, (unsigned)(bp_phy_id & BGW_LPORT_PHY_ADDR_M));
        }

        p->p.phy = bp_parse_phy_dev(&port_info);
        if (p->p.phy)
            bp_parse_cascade_phy(&port_info, p->p.phy);
        else if (port_info.phy_id == BP_PHY_ID_NOT_SPECIFIED)
        {
            p->p.phy = crossbar_phy_dev_get(unit, port);
            if (!p->p.phy)
            {
                enet_err("Failed to allocate new crossbar object for unit %d port %d\n", unit, port);
                return -1;
            }

            if (bp_parse_crossbar_phy_devs((ETHERNET_MAC_INFO *)emac_info, unit, port, p, p->p.phy))
                return -1;
        }

        if (p->p.phy) p->p.phy->sw_port = p;
        if (p->p.phy) enet_dbgv("bp_parse_phy_dev: phyId=%x (%s) %pK\n", p->p.phy->addr, p->p.phy->phy_drv->name, p->p.phy);
        
        p->p.mac = bp_parse_mac_dev(emac_info, port); 
        if (p->p.mac) enet_dbgv("bp_parse_mac_dev: port %pK macId=%x (%s) %pK\n", p, p->p.mac->mac_id, p->p.mac->mac_drv->name, p->p.mac);

        ((ETHERNET_MAC_INFO *)emac_info)->sw.phy_id[port] = cb;
    }

    if (is_attached)
    {
        if (bp_parse_attached(p, port))
        {
            enet_err("Failed to parse attached ports for port %d\n", port);
            return -1;
        }
    }
    else if (ext_switch)
    {
        if (bp_parse_unit(p, SWITCH_UNIT_EXTERNAL))
        {
            enet_err("Failed to parse external switch ports for unit %d port %d\n", unit, port);
            return -1;
        }
    }
    else
    {
        p->p.port_cap = bp_parse_port_cap(emac_info, unit, port, p);
#ifdef VLANTAG /* vlan tag port example: attach to physical port */
        {
            port_info_t port_info =
            {
                .port = 0, // vlan tag
            };

            sw = sw_create(PORT_TYPE_VLAN_SW, p);
            if (!sw || !(p = port_create(&port_info, sw))) /* overwrites *p, still used below */
            {
                enet_err("Failed to vlan sw/port for unit %d port %d\n", unit, port);
                return -1;
            }
        }
#endif

        p->has_interface = 1;
        /* Create all ports as LAN by default */
#if !defined(DSL_RUNNER_DEVICE) /* The PORT_FLAG_WAN_ONLY flag is designed as CAP not ROLE. This is miss used */
        if (!is_wan_only)
            p->n.port_netdev_role = PORT_NETDEV_ROLE_LAN;
        else
            p->n.port_netdev_role = PORT_NETDEV_ROLE_WAN;
#endif

        if (dev_name)
            strncpy(p->name, dev_name, IFNAMSIZ);
    }
    
#ifndef BRCM_FTTDP
    /* Add translation arry - port-> unit,port */
    unit_port_array[unit][port] = p;
    enet_dbg("backward compat unit %d port %d -> %s\n", unit, port, p->obj_name);
    /* keep backword compatible oam_idx mapping */
    unit_port_oam_idx_array[unit][port] = (oam_idx >= 0) ? oam_idx : (unit == 0) ? port : -1;
    enet_dbg("backward oam unit %d port %d -> %d\n", unit, port, unit_port_oam_idx_array[unit][port]);
#endif

    return 0;
}

int __init bp_parse(void)
{
    char boardIdStr[20];

    bgw_lport_phy_setup();
    BpGetBoardId(boardIdStr);
    enet_dbg("Parsing board configuration for %s\n", boardIdStr);

    return bp_parse_unit(NULL, SWITCH_UNIT_ROOT);
}

