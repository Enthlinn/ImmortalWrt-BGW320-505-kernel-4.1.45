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
 *  Created on: Jan 2016
 *      Author: yuval.raviv@broadcom.com
 */

/*
 * Phy driver for external 1G/2.5G/5G/10G phys: BCM8486x, BCM8488x
 */

#define _MAKO_A0_ 
#define _ORCA_A0_
#define _ORCA_B0_
#define _BLACKFIN_B0_   /* BCM84891L/54991L family: 0x3590:0x50xx (BGW320-505 port4) */

#include "phy_drv.h"
#include "lport_mdio.h"        /* #113: lport_mdio_fail_clear()/snapshot() */
#include "serdes_access.h"      /* #116: lport_serdes_reg_read/write() local path */
extern int bgw_phy_vendor;    /* #157: defined in lport_mdio.c */
#include <linux/delay.h>        /* #113: mdelay() */
#include <linux/init.h>          /* #114: __setup() */

typedef struct {
    char *version;
    uint32_t *data;
    uint32_t size;
} firmware_t;

typedef struct {
    uint16_t phyid1;
    uint16_t phyid2;
    char *name;
    firmware_t *firmware;
    uint32_t map;
} phy_desc_t;

#ifdef _MAKO_A0_
#include "bcm8486x_a0_firmware.h"
firmware_t mako_a0 = { bcm8486x_a0_version, bcm8486x_a0_firmware, sizeof(bcm8486x_a0_firmware) };
#endif
#ifdef _ORCA_A0_
#include "bcm8488x_a0_firmware.h"
firmware_t orca_a0 = { bcm8488x_a0_version, bcm8488x_a0_firmware, sizeof(bcm8488x_a0_firmware) };
#endif
#ifdef _ORCA_B0_
#include "bcm8488x_b0_firmware.h"
firmware_t orca_b0 = { bcm8488x_b0_version, bcm8488x_b0_firmware, sizeof(bcm8488x_b0_firmware) };
#endif
#ifdef _BLACKFIN_B0_
#include "bcm54991_b0_firmware.h"
firmware_t blackfin_b0 = { bcm54991_b0_version, bcm54991_b0_firmware, sizeof(bcm54991_b0_firmware) };
#endif

static phy_desc_t phy_desc[] = {
#ifdef _MAKO_A0_
    { 0xae02, 0x5048, "84860  A0", &mako_a0 },
    { 0xae02, 0x5040, "84861  A0", &mako_a0 },
#endif
#ifdef _ORCA_A0_
    { 0xae02, 0x5158, "84880  A0", &orca_a0 },
    { 0xae02, 0x5150, "84881  A0", &orca_a0 },
    { 0xae02, 0x5148, "84884  A0", &orca_a0 },
    { 0xae02, 0x5168, "84884E A0", &orca_a0 },
    { 0xae02, 0x5178, "84885  A0", &orca_a0 },
    { 0xae02, 0x5170, "84886  A0", &orca_a0 },
    { 0xae02, 0x5144, "84887  A0", &orca_a0 },
    { 0xae02, 0x5140, "84888  A0", &orca_a0 },
    { 0xae02, 0x5160, "84888E A0", &orca_a0 },
    { 0xae02, 0x5174, "84888S A0", &orca_a0 },
#endif
#ifdef _BLACKFIN_B0_
    /* Blackfin-core family (vendor 4.1.51 table, same firmware blob for all):
     * BGW320-505 port4 reports 0x3590:0x5085 and the stock log shows it matching
     * "54991L  B0" -> firmware "Blackfin B0 v01-00-12-2019-06-06". */
    { 0x3590, 0x5091, "84891   B0", &blackfin_b0 },
    { 0x3590, 0x5095, "54991   B0", &blackfin_b0 },
    { 0x3590, 0x5099, "54991E  B0", &blackfin_b0 },
    { 0x3590, 0x5081, "84891L  B0", &blackfin_b0 },
    { 0x3590, 0x5085, "54991L  B0", &blackfin_b0 },
    { 0x3590, 0x5089, "54991EL B0", &blackfin_b0 },
    { 0x3590, 0x50a1, "84892   B0", &blackfin_b0 },
    { 0x3590, 0x50a5, "54992   B0", &blackfin_b0 },
    { 0x3590, 0x50a9, "54992E  B0", &blackfin_b0 },
    { 0x3590, 0x50b1, "84894   B0", &blackfin_b0 },
    { 0x3590, 0x50b5, "54994   B0", &blackfin_b0 },
    { 0x3590, 0x50b9, "54994E  B0", &blackfin_b0 },
    { 0x3590, 0x50d1, "54991H  B0", &blackfin_b0 },
    { 0x3590, 0x50f1, "54994H  B0", &blackfin_b0 },
#endif
#ifdef _ORCA_B0_
    { 0xae02, 0x5159, "84880  B0", &orca_b0 },
    { 0xae02, 0x5151, "84881  B0", &orca_b0 },
    { 0xae02, 0x5149, "84884  B0", &orca_b0 },
    { 0xae02, 0x5169, "84884E B0", &orca_b0 },
    { 0xae02, 0x5179, "84885  B0", &orca_b0 },
    { 0xae02, 0x5171, "84886  B0", &orca_b0 },
    { 0xae02, 0x5145, "84887  B0", &orca_b0 },
    { 0xae02, 0x5141, "84888  B0", &orca_b0 },
    { 0xae02, 0x5161, "84888E B0", &orca_b0 },
    { 0xae02, 0x5175, "84888S B0", &orca_b0 },
#endif
};

static uint32_t enabled_phys;

#define BUS_WRITE(a, b, c, d)       if ((ret = _bus_write(a, b, c, d))) goto Exit;
#define BUS_WRITE_ALL(a, b, c, d)   if ((ret = _bus_write_all(a, b, c, d))) goto Exit;

#define PHY_READ(a, b, c, d)        if ((ret = phy_bus_c45_read(a, b, c, d))) goto Exit;
#define PHY_WRITE(a, b, c, d)       if ((ret = phy_bus_c45_write(a, b, c, d))) goto Exit;

/* Command codes */
#define CMD_GET_PAIR_SWAP                           0x8000
#define CMD_SET_PAIR_SWAP                           0x8001
#define CMD_GET_1588_ENABLE                         0x8004
#define CMD_SET_1588_ENABLE                         0x8005
#define CMD_GET_SHORT_REACH_MODE_ENABLE             0x8006
#define CMD_SET_SHORT_REACH_MODE_ENABLE             0x8007
#define CMD_GET_EEE_MODE                            0x8008
#define CMD_SET_EEE_MODE                            0x8009
#define CMD_GET_EMI_MODE_ENABLE                     0x800A
#define CMD_SET_EMI_MODE_ENABLE                     0x800B
#define CMD_GET_SUB_LF_RF_STATUS                    0x800D
#define CMD_GET_SERDES_KR_MODE_ENABLE               0x800E
#define CMD_SET_SERDES_KR_MODE_ENABLE               0x800F
#define CMD_CLEAR_SUB_LF_RF                         0x8010
#define CMD_SET_SUB_LF_RF                           0x8011
#define CMD_READ_INDIRECT_GPHY_REG_BITS             0x8014
#define CMD_WRITE_INDIRECT_GPHY_REG_BITS            0x8015
#define CMD_GET_XFI_2P5G_5G_MODE                    0x8016
#define CMD_SET_XFI_2P5G_5G_MODE                    0x8017
#define CMD_GET_TWO_PAIR_1G_MODE                    0x8018
#define CMD_SET_TWO_PAIR_1G_MODE                    0x8019
#define CMD_SET_EEE_STATISTICS                      0x801A
#define CMD_GET_EEE_STATISTICS                      0x801B
#define CMD_SET_JUMBO_PACKET                        0x801C
#define CMD_GET_JUMBO_PACKET                        0x801D
#define CMD_GET_MSE                                 0x801E
#define CMD_GET_PAUSE_FRAME_MODE                    0x801F
#define CMD_SET_PAUSE_FRAME_MODE                    0x8020
#define CMD_GET_LED_TYPE                            0x8021
#define CMD_SET_LED_TYPE                            0x8022
#define CMD_GET_MGBASE_T_802_3BZ_TYPE               0x8023
#define CMD_SET_MGBASE_T_802_3BZ_TYPE               0x8024
#define CMD_GET_MSE_GPHY                            0x8025
#define CMD_SET_USXGMII                             0x8026
#define CMD_GET_USXGMII                             0x8027
#define CMD_GET_XL_MODE                             0x8029
#define CMD_SET_XL_MODE                             0x802A
#define CMD_GET_XFI_TX_FILTERS                      0x802B
#define CMD_SET_XFI_TX_FILTERS                      0x802C
#define CMD_GET_XFI_POLARITY                        0x802D
#define CMD_SET_XFI_POLARITY                        0x802E
#define CMD_GET_CURRENT_VOLTAGE                     0x802F
#define CMD_GET_SNR                                 0x8030
#define CMD_GET_CURRENT_TEMP                        0x8031
#define CMD_SET_UPPER_TEMP_WARNING_LEVEL            0x8032
#define CMD_GET_UPPER_TEMP_WARNING_LEVEL            0x8033
#define CMD_SET_LOWER_TEMP_WARNING_LEVEL            0x8034
#define CMD_GET_LOWER_TEMP_WARNING_LEVEL            0x8035
#define CMD_GET_HW_FR_EMI_MODE_ENABLE               0x803A
#define CMD_SET_HW_FR_EMI_MODE_ENABLE               0x803B
#define CMD_GET_CUSTOMER_REQUESTED_TX_PWR_ADJUST    0x8040
#define CMD_SET_CUSTOMER_REQUESTED_TX_PWR_ADJUST    0x8041
#define CMD_GET_DYNAMIC_PARTITION_SELECT            0x8042
#define CMD_SET_DYNAMIC_PARTITION_SELECT            0x8043
#define CMD_RESET_STAT_LOG                          0xC017
#define CMD_RECEIVED                                0x0001
#define CMD_IN_PROGRESS                             0x0002
#define CMD_COMPLETE_PASS                           0x0004
#define CMD_COMPLETE_ERROR                          0x0008
#define CMD_SYSTEM_BUSY                             0xBBBB

/* Fixups for 5499x phys (vendor) */
#define ID1_5499X                                   0x35900000
#define ID1_MASK                                    0xffff0000
#define SUPER_I_DEFAULT                             (1<<15)
#define SUPER_I_BLACKFIN                            (1<<8)
#define CHANGE_STRAP_STATUS                         (1<<1)

/*
 * ===== #110 diagnostics (pure prints, no behaviour change) =====
 * EXT3-CMD / EXT3-STAGE / EXT3-CFG lines localise the
 * "Timed out waiting for command complete" / "Failed to execute cmd code: 0x8014|0x8009"
 * failure to (a) a specific step of _phy_init, (b) a specific command code and its
 * command-interface status register (devad 0x1e regad 0x4037), (c) a specific caller
 * (each wrapper passes __func__ through the cmd_handler() macro below).
 */
#define EXT3_CMD_BUDGET     8
static int ext3_cmd_dbg_left = EXT3_CMD_BUDGET;
static int ext3_cmd_last_polls;
static int ext3_stage_dbg_left = 64;     /* stage lines per boot, plenty but bounded */

#define EXT3_STAGE(fmt, ...)     do { if (ext3_stage_dbg_left > 0) { ext3_stage_dbg_left--; \
         printk("EXT3-STAGE: " fmt, ##__VA_ARGS__); } } while (0)

static int _wait_for_cmd_ready(phy_dev_t *phy_dev)
{ 
    int ret, i;
    uint16_t val;

    for (i = 0; i < 1000; i++)
    {
        /* Read status of command */
        PHY_READ(phy_dev, 0x1e, 0x4037, &val);

        if (val != CMD_IN_PROGRESS && val != CMD_SYSTEM_BUSY)
            return 0;

        udelay(2000);
    }

    printk("Timed out waiting for command ready");

Exit:
    return -1;
}

static uint16_t _wait_for_cmd_complete(phy_dev_t *phy_dev)
{ 
    int ret, i;
    uint16_t val = 0;

    for (i = 0; i < 1000; i++)
    {
        /* Read status of command */
        PHY_READ(phy_dev, 0x1e, 0x4037, &val);

        if (val == CMD_COMPLETE_PASS || val == CMD_COMPLETE_ERROR)
            goto Exit;

        udelay(2000);
    }

    printk("Timed out waiting for command complete\n");

Exit:
    return val;
}

/* #126: two build-time-free paths, selected at insmod time.
 *   bgw_lport_phy_init = 0 (default, path A): assume CFE already provisioned the
 *       PHY -- do NOT load firmware, do NOT reset/start it, let port4 attach and
 *       report carrier/speed.
 *   bgw_lport_phy_init = 1 (path B): run the full ext3 sequence, with the upload
 *       data ports switchable (bgw_bf_upmode).
 */
int bgw_lport_phy_init = 0;
EXPORT_SYMBOL(bgw_lport_phy_init);

/* #137: forward declarations -- _phy_init() (defined much earlier than the helpers
 * at the bottom of this file) uses both of them.
 */
int bgw_bf_mode = 0;
EXPORT_SYMBOL(bgw_bf_mode);

/* #139: with CFE 0029 the PHY is already running (reg0 == 0x2040) when the kernel
 * attaches.  Writing the soft reset (0x01:0x0000 = 0x8000) to a Blackfin that is
 * already executing firmware leaves it answering 0x0000 for everything, so allow
 * skipping that reset+verify step.
 */
int bgw_bf_skipreset = 0;
EXPORT_SYMBOL(bgw_bf_skipreset);

/* #142: address for the two "global" start writes (0x8003 = 0, 0x0000 = 0x8000).
 * The vendor uses addr 0 (broadcast) for both.  Parameter so a board can retry
 * with the real PHY address (30) without a rebuild.
 */
int bgw_bf_reset_addr = 0;
EXPORT_SYMBOL(bgw_bf_reset_addr);

/* #145: value written to 0x01:0x0000 in the start sequence ("release/soft reset"
 * word).  Vendor writes 0x8000; on this part reg0 stays 0x8000, so allow
 * 0x0000 / 0x2040 to find which write actually lets the Blackfin run.
 */
int bgw_bf_release = 0x8000;
EXPORT_SYMBOL(bgw_bf_release);
static void _bf_baseline(uint32_t pa, const char *tag);
/* #126: 0 = mailbox a81c(hi)/a81b(lo) (vendor), 1 = 0x4182(hi)/0x4180(lo) */
int bgw_bf_upmode = 1;
EXPORT_SYMBOL(bgw_bf_upmode);
/* #128: walking-1/walking-0 mask scan over the candidate 16-bit ports plus a
 * sweep of the surrounding register windows, to find a pair that keeps all
 * 16 bits (a real data port) instead of the partially-masked 0x4180/0x4182.
 */
int bgw_bf_maskscan = 0;  /* #145: OFF -- walking-1/0 writes perturb the PHY too */
EXPORT_SYMBOL(bgw_bf_maskscan);
/* #129: data ports found by the #128 mask scan (FULL16 candidates on devad 0x1e).
 *   bgw_bf_dp_hi / bgw_bf_dp_lo : the hi/lo 16-bit ports used for the upload
 *   default 0x4192 / 0x4190  (alternatives: 0x4194/0x4196/0x4198)
 */
int bgw_bf_dp_hi = 0x4192;
EXPORT_SYMBOL(bgw_bf_dp_hi);
int bgw_bf_dp_lo = 0x4190;
EXPORT_SYMBOL(bgw_bf_dp_lo);
/* #132: C45 write-capability matrix -- the one experiment that decides whether our
 * clause-45 WRITE path works at all (reads are known good).
 *   bgw_bf_c45test = 1 (default) runs it before the halt sequence and in A path.
 */
int bgw_bf_c45test = 0;   /* #145: OFF -- the 32-write matrix kills the PHY c45 responder */
EXPORT_SYMBOL(bgw_bf_c45test);

/* #129: LPORT/merlin serdes status for the port -- sds 4 shows PMD_LOCK 0, and
 * the PHY's MDIO slave probably needs the lane released before it accepts writes.
 * lport_serdes_diag() is built into the same vmlinux, so a plain extern works.
 */
extern int lport_serdes_diag(uint32_t port, uint32_t cmd);

static void _bf_pmd_report(uint32_t port, const char *tag)
{
    int rc;

    /* #130: lport_serdes_diag() takes the LPORT *port index* (4), not the PHY's
     * MDIO address (30) -- passing 30 made port_2_lane_idx[] index out of range
     * and produced the "all zeros" readings seen in #129.
     */
    if (port != 4)
    {
        printk("BF-PMD[%s]: ignoring port=%u, using LPORT port index 4 (MDIO addr 30 is not a lane index)\n",
               tag, port);
        port = 4;
    }

    printk("BF-PMD[%s]: lport_serdes_diag(port=%u, MERLIN_CMD_STATUS_GET) -- tx_LOCAL/REMOTE_FAULT, PMD_LOCK, signal_ok, pll_lock follow\n",
           tag, port);
    rc = lport_serdes_diag(port, 1);
    printk("BF-PMD[%s]: lport_serdes_diag rc=%d %s\n", tag, rc,
           (rc == 0) ? "(values printed above by the serdes driver)" : "(call failed)");
}

/* #127: _bus_read/_bus_write are defined further down; ext3_cmd_handler needs them
 * for the pre-state diagnostics, so forward-declare them here.
 */
static int inline _bus_read(uint32_t addr, uint16_t dev, uint16_t reg, uint16_t *val);
static int inline _bus_write(uint32_t addr, uint16_t dev, uint16_t reg, uint16_t val);
static void _bf_trace(const char *tag, uint32_t pa);
/* #159: vendor 4.1.51 methods are defined further down but used above. */
static int _phy_phyid_get(phy_dev_t *phy_dev, uint32_t *phyid);
static int _phy_caps_get_ex(phy_dev_t *phy_dev, int caps_type, uint32_t *pcaps);


static int cmd_dbg_left = 6;

/* #159: the vendor 4.1.51 cmd_handler, verbatim (one extra printk before Exit). */
static int cmd_handler(phy_dev_t *phy_dev, uint16_t cmd_code, uint16_t *data1, uint16_t *data2, uint16_t *data3, uint16_t *data4, uint16_t *data5)
{
    int ret;
    uint16_t cmd_status = 0;

    /* Make sure command interface is open */
    if ((ret = _wait_for_cmd_ready(phy_dev)))
        goto Exit;

    switch (cmd_code)
    {
    case CMD_SET_PAIR_SWAP:
    case CMD_SET_1588_ENABLE:
    case CMD_SET_SHORT_REACH_MODE_ENABLE:
    case CMD_SET_EEE_MODE:
    case CMD_SET_EMI_MODE_ENABLE:
    case CMD_SET_SERDES_KR_MODE_ENABLE:
    case CMD_CLEAR_SUB_LF_RF:
    case CMD_SET_SUB_LF_RF:
    case CMD_WRITE_INDIRECT_GPHY_REG_BITS:
    case CMD_SET_XFI_2P5G_5G_MODE:
    case CMD_SET_TWO_PAIR_1G_MODE:
    case CMD_SET_PAUSE_FRAME_MODE:
    case CMD_SET_LED_TYPE:
    case CMD_SET_MGBASE_T_802_3BZ_TYPE:
    case CMD_SET_USXGMII:
    case CMD_SET_EEE_STATISTICS:
    case CMD_SET_JUMBO_PACKET:
    case CMD_SET_XL_MODE:
    case CMD_SET_XFI_TX_FILTERS:
    case CMD_SET_XFI_POLARITY:
    case CMD_SET_UPPER_TEMP_WARNING_LEVEL:
    case CMD_SET_LOWER_TEMP_WARNING_LEVEL:
    case CMD_SET_HW_FR_EMI_MODE_ENABLE:
    case CMD_SET_CUSTOMER_REQUESTED_TX_PWR_ADJUST:
    case CMD_SET_DYNAMIC_PARTITION_SELECT:
    {
        if (data1)
            PHY_WRITE(phy_dev, 0x1e, 0x4038, *data1);
        if (data2)
            PHY_WRITE(phy_dev, 0x1e, 0x4039, *data2);
        if (data3)
            PHY_WRITE(phy_dev, 0x1e, 0x403a, *data3);
        if (data4)
            PHY_WRITE(phy_dev, 0x1e, 0x403b, *data4);
        if (data5)
            PHY_WRITE(phy_dev, 0x1e, 0x403c, *data5);

        PHY_WRITE(phy_dev, 0x1e, 0x4005, cmd_code);
        cmd_status = _wait_for_cmd_complete(phy_dev);

        break;
    }
    case CMD_GET_PAIR_SWAP:
    case CMD_GET_1588_ENABLE:
    case CMD_GET_SHORT_REACH_MODE_ENABLE:
    case CMD_GET_EEE_MODE:
    case CMD_GET_EMI_MODE_ENABLE:
    case CMD_GET_SERDES_KR_MODE_ENABLE:
    case CMD_GET_SUB_LF_RF_STATUS:
    case CMD_GET_XFI_2P5G_5G_MODE:
    case CMD_GET_TWO_PAIR_1G_MODE:
    case CMD_GET_PAUSE_FRAME_MODE:
    case CMD_GET_LED_TYPE:
    case CMD_GET_MGBASE_T_802_3BZ_TYPE:
    case CMD_GET_MSE_GPHY:
    case CMD_GET_USXGMII:
    case CMD_GET_JUMBO_PACKET:
    case CMD_GET_MSE:
    case CMD_GET_XL_MODE:
    case CMD_GET_XFI_TX_FILTERS:
    case CMD_GET_XFI_POLARITY:
    case CMD_GET_CURRENT_VOLTAGE:
    case CMD_GET_SNR:
    case CMD_GET_CURRENT_TEMP:
    case CMD_GET_UPPER_TEMP_WARNING_LEVEL:
    case CMD_GET_LOWER_TEMP_WARNING_LEVEL:
    case CMD_GET_HW_FR_EMI_MODE_ENABLE:
    case CMD_GET_CUSTOMER_REQUESTED_TX_PWR_ADJUST:
    case CMD_GET_DYNAMIC_PARTITION_SELECT:
    case CMD_RESET_STAT_LOG:
    {
        PHY_WRITE(phy_dev, 0x1e, 0x4005, cmd_code);
        cmd_status = _wait_for_cmd_complete(phy_dev);

        if (data1)
            PHY_READ(phy_dev, 0x1e, 0x4038, data1);
        if (data2)
            PHY_READ(phy_dev, 0x1e, 0x4039, data2);
        if (data3)
            PHY_READ(phy_dev, 0x1e, 0x403a, data3);
        if (data4)
            PHY_READ(phy_dev, 0x1e, 0x403b, data4);
        if (data5)
            PHY_READ(phy_dev, 0x1e, 0x403c, data5);

        break;
    }
    case CMD_READ_INDIRECT_GPHY_REG_BITS:
    {
        if (data1)
            PHY_WRITE(phy_dev, 0x1e, 0x4038, *data1);
        if (data2)
            PHY_WRITE(phy_dev, 0x1e, 0x4039, *data2);
        if (data3)
            PHY_WRITE(phy_dev, 0x1e, 0x403a, *data3);
        if (data4)
            PHY_WRITE(phy_dev, 0x1e, 0x403b, *data4);

        PHY_WRITE(phy_dev, 0x1e, 0x4005, cmd_code);
        cmd_status = _wait_for_cmd_complete(phy_dev);

        if (data5)
            PHY_READ(phy_dev, 0x1e, 0x403c, data5);

        break;
    }
    case CMD_GET_EEE_STATISTICS:
    {
        if (data1)
            PHY_WRITE(phy_dev, 0x1e, 0x4038, *data1);

        PHY_WRITE(phy_dev, 0x1e, 0x4005, cmd_code);
        cmd_status = _wait_for_cmd_complete(phy_dev);

        if (data2)
            PHY_READ(phy_dev, 0x1e, 0x4039, data2);
        if (data3)
            PHY_READ(phy_dev, 0x1e, 0x403a, data3);
        if (data4)
            PHY_READ(phy_dev, 0x1e, 0x403b, data4);
        if (data5)
            PHY_READ(phy_dev, 0x1e, 0x403c, data5);

        break;
    }
    default:
        printk("Unsupported cmd code: 0x%x\n", cmd_code);
        break;
    }

    if (cmd_status != CMD_COMPLETE_PASS)
    {
        printk("Failed to execute cmd code: 0x%x\n", cmd_code);
        return -1;
    }

    if (cmd_dbg_left > 0)
    {
        cmd_dbg_left--;
        printk("EXT3-CMD: code=0x%04x status=0x%04x polls=%d -> %s\n",
               cmd_code, cmd_status, ext3_cmd_last_polls,
               (cmd_status == CMD_COMPLETE_PASS) ? "PASS" : "FAIL");
    }

Exit:
    return ret;
}


static int _phy_pair_isolate_5499x(phy_dev_t *phy_dev, int isolate)
{
    int ret;
    uint16_t data;

    /* Read the status register */
    PHY_READ(phy_dev, 0x1e, 0x401c, &data);

    if (isolate)
        data |= SUPER_I_BLACKFIN;
    else
        data &= ~SUPER_I_BLACKFIN;

    PHY_WRITE(phy_dev, 0x1e, 0x401c, data);

    return 0;
Exit:
    return ret;
}
static int _phy_pair_isolate_default(phy_dev_t *phy_dev, int isolate)
{
    int ret;
    uint16_t data;

    /* Read the status register */
    PHY_READ(phy_dev, 0x1e, 0x401a, &data);

    if (isolate)
        data |= SUPER_I_DEFAULT;
    else
        data &= ~SUPER_I_DEFAULT;

    PHY_WRITE(phy_dev, 0x1e, 0x401a, data);

    return 0;
Exit:
    return ret;
}
static int _phy_pair_isolate(phy_dev_t *phy_dev, int isolate)
{
    int ret, i = 0;
    uint16_t data;
    uint32_t phyid;

    _phy_phyid_get(phy_dev, &phyid);

    if ((phyid & ID1_MASK) == ID1_5499X)
        ret = _phy_pair_isolate_5499x(phy_dev, isolate);
    else
        ret = _phy_pair_isolate_default(phy_dev, isolate);

    if (ret)
        goto Exit;
    do {
        udelay(1000);
        PHY_READ(phy_dev, 0x1e, 0x400e, &data);
    } while (i-- && (data & CHANGE_STRAP_STATUS));

    return 0;
Exit:
    return ret;
}
static int _phy_power_get(phy_dev_t *phy_dev, int *enable)
{
    uint16_t val;
    int ret;

    PHY_READ(phy_dev, 0x01, 0x0000, &val);

    *enable = (val & (1 << 11)) ? 0 : 1;

Exit:
    return ret;
}
static int _phy_apd_get(phy_dev_t *phy_dev, int *enable)
{
    int ret;
    uint16_t val;

    PHY_READ(phy_dev, 0x07, 0x901a, &val);
    *enable = val & (1 << 5) ? 1 : 0; /* Auto power-down mode enabled */

Exit:
    return ret;
}
static int _phy_eee_resolution_get(phy_dev_t *phy_dev, int *enable)
{
    int ret;
    uint16_t val;

    /* EEE Resolution Status */
    PHY_READ(phy_dev, 7, 0x803e, &val);

    /* Check if the link partner auto-negotiated EEE capability */
    *enable = val & 0x3e ? 1 : 0;

Exit:
    return ret;
}

static int _phy_power_set(phy_dev_t *phy_dev, int enable)
{
    uint16_t val;
    int ret;

    PHY_READ(phy_dev, 0x01, 0x0000, &val);

    if (enable)
        val &= ~(1 << 11); /* Power up */
    else
        val |= (1 << 11); /* Power down */

    PHY_WRITE(phy_dev, 0x01, 0x0000, val);

Exit:
    return ret;
}

static int _phy_idle_stuffing_mode_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t val = enable ? 0 : 1;

    /* Set idle stuffing mode in 2.5GBASE-T and 5GBASE-T modes */
    if ((ret = cmd_handler(phy_dev, CMD_SET_XFI_2P5G_5G_MODE, &val, &val, NULL, NULL, NULL)))
        goto Exit;

Exit:
    return ret;
}

static int _phy_force_auto_mdix_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t val;

    PHY_READ(phy_dev, 0x07, 0x902f, &val);
    
    if (enable)
        val |= (1 << 9); /* Auto-MDIX enabled */
    else
        val &= ~(1 << 9); /* Auto-MDIX disabled */

    PHY_WRITE(phy_dev, 0x07, 0x902f, val);

Exit:
    return ret;
}

static int _phy_eth_wirespeed_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t val;

    PHY_READ(phy_dev, 0x07, 0x902f, &val);

    if (enable)
        val |= (1 << 4); /* Ethernet@Wirespeed enabled */
    else
        val &= ~(1 << 4); /* Ethernet@Wirespeed disabled */

    PHY_WRITE(phy_dev, 0x07, 0x902f, val);

Exit:
    return ret;
}

static int _phy_pair_swap_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t data;
#ifdef EXT_BCM84880
    uint32_t phyid;

    _phy_phyid_get(phy_dev, &phyid);
    if ((phyid & ID1_MASK) == ID1_5499X) {
       enable = 1;
       phy_dev->swap_pair = 1;
       phy_dev->led_mode = 0;
       printk("### PHY: 5499X series, enable pair swap! ###\n");
    }
#endif

    if (enable)
        data = 0x1b;
    else
        data = 0xe4;

    if ((ret = cmd_handler(phy_dev, CMD_SET_PAIR_SWAP, NULL, &data, NULL, NULL, NULL)))
        goto Exit;

Exit:
    return ret;
}

static int _phy_xfi_polarity_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t data = enable ? 1 : 0;
    uint16_t type = 0;

    if ((ret = cmd_handler(phy_dev, CMD_SET_XFI_POLARITY, &type, &data, &data, NULL, NULL)))
        goto Exit;

Exit:
    return ret;
}

static int _phy_apd_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t val;

    /* Auto-Power Down */
    PHY_READ(phy_dev, 0x07, 0x901a, &val);

    if (enable)
    {
        val |= (1 << 5); /* Auto power-down mode enabled */
        val |= (1 << 8); /* Enable energy detect single link pulse */
    }
    else
    {
        val &= ~(1 << 5); /* Auto power-down mode disabled */
        val &= ~(1 << 8); /* Disable energy detect single link pulse */
    }

    PHY_WRITE(phy_dev, 0x07, 0x901a, val);

   /* Reserved Control 3 */
    PHY_READ(phy_dev, 0x07, 0x9015, &val);

    if (enable)
    {
        val |= (1 << 0); /* Disable CLK125 output */
        val &= ~(1 << 1); /* Enable powering down of dll during auto-power down */
    }
    else
    {
        val &= ~(1 << 0); /* Enable CLK125 output */
        val |= (1 << 1); /* Disable powering down of dll during auto-power down */
    }

    PHY_WRITE(phy_dev, 0x07, 0x9015, val);

Exit:
    return ret;
}

static int _phy_eee_mode_get(phy_dev_t *phy_dev, uint16_t *mode);

static int _phy_eee_get(phy_dev_t *phy_dev, int *enable)
{
    int ret;
    uint16_t val;

    /* local EEE Status */
    if ((ret = _phy_eee_mode_get(phy_dev, &val)))
        goto Exit;

    *enable = !!val;

Exit:
    return ret;
}

static int _phy_eee_mode_get(phy_dev_t *phy_dev, uint16_t *mode)
{
    int ret;
    uint16_t data1, data2, data3, data4;

    /* Get EEE mode */
    if ((ret = cmd_handler(phy_dev, CMD_GET_EEE_MODE, &data1, &data2, &data3, &data4, NULL)))
        goto Exit;

    *mode = data1;

Exit:
    return ret;
}

static int _phy_eee_mode_set(phy_dev_t *phy_dev, uint32_t caps)
{
    int ret;
    uint16_t val, data1, data2, data3, data4;
    uint8_t mode;

    val = 0;
    mode = 1; /* Native EEE */

    val |= ((caps & PHY_CAP_100_HALF) || (caps & PHY_CAP_100_FULL)) ? (mode << 2) : 0;
    val |= ((caps & PHY_CAP_1000_HALF) || (caps & PHY_CAP_1000_FULL)) ? (mode << 2) : 0;
    val |= ((caps & PHY_CAP_2500) ? (mode << 4) : 0);
    val |= ((caps & PHY_CAP_5000) ? (mode << 6) : 0);
    val |= ((caps & PHY_CAP_10000)) ? (mode << 0) : 0;

    data1 = val;
    data2 = 0;
    data3 = 0;
    data4 = 0;

    /* Set EEE mode */
    if ((ret = cmd_handler(phy_dev, CMD_SET_EEE_MODE, &data1, &data2, &data3, &data4, NULL)))
        goto Exit;

Exit:
    return ret;
}

static int _phy_caps_get(phy_dev_t *phy_dev, uint32_t *pcaps);

static int _phy_eee_set(phy_dev_t *phy_dev, int enable)
{
    int ret;
    uint16_t val;
    uint32_t caps;

    if ((ret = _phy_caps_get_ex(phy_dev, CAPS_TYPE_ADVERTISE, &caps)))
        goto Exit;

    if ((ret = _phy_eee_mode_set(phy_dev, enable ? caps : 0)))
        goto Exit;

    /* Restart auto negotiation to kick off EEE settings */
    PHY_READ(phy_dev, 0x07, 0xffe0, &val);
    val |= (1 << 9);
    PHY_WRITE(phy_dev, 0x07, 0xffe0, val);

Exit:
    return ret;
}

static int _phy_read_status(phy_dev_t *phy_dev)
{
    int ret, mode;
    uint16_t val;

    phy_dev->link = 0;
    phy_dev->speed = PHY_SPEED_UNKNOWN;
    phy_dev->duplex = PHY_DUPLEX_UNKNOWN;
    phy_dev->pause_rx = 0;
    phy_dev->pause_tx = 0;

    /* Read the status register */
    PHY_READ(phy_dev, 0x1e, 0x400d, &val);

    /* Copper link status */
    phy_dev->link = ((val >> 5) & 0x1);

    if (!phy_dev->link)
        goto Exit;

    /* Copper speed */
    mode = ((val >> 2) & 0x7);

    if (mode == 0)
        phy_dev->speed = PHY_SPEED_10;
    else if (mode == 1)
        phy_dev->speed = PHY_SPEED_2500;
    else if (mode == 2)
        phy_dev->speed = PHY_SPEED_100;
    else if (mode == 3)
        phy_dev->speed = PHY_SPEED_5000;
    else if (mode == 4)
        phy_dev->speed = PHY_SPEED_1000;
    else if (mode == 6)
        phy_dev->speed = PHY_SPEED_10000;
    else
        goto Exit;

    /* Read the 1000BASE-T auxiliary status summary register */
    PHY_READ(phy_dev, 0x07, 0xfff9, &val);

    if (phy_dev->speed > PHY_SPEED_1000)
    {
        phy_dev->duplex = PHY_DUPLEX_FULL;
    }
    else
    {
        mode = ((val >> 8) & 0x7);

        if (mode == 3 || mode == 6)
            phy_dev->duplex = PHY_DUPLEX_HALF;
        else if (mode == 5 || mode == 7)
            phy_dev->duplex = PHY_DUPLEX_FULL;
    }

    phy_dev->pause_rx = ((val >> 1) & 0x1);
    phy_dev->pause_tx = ((val >> 0) & 0x1);

Exit:
    return ret;
}

static int _phy_caps_get_ex(phy_dev_t *phy_dev, int caps_type, uint32_t *pcaps)
{
    int ret = 0;
    uint16_t val = 0;
    uint32_t caps = 0;

    if (caps_type != CAPS_TYPE_ADVERTISE)
        goto Exit;

    /* 1000Base-T/100Base-TX MII control */
    PHY_READ(phy_dev, 0x07, 0xffe0, &val);

    if (val & (1 << 12))
        caps |= PHY_CAP_AUTONEG;

    /* Copper auto-negotiation advertisement */
    PHY_READ(phy_dev, 0x07, 0xffe4, &val);

    if (val & (1 << 10))
        caps |= PHY_CAP_PAUSE;

    if (val & (1 << 11))
        caps |= PHY_CAP_PAUSE_ASYM;

    if (val & (1 << 7))
        caps |= PHY_CAP_100_HALF;

    if (val & (1 << 8))
        caps |= PHY_CAP_100_FULL;

    /* 1000Base-T control */
    PHY_READ(phy_dev, 0x07, 0xffe9, &val);

    if (val & (1 << 8))
        caps |= PHY_CAP_1000_HALF;

    if (val & (1 << 9))
        caps |= PHY_CAP_1000_FULL;

    if (val & (1 << 10))
        caps |= PHY_CAP_REPEATER;

    /* 10GBase-T AN control */
    PHY_READ(phy_dev, 0x07, 0x0020, &val);

    if (val & (1 << 7))
        caps |= PHY_CAP_2500;

    if (val & (1 << 8))
        caps |= PHY_CAP_5000;

    if (val & (1 << 12))
        caps |= PHY_CAP_10000;

    *pcaps = caps;
Exit:
    return ret;
}

static int _phy_caps_get(phy_dev_t *phy_dev, uint32_t *pcaps)
{
    return _phy_caps_get_ex(phy_dev, CAPS_TYPE_ADVERTISE, pcaps);
}

int _phy_caps_set(phy_dev_t *phy_dev, uint32_t caps)
{
    int ret;
    uint16_t val, mode;

    /* Don't advertise 5G/10G speeds when the mac in HSGMII mode */
    if (phy_dev->mii_type == PHY_MII_TYPE_HSGMII)
        caps &= ~(PHY_CAP_5000 | PHY_CAP_10000);

    /* Don't advertise 2.5G/5G/10G speeds when the mac in SGMII mode */
    if (phy_dev->mii_type == PHY_MII_TYPE_SGMII)
        caps &= ~(PHY_CAP_2500 | PHY_CAP_5000 | PHY_CAP_10000);

    if (phy_dev->disable_hd)
        caps &= ~(PHY_CAP_100_HALF | PHY_CAP_1000_HALF);

    /* Copper auto-negotiation advertisement */
    PHY_READ(phy_dev, 0x07, 0xffe4, &val);

    val &= ~((1 << 7) | (1 << 8) | (1 << 10));

    if (caps & PHY_CAP_100_HALF)
        val |= (1 << 7);

    if (caps & PHY_CAP_100_FULL)
        val |= (1 << 8);

    if (caps & PHY_CAP_PAUSE)
        val |= (1 << 10);

    if (caps & PHY_CAP_PAUSE_ASYM)
        val |= (1 << 11);

    PHY_WRITE(phy_dev, 0x07, 0xffe4, val);

    /* 1000Base-T control */
    PHY_READ(phy_dev, 0x07, 0xffe9, &val);

    val &= ~((1 << 8) | (1 << 9) | (1 << 10));

    if (caps & PHY_CAP_1000_HALF)
        val |= (1 << 8);

    if (caps & PHY_CAP_1000_FULL)
        val |= (1 << 9);

    if (caps & PHY_CAP_REPEATER)
        val |= (1 << 10);

    PHY_WRITE(phy_dev, 0x07, 0xffe9, val);

    /* 10GBase-T AN control */
    PHY_READ(phy_dev, 0x07, 0x0020, &val);

    val &= ~((1 << 7) | (1 << 8) | (1 << 12));

    if (caps & PHY_CAP_2500)
        val |= (1 << 7);

    if (caps & PHY_CAP_5000)
        val |= (1 << 8);

    if (caps & PHY_CAP_10000)
        val |= (1 << 12);

    PHY_WRITE(phy_dev, 0x07, 0x0020, val);

    /* 1000Base-T/100Base-TX MII control */
    PHY_READ(phy_dev, 0x07, 0xffe0, &val);

    val &= ~(1 << 12);

    if (caps & PHY_CAP_AUTONEG)
        val |= (1 << 12);

    PHY_WRITE(phy_dev, 0x07, 0xffe0, val);

    if (!(caps & PHY_CAP_AUTONEG))
        goto Exit;

    /* Check if EEE mode is configured */
    if ((ret = _phy_eee_mode_get(phy_dev, &mode)))
        goto Exit;

    /* Reset the EEE mode according to the phy capabilites, if it was set before */
    if (mode && (ret = _phy_eee_mode_set(phy_dev, caps)))
        goto Exit;

    /* Restart auto negotiation */
    val |= (1 << 9);
    PHY_WRITE(phy_dev, 0x07, 0xffe0, val);

Exit:
    return ret;
}

static int _phy_speed_set(phy_dev_t *phy_dev, phy_speed_t speed, phy_duplex_t duplex)
{
    int ret;
    uint32_t caps;

    if (speed == PHY_SPEED_UNKNOWN)
    {
        speed = PHY_SPEED_10000;
        duplex = PHY_DUPLEX_FULL;
    }

    if ((ret = _phy_caps_get_ex(phy_dev, CAPS_TYPE_ADVERTISE, &caps)))
        goto Exit;

    caps &= ~(PHY_CAP_100_HALF | PHY_CAP_100_FULL |
        PHY_CAP_1000_HALF | PHY_CAP_1000_FULL |
        PHY_CAP_2500 | PHY_CAP_5000 | PHY_CAP_10000);

    caps |= PHY_CAP_AUTONEG;

    switch (speed)
    {
    case PHY_SPEED_10000:
        caps |= PHY_CAP_10000;
    case PHY_SPEED_5000:
        caps |= PHY_CAP_5000;
    case PHY_SPEED_2500:
        caps |= PHY_CAP_2500;
    case PHY_SPEED_1000:
        caps |= PHY_CAP_1000_HALF | ((duplex == PHY_DUPLEX_FULL) ? PHY_CAP_1000_FULL : 0);
    case PHY_SPEED_100:
        caps |= PHY_CAP_100_HALF | ((duplex == PHY_DUPLEX_FULL) ? PHY_CAP_100_FULL : 0);
        break;
    default:
        printk("Ignoring unsupported speed\n");
        goto Exit;
        break;
    }

    if ((ret = _phy_caps_set(phy_dev, caps)))
        goto Exit;

Exit:
    return ret;
}

static int _phy_phyid_get(phy_dev_t *phy_dev, uint32_t *phyid)
{
    int ret;
    uint16_t phyid1, phyid2;

    PHY_READ(phy_dev, 0x01, 0x0002, &phyid1);
    PHY_READ(phy_dev, 0x01, 0x0003, &phyid2);

    *phyid = phyid1 << 16 | phyid2;
Exit:
    return ret;
}

static int _phy_set_mode(phy_dev_t *phy_dev, int line_side)
{
    int ret;
    uint16_t val1, val2, val3;

    val1 = line_side ? 0x0001 : 0x2004;
    val2 = line_side ? 0x0001 : 0x2004;
    val3 = line_side ? 0x1002 : 0x2004;

    /* Set base-pointer mode */
    PHY_WRITE(phy_dev, 0x1e, 0x4110, val1);
    PHY_WRITE(phy_dev, 0x1e, 0x4111, val2);
    PHY_WRITE(phy_dev, 0x1e, 0x4113, val3);

Exit:
    return ret;
}

extern void dsl_runner_ext3_phy_init(phy_dev_t *phy_dev);
/* #132: defined below (next to _bf_wrchk); used from the A-path early return. */
static void _bf_c45_matrix(void);

static int _phy_init(phy_dev_t *phy_dev)
{
    int ret, i;
    uint16_t val;
    phy_speed_t speed = PHY_SPEED_UNKNOWN;

    /* Reset the phy */
    PHY_WRITE(phy_dev, 0x01, 0x0000, 0x8000);

    /* Verify that the processor is running */
    i = 1000;
    do 
    {
        udelay(2000);
        PHY_READ(phy_dev, 0x01, 0x0000, &val);
        ret = (val != 0x2040);
    } while (ret && i--);

    if (ret)
        goto Exit;

    /* Set base-pointer mode to line side to access PMD/PCS/AN for BASE-T */
    if ((ret = _phy_set_mode(phy_dev, 1)))
        goto Exit;

    /* Set idle stuffing mode */
    if ((ret = _phy_idle_stuffing_mode_set(phy_dev, phy_dev->mii_type == PHY_MII_TYPE_XFI)))
        goto Exit;

    /* Enable Force Auto-MDIX mode */
    if ((ret = _phy_force_auto_mdix_set(phy_dev, 1)))
        goto Exit;

    /* Enable Ethernet@Wirespeed mode */
    if ((ret = _phy_eth_wirespeed_set(phy_dev, 1)))
        goto Exit;

    /* Set pair-swap mode */
    if ((ret = _phy_pair_swap_set(phy_dev, phy_dev->swap_pair)))
        goto Exit;

    /* Set XFI polarity */
    if ((ret = _phy_xfi_polarity_set(phy_dev, 0)))
        goto Exit;

    if ((ret = _phy_caps_set(phy_dev, PHY_CAP_PAUSE | PHY_CAP_REPEATER)))
        goto Exit;

    switch (phy_dev->mii_type)
    {
    case PHY_MII_TYPE_SGMII:
        speed = PHY_SPEED_1000;
        break;
    case PHY_MII_TYPE_HSGMII:
        speed = PHY_SPEED_2500;
        break;
    case PHY_MII_TYPE_XFI:
        speed = PHY_SPEED_10000;
        break;
    default:
        printk("Unsupported MII type: %d\n", phy_dev->mii_type);
        break;
    }

    if ((ret = _phy_speed_set(phy_dev, speed, PHY_DUPLEX_FULL)))
        goto Exit;
#if defined(DSL_RUNNER_DEVICE)
    dsl_runner_ext3_phy_init(phy_dev);
#endif

Exit:
    return ret;
}

extern phy_drv_t phy_drv_ext3;

static int inline _bus_read(uint32_t addr, uint16_t dev, uint16_t reg, uint16_t *val)
{
    return phy_drv_ext3.bus_drv->c45_read(addr, dev, reg, val);
}

/* #144: global write tracer.  Every c45/c22 WRITE issued by this driver goes
 * through _bus_write(), so numbering them here covers the whole file (scan,
 * land test, c45 matrix, wrchk, halt, upload, start ...) with one mechanism.
 * A cap keeps a 73,680-word upload from flooding the console: the first
 * BF_WR_DBG_MAX writes are printed, then a single suppression notice.
 */
#define BF_WR_DBG_MAX   64
static unsigned int bf_wr_seq;
static int bf_wr_dbg_left = BF_WR_DBG_MAX;

static int inline _bus_write(uint32_t addr, uint16_t dev, uint16_t reg, uint16_t val)
{
    int rc = phy_drv_ext3.bus_drv->c45_write(addr, dev, reg, val);

    if (bf_wr_dbg_left > 0)
    {
        bf_wr_seq++;
        bf_wr_dbg_left--;
        printk("BF-WRITE[%u]: %02x:%02x:0x%04x=0x%04x rc=%d\n",
               bf_wr_seq, (unsigned)addr, (unsigned)dev, (unsigned)reg,
               (unsigned)val, rc);
        if (bf_wr_dbg_left == 0)
            printk("BF-WRITE: further writes suppressed (cap %d); "
                   "use the BF-* step lines from here on\n", BF_WR_DBG_MAX);
    }

    return rc;
}

/* #144: read-only ID trace.  "closing" reports the LPORT MDIO CMD fail/busy bits
 * captured right after the reads (1 = the transaction did not complete cleanly).
 */
static void _bf_trace(const char *tag, uint32_t pa)
{
    uint16_t id1 = 0, id2 = 0;
    uint32_t cmd = 0;
    int fail = 0, busy = 0;
    int r1, r2;

    r1 = _bus_read(pa, 0x01, 0x0002, &id1);
    r2 = _bus_read(pa, 0x01, 0x0003, &id2);
    lport_mdio_snapshot(&cmd, &fail, &busy, NULL);
    printk("BF-TRACE[%s] id=0x%04x:0x%04x rc=%d/%d closing=%d\n",
           tag, id1, id2, r1, r2, (fail || busy) ? 1 : 0);
}

static uint32_t _bus_read_all(uint32_t phy_map, uint16_t dev, uint16_t reg, uint16_t val, uint32_t mask)
{
    uint32_t i, ret = 0;
    uint16_t _val;

    for (i = 0; i < 32; i++)
    {
        if (!(phy_map & (1 << i)))
            continue;

        if ((_bus_read(i, dev, reg, &_val)))
            continue;

        if ((_val & mask) == val)
            ret |= (1 << i);
    }

    return ret;
}

static int _bus_write_all(uint32_t phy_map, uint16_t dev, uint16_t reg, uint16_t val)
{
    int ret;
    uint32_t i;

    for (i = 0; i < 32; i++)
    {
        if (!(phy_map & (1 << i)))
            continue;

        if ((ret = _bus_write(i, dev, reg, val)))
            return ret;
    }

    return 0;
}


/*
 * ===== Blackfin B0 (BCM84891L/54991L, phyid1 == 0x3590) firmware load =====
 * Reverse engineered from the vendor 4.1.51 vmlinux (work/re_cfe/vmlinux_4151.bin),
 * function at VA 0xffffffc0004702a0 (halt/upload) + 0xffffffc0004708c0 (start/verify).
 * The vendor uses a *different* sequence than the Orca (8488x) path used above:
 *   - no global broadcast (0x1e:0x4117 = 0xf003 / 0x1e:0x4107 = 0x0401) prologue;
 *     each PHY is addressed explicitly through 0x1e:0x4107 = 0x0401 | (addr << 5);
 *   - 0x1e:0x4186 is written 0xffff8000 (not 0x8000) and written twice;
 *   - the GPHY microcode table (0x01:0xa817.. writes) is replaced by 5 writes
 *     with 0xa81b = 0x0001;
 *   - start = 0x01:0x8003 = 0, 0x01:0x0000 = 0x8000, then per-PHY 0x1e:0x4117 = 0xf001
 *     and 0x1e:0x8004 = 0x5555, then 0xa81a = 0xf000 / 0xa819 = 0x3000 /
 *     0xa81c = 0 / 0xa81b = 0x0020 / 0xa817 = 0x0009;
 *   - verify is the same: 0x01:0x0000 == 0x2040, then 0x1e:0x400d & 0xc000 == 0x4000.
 */
/*
 * ===== #114 bisect knobs for the Blackfin start sequence =====
 * bgw_bf_start  : -1 / omitted = run the whole start sequence (default behaviour)
 *                  0          = skip the start sequence entirely (baseline: firmware
 *                               loaded but core not started, MDIO must stay alive)
 *                  N > 0      = execute only the first N write steps of the start
 *                               sequence (1..9 on this board), print each step
 * bgw_bf_tgt    : PHY address used for the "global" (non per-PHY) start writes,
 *                 which are currently addressed to PHY 0. Set 30 (0x1e) to try the
 *                 real PHY address instead.
 * bgw_bf_delay_ms : delay after the last start write before the verify poll (100).
 * Kernel command line: bgw_bf_start=0 bgw_bf_tgt=30 bgw_bf_delay_ms=200
 */
#define BGW_BF_GLOBAL   0xffffffffu

/* #115: these live in vmlinux (this file is built-in) but must be settable from
 * the bcm_enet module: it exposes module_param_named() over these exported ints,
 * so 'insmod bcm_enet bgw_bf_start=N' works on a board whose kernel cmdline
 * cannot be changed. Defaults reproduce the full start sequence.
 */
int bgw_bf_start = -1;
EXPORT_SYMBOL(bgw_bf_start);
int bgw_bf_tgt = 0;
EXPORT_SYMBOL(bgw_bf_tgt);
int bgw_bf_delay_ms = 100;
EXPORT_SYMBOL(bgw_bf_delay_ms);
/* #116: after 0x4117 = 0xf001 the c45 channel to the PHY stops answering, so
 * the remaining start writes must go through the LPORT local (PMI) path.
 *   1 (default) = writes after step 3 use lport_serdes_reg_write()
 *   0           = keep everything on c45 (old behaviour, for comparison)
 * bgw_bf_local_dev = device_type used on the local path (default 0x1e)
 * bgw_bf_port      = LPORT port for the local path (default 4)
 */
int bgw_bf_local = 0;
EXPORT_SYMBOL(bgw_bf_local);
int bgw_bf_local_dev = 0x1e;
EXPORT_SYMBOL(bgw_bf_local_dev);
int bgw_bf_port = 4;
EXPORT_SYMBOL(bgw_bf_port);
/* #116: which LOCAL register decides "processor running" (see step 4 below) */
int bgw_bf_vrun = 0;
EXPORT_SYMBOL(bgw_bf_vrun);
/* #119: re-open the c45 window after the 0x4117 write / try another ordering.
 *   bgw_bf_reopen: 0=off, 1=write 0x4117=0xf003 (+msleep 50, then c45 probe),
 *                  2=0xf005, 3=same 0xf003 but as a "late" write
 *   bgw_bf_order : 0=vendor order (0x4117 before 0x8004/mailbox),
 *                  1=mailbox first, 0x4117 (start trigger) last
 */
int bgw_bf_reopen = 0;
EXPORT_SYMBOL(bgw_bf_reopen);
int bgw_bf_order = 3;   /* #141: 2 = old mixed sequence, 3 = vendor load_5499x (@0x46f4f0) */
EXPORT_SYMBOL(bgw_bf_order);
/* #147: devad used for the mailbox registers (a81a/a819/a81b/a81c/a817/a010).
 * Vendor load_5499x uses 0x01 for every one of them (mov w1,#0x1 at 0x46f708,
 * 0x46f760, 0x46f7b0, 0x46f810, 0x46f860, 0x46f900, 0x46fb04, 0x46fb34) and
 * 0x1e only for 80a6 / 4110 / 418c / 4188 / 4107 / 4117.  Kept as a knob so a
 * board test can prove it either way.
 */
int bgw_bf_mb_dev = 0x01;
EXPORT_SYMBOL(bgw_bf_mb_dev);
/* #147: halt register set.  0 = load_5499x (4110/418c/4188 only),
 * 1 = the other loader @0x4702a0 (adds 4181=0x17c, 4186=0xffff8000 twice,
 * 4181=0x40, 4181=0), 2 = both (load_5499x first). */
int bgw_bf_halt_set = 0;
EXPORT_SYMBOL(bgw_bf_halt_set);
/* #151: vendor load_5499x upload loop (0x46fad0..0x46fb74) writes the offset
 * registers a81a/a819 ONLY ONCE, before the loop (0x46fa70 / 0x46fa94), and
 * then exactly two C45 writes per firmware word:
 *     a81c = word >> 16        (0x46fafc..0x46fb20)
 *     a81b = word & 0xffff     (0x46fb38..0x46fb4c)
 * with no delay, no ready poll and no per-word address write (the PHY's write
 * pointer auto-increments).  0 (default) = vendor behaviour.  1 = resume the
 * offset before every word with the word index as the offset (experiment only).
 */
int bgw_bf_upaddr_each = 0;
EXPORT_SYMBOL(bgw_bf_upaddr_each);
/* #154: vendor phy_dev_enable() at 0xffffffc000470000 (ext3 ops table entry
 * 0xffffffc00065bd00).  Its 54991 branch (phyid & 0xffff0000 == 0x35900000,
 * cmp at 0x470028) sets 0x1e:0x401c bit8 (0x100) and the other families set
 * 0x1e:0x401a bit15; both then delay (0x418958) and read 0x1e:0x400e.
 * We never issued any of these writes.  1 = run it before the halt leg.
 */
int bgw_bf_401x = 1;
EXPORT_SYMBOL(bgw_bf_401x);
/* #158: 1 (default) = run the vendor load_5499x() copied verbatim;
 * 0 = the hand-written _bf_vendor_seq() reconstruction (A/B only).
 */
int bgw_bf_seq = 1;
EXPORT_SYMBOL(bgw_bf_seq);
/* #121: the last write (0x4117) value and the firmware-readback command code.
 *   bgw_bf_trigger: 0xf001 (default) / 0xf000 / 0xf011 / 0xf003 ...
 *   bgw_bf_rdcmd  : mailbox read command written to 0xa817 (default 0x0030)
 */
int bgw_bf_trigger = 0xf001;
EXPORT_SYMBOL(bgw_bf_trigger);
int bgw_bf_rdcmd = 0x0030;
EXPORT_SYMBOL(bgw_bf_rdcmd);
/* #122: where the upload words are written and whether the broadcast window is
 * opened first; bgw_bf_endian=1 swaps the hi/lo write order.
 *   bgw_bf_upaddr : PHY address used for the upload word writes (vendor: 0)
 *   bgw_bf_bcast  : 1 = open the broadcast window before halt
 *                   (0x1e:0x4117 = 0xf003, 0x1e:0x4107 = 0x0401, Orca prologue)
 *   bgw_bf_endian : 0 = a81c(hi) then a81b(lo) (vendor), 1 = swapped
 */
int bgw_bf_upaddr = 0;
EXPORT_SYMBOL(bgw_bf_upaddr);
int bgw_bf_bcast = 0;
EXPORT_SYMBOL(bgw_bf_bcast);
int bgw_bf_endian = 0;
EXPORT_SYMBOL(bgw_bf_endian);
/* #133: which (address, devad) pair the 73,680 upload words go to.
 *   0 = vendor:        addr 0 (broadcast), devad 0x01   -- our board answers rc=-3 for addr 0
 *   1 = real PHY:      addr 30,             devad 0x01   -- the only combination that MATCHed
 *   2 = real PHY + vendor window devad 0x1e (where 0x418x/0x400d live)
 */
int bgw_bf_upaddr_mode = 1;   /* #141: 1 = real PHY addr + devad 0x01 (addr 0 returns rc=-3 on this board) */
EXPORT_SYMBOL(bgw_bf_upaddr_mode);
/* #135: order variant.  0 = vendor order (0x4107 / 0x4186 x2 are written before
 * 0x8004 and before the mailbox); 1 = re-write 0x4107/0x4186 as the very last
 * writes immediately before the 0x4117 trigger.
 */
int bgw_bf_orderv = 0;
EXPORT_SYMBOL(bgw_bf_orderv);
/* #136: step bisect.  bgw_bf_skip = stop after the n-th instrumented write and
 * report the PHY ID there; bgw_bf_skip_upload = run halt only.  bgw_bf_up_cmd /
 * bgw_bf_up_first narrow down the upload command itself.
 */
int bgw_bf_skip = 0;
EXPORT_SYMBOL(bgw_bf_skip);
int bgw_bf_skip_upload = 0;
EXPORT_SYMBOL(bgw_bf_skip_upload);
int bgw_bf_up_cmd = 0x38;
EXPORT_SYMBOL(bgw_bf_up_cmd);
int bgw_bf_up_first = 0;
EXPORT_SYMBOL(bgw_bf_up_first);
/* #137: force the host-side MII type used for the ext3 PHY, to test whether the
 * XFI mode itself is what kills the clause-45 window.
 *   0 = keep whatever port_info gave us (XFI on this board)
 *   1 = XFI, 2 = HSGMII, 3 = SGMII
 */


/* #121: firmware read-back through the mailbox (0xa81a/a819 = address,
 * 0xa817 = command, then 0xa81b (lo) / 0xa81c (hi) per word).  Only meaningful
 * before the trigger write, i.e. while the c45 window is still open.
 */
/* #145: write+read-back of one register on the real PHY address, one line so the
 * log shows whether the write landed (c45 writes into the private window are the
 * ones that silently do nothing).
 */
static void _bf_rb(uint32_t pa, uint16_t dev, uint16_t reg, uint16_t val)
{
    uint16_t rd = 0;
    int rw, rr;

    rw = _bus_write(pa, dev, reg, val);
    rr = _bus_read(pa, dev, reg, &rd);
    printk("BF-RB: %u:%02x:0x%04x wrote=0x%04x read=0x%04x (w_rc=%d r_rc=%d) %s\n",
           pa, (unsigned)dev, (unsigned)reg, (unsigned)val, (unsigned)rd, rw, rr,
           (rr == 0 && rd == val) ? "MATCH" : "differs");
}

/* #145: read one firmware word back through the mailbox protocol
 * (a81a = offset[31:16], a819 = offset[15:0], a817 = read cmd, then a81b/a81c).
 */
static int _bf_fw_word_readback(uint32_t pa, uint32_t word_off, uint32_t *out)
{
    uint16_t lo = 0, hi = 0;
    int rl, rh;

    _bus_write(pa, 0x01, 0xa81a, (uint16_t)(word_off >> 16));
    _bus_write(pa, 0x01, 0xa819, (uint16_t)(word_off & 0xffff));
    _bus_write(pa, 0x01, 0xa817, (uint16_t)bgw_bf_rdcmd);
    rl = _bus_read(pa, 0x01, 0xa81b, &lo);
    rh = _bus_read(pa, 0x01, 0xa81c, &hi);
    _bus_write(pa, 0x01, 0xa817, 0x0000);

    if (rl || rh)
        return -1;

    *out = ((uint32_t)hi << 16) | lo;
    return 0;
}

/* #145: after the upload, verify words 0/1/2 and the last two against the blob. */
static void _bf_up_verify(phy_desc_t *phy, uint32_t pa)
{
    uint32_t words = phy->firmware->size / 4;
    uint32_t offs[5];
    int i;

    if (!words)
        return;

    offs[0] = 0; offs[1] = 1; offs[2] = 2; offs[3] = words - 2; offs[4] = words - 1;

    printk("BF-UP-RB: verifying 5 words via mailbox (rdcmd=0x%04x), blob=%u words\n",
           (unsigned)bgw_bf_rdcmd, (unsigned)words);

    for (i = 0; i < 5; i++)
    {
        uint32_t got = 0;
        uint32_t want = phy->firmware->data[offs[i]];
        int rc = _bf_fw_word_readback(pa, offs[i], &got);

        printk("BF-UP-RB[off=%u]: 0x%08x (want 0x%08x, rc=%d) %s\n",
               (unsigned)offs[i], (unsigned)got, (unsigned)want, rc,
               (rc == 0 && got == want) ? "OK" : "MISMATCH");
    }
}

static void _bf_fw_readback(phy_desc_t *phy, uint32_t phy_addr)
{
    uint32_t k;
    uint16_t lo = 0, hi = 0;
    int rl, rh;

    printk("BF-FW: read-back via mailbox (cmd=0x%04x), expect word[0]=0x%08x\n",
           bgw_bf_rdcmd, (unsigned)phy->firmware->data[0]);

    _bus_write(phy_addr, 0x01, 0xa81a, 0x0000);
    _bus_write(phy_addr, 0x01, 0xa819, 0x0000);
    _bus_write(phy_addr, 0x01, 0xa817, (uint16_t)bgw_bf_rdcmd);

    for (k = 0; k < 4; k++)
    {
        rl = _bus_read(phy_addr, 0x01, 0xa81b, &lo);
        rh = _bus_read(phy_addr, 0x01, 0xa81c, &hi);
        printk("BF-FW: word[%u] = 0x%04x%04x (a81c rc=%d=0x%04x, a81b rc=%d=0x%04x)\n",
               k, hi, lo, rh, hi, rl, lo);
    }

    _bus_write(phy_addr, 0x01, 0xa817, 0x0000);
}

/* #121: post-trigger access matrix -- is the PHY really dead, or just switched
 * back to clause-22 / a different device address?
 */
static void _bf_post_probe(uint32_t phy_addr)
{
    static const uint16_t c22_regs[] = { 0x0000, 0x0001, 0x0002, 0x0003 };
    static const uint16_t c45_devs[] = { 0x01, 0x1e, 0x1f };
    static const uint16_t c45_regs[] = { 0x0000, 0x400d, 0x4188, 0x4117 };
    uint32_t i, j;
    uint16_t v = 0;
    int rc;

    printk("BF-POST: after the trigger write, probing C22 and C45\n");

    for (i = 0; i < 4; i++)
    {
        rc = lport_mdio22_rd((uint16_t)phy_addr, c22_regs[i], &v);
        printk("BF-POST[c22 addr=%u reg=0x%04x]: rc=%d val=0x%04x\n", phy_addr, c22_regs[i], rc, v);
    }
    for (i = 0; i < 2; i++)
    {
        rc = lport_mdio22_rd(0, (uint16_t)i, &v);
        printk("BF-POST[c22 addr=0 reg=0x%04x]: rc=%d val=0x%04x\n", (uint16_t)i, rc, v);
    }
    for (i = 0; i < 3; i++)
    {
        for (j = 0; j < 4; j++)
        {
            rc = lport_mdio45_rd((uint16_t)phy_addr, c45_devs[i], c45_regs[j], &v);
            printk("BF-POST[c45 addr=%u dev=0x%02x reg=0x%04x]: rc=%d val=0x%04x\n",
                   phy_addr, c45_devs[i], c45_regs[j], rc, v);
        }
    }
}


static int _bf_start_n;

static int __init bgw_bf_start_setup(char *s)
{
    int v;
    if (!s || kstrtoint(s, 0, &v))
        return 0;
    bgw_bf_start = v;
    return 1;
}
static int __init bgw_bf_tgt_setup(char *s)
{
    int v;
    if (!s || kstrtoint(s, 0, &v))
        return 0;
    bgw_bf_tgt = v;
    return 1;
}
static int __init bgw_bf_delay_setup(char *s)
{
    int v;
    if (!s || kstrtoint(s, 0, &v))
        return 0;
    bgw_bf_delay_ms = v;
    return 1;
}
__setup("bgw_bf_start=", bgw_bf_start_setup);
__setup("bgw_bf_tgt=", bgw_bf_tgt_setup);
__setup("bgw_bf_delay_ms=", bgw_bf_delay_setup);

/* One step of the start sequence, with bisect budget + per-step tracing. */
static int _bf_start_write_ex(uint32_t per_phy, uint16_t dev, uint16_t reg, uint16_t val, int use_local)
{
    uint32_t addr = per_phy;
    int idx = ++_bf_start_n;
    int budget = (bgw_bf_start < 0) ? 0x7fffffff : bgw_bf_start;
    int rc, prc;
    uint16_t pid = 0;
    uint32_t cmd = 0;
    int fail = -1, busy = -1;
    uint16_t data = 0;

    if (idx > budget) {
        printk("BF-START[%d]: SKIPPED (budget %d) addr=%u devad=0x%02x regad=0x%04x val=0x%04x\n",
               idx, budget, addr, dev, reg, val);
        return 0;
    }

    /* #115 fix: the sentinel must never reach lport_mdio45_wr(); in #114 the
     * default (bgw_bf_tgt = -1) passed 0xffffffff as the PHY address and every
     * "global" write failed with rc=-3 before it reached the PHY.
     */
    if (per_phy == BGW_BF_GLOBAL)
        addr = (bgw_bf_tgt >= 0) ? (uint32_t)bgw_bf_tgt : 0;

    if (use_local) {
        rc = lport_serdes_reg_write((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, reg, val);
        printk("BF-START[%d]: addr=n/a devad=0x%02x regad=0x%04x val=0x%04x layer=lport_local_wr(PMI port=%d lane=%d) rc=%d\n",
               idx, (uint16_t)bgw_bf_local_dev, reg, val, bgw_bf_port,
               lport_serdes_lane_of_port((uint32_t)bgw_bf_port), rc);
    } else {
        rc = _bus_write(addr, dev, reg, val);
        printk("BF-START[%d]: addr=%u devad=0x%02x regad=0x%04x val=0x%04x layer=c45_write->lport_mdio45_wr rc=%d\n",
               idx, addr, dev, reg, val, rc);
    }

    /* #115: probe after EVERY write (not just the first ones) so one log run
     * pinpoints the write that kills the PHY's MDIO responder.
     */
    {
        uint16_t r4117 = 0, r8004 = 0, r4181 = 0, r400d = 0;
        int rc4117, rc8004, rc4181, rc400d;

        prc = _bus_read(0x1e, 0x01, 0x0002, &pid);
        lport_mdio_snapshot(&cmd, &fail, &busy, &data);

        rc4117 = _bus_read(0x1e, 0x1e, 0x4117, &r4117);
        rc8004 = _bus_read(0x1e, 0x1e, 0x8004, &r8004);
        rc4181 = _bus_read(0x1e, 0x1e, 0x4181, &r4181);
        rc400d = _bus_read(0x1e, 0x1e, 0x400d, &r400d);

        {
            uint16_t l4117 = 0, l8004 = 0, l4181 = 0, l400d = 0, la817 = 0;
            int lr4117, lr8004, lr4181, lr400d, lra817;

            lr4117 = lport_serdes_reg_read((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, 0x4117, &l4117);
            lr8004 = lport_serdes_reg_read((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, 0x8004, &l8004);
            lr4181 = lport_serdes_reg_read((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, 0x4181, &l4181);
            lr400d = lport_serdes_reg_read((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, 0x400d, &l400d);
            lra817 = lport_serdes_reg_read((uint32_t)bgw_bf_port, (uint16_t)bgw_bf_local_dev, 0xa817, &la817);

            printk("BF-START[%d]: probe(c45) rc=%d id1=0x%04x | cmd=0x%08x fail=%d busy=%d data=0x%04x\n",
                   idx, prc, pid, cmd, fail, busy, data);
            printk("BF-START[%d]: rb(c45) 4117=0x%04x(rc%d) 8004=0x%04x(rc%d) 4181=0x%04x(rc%d) 400d=0x%04x(rc%d)\n",
                   idx, r4117, rc4117, r8004, rc8004, r4181, rc4181, r400d, rc400d);
            printk("BF-START[%d]: rb(local) 4117=0x%04x(rc%d) 8004=0x%04x(rc%d) 4181=0x%04x(rc%d) 400d=0x%04x(rc%d) a817=0x%04x(rc%d)\n",
                   idx, l4117, lr4117, l8004, lr8004, l4181, lr4181, l400d, lr400d, la817, lra817);
        }
    }

    return rc;
}

static int _bf_start_write(uint32_t per_phy, uint16_t dev, uint16_t reg, uint16_t val)
{
    return _bf_start_write_ex(per_phy, dev, reg, val, 0);
}

/* #123: a write that also reports the LPORT MDIO CMD status, because
 * lport_mdio45_wr() returns 0 even when the PHY never ACKed (the "false
 * success" seen in #122: ok=73680 bad=0 but nothing landed).
 */
static int _bus_write_ck(uint32_t addr, uint16_t dev, uint16_t reg, uint16_t val,
                         int *cmd_fail, int *cmd_busy, uint32_t *cmd_word)
{
    int rc;
    uint16_t data = 0;
    uint32_t pre = 0;
    int pf = 0, pb = 0;

    /* #124: print the whole 32-bit CMD before and after the write so the board
     * shows exactly which field the hardware refused to latch.
     */
    lport_mdio_snapshot(&pre, &pf, &pb, &data);
    printk("BF-WR: reg=0x%04x val=0x%04x addr=%u dev=0x%02x cmd_pre=0x%08x(pre_data=0x%04x)\n",
           reg, val, addr, dev, pre, data);

    rc = _bus_write(addr, dev, reg, val);

    data = 0;
    lport_mdio_snapshot(cmd_word, cmd_fail, cmd_busy, &data);
    printk("BF-WR: reg=0x%04x val=0x%04x cmd_post=0x%08x(post_data=0x%04x) fail=%d busy=%d rc=%d\n",
           reg, val, *cmd_word, data, *cmd_fail, *cmd_busy, rc);
    return rc;
}

/* #123: can we land a word in the PHY's mailbox registers at all?
 * Not part of the firmware sequence -- pure read/write test.
 */
/* #128: 16-bit port characterisation.
 *  sticky1 = bits that read back 1 after writing a single 1 (walking-1)
 *  clr0    = bits that read back 0 after writing a single 0 (walking-0)
 *  writable_mask = sticky1 & clr0  -> bits that really follow the written value
 */
static uint16_t _bf_mask16(uint32_t addr, uint16_t reg, uint16_t *sticky1, uint16_t *clr0)
{
    uint32_t b;
    uint16_t rd = 0;
    uint16_t s1 = 0, c0 = 0;

    for (b = 0; b < 16; b++)
    {
        _bus_write(addr, 0x1e, reg, (uint16_t)(1u << b));
        if (_bus_read(addr, 0x1e, reg, &rd) == 0 && (rd & (1u << b)))
            s1 |= (uint16_t)(1u << b);
    }

    for (b = 0; b < 16; b++)
    {
        _bus_write(addr, 0x1e, reg, (uint16_t)~(1u << b));
        if (_bus_read(addr, 0x1e, reg, &rd) == 0 && !(rd & (1u << b)))
            c0 |= (uint16_t)(1u << b);
    }

    if (sticky1)
        *sticky1 = s1;
    if (clr0)
        *clr0 = c0;

    return (uint16_t)(s1 & c0);
}

static void _bf_mask_report(uint32_t addr, uint16_t reg, const char *tag)
{
    uint16_t s1 = 0, c0 = 0, m, rd;
    uint16_t v;

    m = _bf_mask16(addr, reg, &s1, &c0);

    _bus_write(addr, 0x1e, reg, 0xffff);
    _bus_read(addr, 0x1e, reg, &v);
    printk("BF-MASK[%s 0x%04x] sticky1=0x%04x clr0=0x%04x writable=0x%04x  ffff->0x%04x", tag, reg, s1, c0, m, v);
    _bus_write(addr, 0x1e, reg, 0x0000);
    _bus_read(addr, 0x1e, reg, &v);
    printk(" 0000->0x%04x", v);
    _bus_write(addr, 0x1e, reg, 0x5555);
    _bus_read(addr, 0x1e, reg, &v);
    printk(" 5555->0x%04x", v);
    _bus_write(addr, 0x1e, reg, 0xaaaa);
    _bus_read(addr, 0x1e, reg, &v);
    printk(" aaaa->0x%04x %s\n", v, (m == 0xffff) ? "FULL16 <== data port candidate" : "");

    (void)rd;
}

/* #130: same-path write/read check.
 * The #128 mask scan saw 0x4190/0x4192 as FULL16 *before* the halt sequence,
 * while the upload (after halt) reads back zeros.  This prints the exact
 * (addr, devad, regad, op) used plus the value written/read in each phase, so
 * we can tell whether the halt writes (0x4107 window select etc.) move the
 * register window away from the PHY.
 */
/* #132: for every (addr, devad, reg) combination write a safe pattern with the
 * clause-45 write path and read it straight back.  MATCH proves the write path is
 * functional for that combination; a full sweep of MISMATCH means our c45 write
 * itself is broken (then lport_mdio45_wr vs the vendor must be diffed).
 */
static void _bf_c45_matrix(void)
{
    static const uint32_t addrs[] = { 30, 0 };          /* 30 = real PHY, 0 = "broadcast" used by vendor upload */
    static const uint32_t devs[]  = { 0x01, 0x1e };
    static const uint16_t regs[]  = { 0x0080, 0x8000, 0x8002, 0x8003,
                                      0xa81a, 0xa81c, 0x4180, 0x4190 };
    int ai, di, ri;
    int matches = 0, total = 0;

    if (!bgw_bf_c45test)
    {
        printk("BF-C45: disabled (bgw_bf_c45test=0)\n");
        return;
    }

    printk("BF-C45: clause-45 write capability matrix (write 0xa55a, read back immediately)\n");

    for (ai = 0; ai < 2; ai++)
    {
        for (di = 0; di < 2; di++)
        {
            for (ri = 0; ri < (int)(sizeof(regs) / sizeof(regs[0])); ri++)
            {
                uint16_t old = 0, rd = 0;
                int r0, rw, rr;
                int match;

                r0 = _bus_read(addrs[ai], (uint16_t)devs[di], regs[ri], &old);
                rw = _bus_write(addrs[ai], (uint16_t)devs[di], regs[ri], 0xa55a);
                rr = _bus_read(addrs[ai], (uint16_t)devs[di], regs[ri], &rd);
                match = (rr == 0 && rd == 0xa55a);

                printk("BF-C45[addr=%u devad=0x%02x reg=0x%04x] pre=0x%04x(rc%d) wrote=0xa55a(rc%d) "
                       "read=0x%04x(rc%d) %s\n",
                       addrs[ai], (uint16_t)devs[di], regs[ri], old, r0, rw, rd, rr,
                       match ? "MATCH" : "MISMATCH");

                total++;
                if (match)
                    matches++;

                /* restore whatever was there (best effort) */
                if (r0 == 0 && !match)
                    _bus_write(addrs[ai], (uint16_t)devs[di], regs[ri], old);
            }
        }
    }

    printk("BF-C45: MATCH %d/%d -- %s\n", matches, total,
           matches ? "c45 write path WORKS for the matching combinations"
                   : "no combination matched: the clause-45 WRITE path is not taking effect");
}

static void _bf_wrchk(uint32_t addr, const char *phase)
{
    static const uint16_t regs[] = { 0x4190, 0x4192 };
    int i;
    uint16_t rd = 0;
    int rc;

    for (i = 0; i < 2; i++)
    {
        rc = _bus_write(addr, 0x1e, regs[i], 0xa55a);
        {
            int rr = _bus_read(addr, 0x1e, regs[i], &rd);
            printk("BF-WRCHK[%s] op=c45 addr=%u devad=0x1e regad=0x%04x wrote=0xa55a read=0x%04x wrc=%d rdc=%d %s\n",
                   phase, addr, regs[i], rd, rc, rr,
                   (rr == 0 && rd == 0xa55a) ? "MATCH" : "MISMATCH");
        }
    }
}

static void _bf_mask_scan(uint32_t addr)
{
    uint16_t reg, rd, s1, c0, m;
    int nfull = 0;

    if (!bgw_bf_maskscan)
    {
        printk("BF-MASK: disabled (bgw_bf_maskscan=0)\n");
        return;
    }

    printk("BF-MASK: characterising 0x4180/0x4182 on addr=%u devad=0x1e\n", addr);
    _bf_mask_report(addr, 0x4180, "port");
    _bf_mask_report(addr, 0x4182, "port");

    printk("BF-MASK: sweeping 0x4188..0x41fe (step 2) for a full-16-bit port\n");
    for (reg = 0x4188; reg < 0x4200; reg += 2)
    {
        m = _bf_mask16(addr, reg, &s1, &c0);
        if (m == 0xffff)
        {
            _bus_write(addr, 0x1e, reg, 0xa55a);
            _bus_read(addr, 0x1e, reg, &rd);
            printk("BF-MASK: FULL16 0x%04x (sticky1=0x%04x clr0=0x%04x, 0xa55a->0x%04x)\n", reg, s1, c0, rd);
            nfull++;
        }
    }

    printk("BF-MASK: sweeping 0x8000..0x800e (step 2)\n");
    for (reg = 0x8000; reg < 0x8010; reg += 2)
    {
        m = _bf_mask16(addr, reg, &s1, &c0);
        if (m)
            printk("BF-MASK: 0x%04x writable=0x%04x (sticky1=0x%04x clr0=0x%04x)\n", reg, m, s1, c0);
        if (m == 0xffff)
        {
            _bus_write(addr, 0x1e, reg, 0xa55a);
            _bus_read(addr, 0x1e, reg, &rd);
            printk("BF-MASK: FULL16 0x%04x (0xa55a->0x%04x)\n", reg, rd);
            nfull++;
        }
    }

    printk("BF-MASK: done, FULL16 candidates=%d\n", nfull);
}

/* #133: after the start trigger, read the ONE thing the vendor checks with
 * "CRC: OK".  Vendor evidence (vmlinux_4151.bin):
 *   0xffffffc000470bf0:  mov w4,#0xc000
 *   0xffffffc000470bf4:  mov w3,#0x4000
 *   0xffffffc000470bf8:  mov w2,#0x400d      ; regad
 *   0xffffffc000470bfc:  mov w1,#0x1e        ; devad
 *   0xffffffc000470c00:  mov w0,w28          ; address BITMASK of the PHYs
 *   0xffffffc000470c04:  bl  0xffffffc00046f260
 *   0xffffffc000470c08:  cmp w28,w0          ; all requested PHYs matched?
 * 0xffffffc00046f260 is _bus_read_all(addr_mask, devad, regad, expect, mask):
 * it walks every set bit i of addr_mask, calls bus->read(i, devad, regad, &v),
 * and returns the mask of addresses whose (v & mask) == expect.  So the vote is
 * "c45 addr=<phy> devad=0x1e reg=0x400d, (val & 0xc000) == 0x4000", polled up
 * to 1001 times with a 4784 us delay (see 0xffffffc000470be0 mov x0,#0x12b0).
 */
/* #135: read the state BEFORE the start trigger -- this is the only window where
 * the c45 channel is known to still answer (after 0x4117 everything reads 0).
 *   - 0x01:0x0002 = PHY ID1: must still be 0x3590
 *   - 0x01:0x0000 = running/mode: expect 0x8000 (reset released but core not running)
 *   - 0x1e:0x400d, mask 0xc000, expect 0x4000 = the vendor's firmware CRC vote
 */
static void _bf_pre_trigger_report(uint32_t phy_addr)
{
    uint16_t id1 = 0, id2 = 0, reg0 = 0, crc = 0;
    int r1, r2, r0, rc4;

    r1 = _bus_read(phy_addr, 0x01, 0x0002, &id1);
    r2 = _bus_read(phy_addr, 0x01, 0x0003, &id2);
    r0 = _bus_read(phy_addr, 0x01, 0x0000, &reg0);
    rc4 = _bus_read(phy_addr, 0x1e, 0x400d, &crc);

    printk("BF-PRE-TRIGGER: addr=%u PHY ID = 0x%04x:0x%04x (rc%d/%d) -> %s\n",
           phy_addr, id1, id2, r1, r2,
           (r1 == 0 && r2 == 0 && id1 == 0x3590 && id2 == 0x5085) ? "still 0x3590:5085 (window alive)"
                                                                : "NOT the expected 3590:5085");
    printk("BF-PRE-TRIGGER: addr=%u 0x01:0x0000 = 0x%04x (rc%d) expect 0x8000 (reset released, core idle)\n",
           phy_addr, reg0, r0);
    printk("BF-PRE-TRIGGER: addr=%u 0x1e:0x400d = 0x%04x (rc%d) &0xc000==0x4000 -> %s\n",
           phy_addr, crc, rc4,
           (rc4 == 0 && (crc & 0xc000) == 0x4000) ? "CRC GOOD before trigger (RAM loaded + verified; only the core is held)"
                                                  : "CRC not OK before trigger");
}

static void _bf_state_report(uint32_t phy_addr)
{
    static const struct { uint16_t dev; uint16_t reg; const char *what; } probe[] = {
        { 0x01, 0x0000, "running/mode (expect 0x2040)" },
        { 0x01, 0x0001, "status" },
        { 0x01, 0x0002, "id" },
        { 0x01, 0x8000, "ext3 ctrl 0x8000" },
        { 0x01, 0x8002, "ext3 ctrl 0x8002" },
        { 0x01, 0x8003, "ext3 ctrl 0x8003" },
        { 0x1e, 0x400d, "CRC/mask 0xc000==0x4000 (vendor vote)" },
        { 0x1e, 0x4188, "halt/link word" },
        { 0x1e, 0x4181, "halt word" },
    };
    uint16_t reg0 = 0, crc = 0;
    int rr0 = -1, rrc = -1;
    int t;
    int i;

    printk("BF-STATE: after trigger, single-shot reads on addr %u (vendor vote channel)\n", phy_addr);

    /* poll reg0 like the vendor polls (1001 x 4784us); we cap at 100 rounds */
    for (t = 0; t < 100; t++)
    {
        rr0 = _bus_read(phy_addr, 0x01, 0x0000, &reg0);
        if (rr0 == 0 && reg0 == 0x2040)
            break;
        udelay(4784);
    }
    printk("BF-STATE: %u:0x01:0x0000 = 0x%04x (rc%d after %d rounds) %s\n",
           phy_addr, reg0, rr0, t, (rr0 == 0 && reg0 == 0x2040) ? "RUNNING" : "NOT RUNNING (expect 0x2040)");

    rrc = _bus_read(phy_addr, 0x1e, 0x400d, &crc);
    printk("BF-STATE: %u:0x1e:0x400d = 0x%04x (rc%d) &0xc000==0x4000 -> %s\n",
           phy_addr, crc, rrc,
           (rrc == 0 && (crc & 0xc000) == 0x4000) ? "GOOD (vendor would print CRC: OK)"
                                                  : "BAD/UNKNOWN (no CRC: OK)");

    for (i = 0; i < (int)(sizeof(probe) / sizeof(probe[0])); i++)
    {
        uint16_t v = 0;
        int rc = _bus_read(phy_addr, probe[i].dev, probe[i].reg, &v);
        printk("BF-STATE[%u:0x%02x:0x%04x] = 0x%04x rc=%d  (%s)\n",
               phy_addr, probe[i].dev, probe[i].reg, v, rc, probe[i].what);
    }

    /* C22 is expected to fail (clause-45 only PHY) -- record it anyway */
    {
        uint16_t v = 0;
        int rc = lport_mdio22_rd(phy_addr, 0, &v);
        printk("BF-STATE[c22 %u:0x00] = 0x%04x rc=%d (clause-22, expected to fail)\n", phy_addr, v, rc);
        rc = lport_mdio22_rd(phy_addr, 1, &v);
        printk("BF-STATE[c22 %u:0x01] = 0x%04x rc=%d (clause-22, expected to fail)\n", phy_addr, v, rc);
    }
}

static void _bf_land_test(uint32_t phy_addr)
{
    static const uint16_t devs[] = { 0x01, 0x1e };
    static const uint32_t addrs[] = { 0, 30 };
    int di, ai, rc;
    int cf = -1, cb = -1;
    uint32_t cw = 0;
    uint16_t rb = 0;
    int rr;

    {
        extern int lport_mdio_preload;
        extern int lport_mdio_datashift;
        printk("BF-LAND: mailbox landing test (a81c=0x1234, a81b=0x5678) preload=%d datashift=%d\n",
               lport_mdio_preload, lport_mdio_datashift);
    }

    for (di = 0; di < 2; di++)
    {
        for (ai = 0; ai < 2; ai++)
        {
            rc = _bus_write_ck(addrs[ai], devs[di], 0xa81c, 0x1234, &cf, &cb, &cw);
            printk("BF-LAND[addr=%u devad=0x%02x reg=0xa81c]: wrote=0x1234 rc=%d cmd=0x%08x fail=%d busy=%d\n",
                   addrs[ai], devs[di], rc, cw, cf, cb);
            rc = _bus_write_ck(addrs[ai], devs[di], 0xa81b, 0x5678, &cf, &cb, &cw);
            printk("BF-LAND[addr=%u devad=0x%02x reg=0xa81b]: wrote=0x5678 rc=%d cmd=0x%08x fail=%d busy=%d\n",
                   addrs[ai], devs[di], rc, cw, cf, cb);

            rr = _bus_read(addrs[ai], devs[di], 0xa81c, &rb);
            printk("BF-LAND[addr=%u devad=0x%02x reg=0xa81c]: readback=0x%04x rc=%d (expect 0x1234)\n",
                   addrs[ai], devs[di], rb, rr);
            rr = _bus_read(addrs[ai], devs[di], 0xa81b, &rb);
            printk("BF-LAND[addr=%u devad=0x%02x reg=0xa81b]: readback=0x%04x rc=%d (expect 0x5678)\n",
                   addrs[ai], devs[di], rb, rr);
        }
    }

    /* #125: scan the 0x4180..0x4187 window on devad 0x1e -- on the board only
     * 0x4181 kept anything (0x1234 -> 0x0234), so its neighbours are the other
     * candidates for a "data port" that actually retains a payload.
     */
    {
        int r;
        uint16_t reg;
        for (reg = 0x4180; reg < 0x4188; reg++)
        {
            uint16_t rd = 0;
            _bus_write(phy_addr, 0x1e, reg, (uint16_t)(0x1200 + (reg & 0xff)));
            r = _bus_read(phy_addr, 0x1e, reg, &rd);
            printk("BF-418X[0x%04x]: wrote=0x%04x readback=0x%04x rc=%d %s\n",
                   reg, (uint16_t)(0x1200 + (reg & 0xff)), rd, r,
                   (rd == (uint16_t)(0x1200 + (reg & 0xff))) ? "RETAINS" : "lost");
        }
    }

    /* the same test through the "data port" candidate 0x4181 / 0x4186 pair */
    rc = _bus_write_ck(phy_addr, 0x1e, 0x4181, 0x1234, &cf, &cb, &cw);
    printk("BF-LAND[addr=%u devad=0x1e reg=0x4181]: wrote=0x1234 rc=%d cmd=0x%08x fail=%d busy=%d\n",
           phy_addr, rc, cw, cf, cb);
    rr = _bus_read(phy_addr, 0x1e, 0x4181, &rb);
    printk("BF-LAND[addr=%u devad=0x1e reg=0x4181]: readback=0x%04x rc=%d\n", phy_addr, rb, rr);
}

/* #136: after every instrumented write, does the PHY still answer its own ID?
 * The #135 board run showed the ID is already 0x0000:0x0000 BEFORE the 0x4117
 * trigger, so the offender is somewhere in halt/mailbox/upload.  This walks the
 * sequence one step at a time and stops where the ID dies.
 */
static int _bf_step_no;

/* #137: baseline probe -- same three reads as _bf_idcheck but it does NOT consume a
 * bisect step number and never stops the sequence.  Used to answer "was the PHY
 * already unresponsive before we wrote anything?".
 */
static void _bf_baseline(uint32_t pa, const char *tag)
{
    uint16_t id1 = 0, id2 = 0, crc = 0;
    int r1, r2, rc;
    int ok;

    r1 = _bus_read(pa, 0x01, 0x0002, &id1);
    r2 = _bus_read(pa, 0x01, 0x0003, &id2);
    rc = _bus_read(pa, 0x1e, 0x400d, &crc);
    ok = (r1 == 0 && r2 == 0 && id1 == 0x3590 && id2 == 0x5085);

    printk("BF-BASE[%s]: addr=%u id=0x%04x:0x%04x (rc%d/%d) 400d=0x%04x (rc%d) %s\n",
           tag, pa, id1, id2, r1, r2, crc, rc,
           ok ? "PHY answers (window alive)" : "PHY ALREADY SILENT (0x0000:0x0000)");
}

static int _bf_idcheck(uint32_t pa, const char *desc)
{
    uint16_t id1 = 0, id2 = 0, crc = 0;
    int r1, r2, rc;
    int ok;

    _bf_step_no++;
    r1 = _bus_read(pa, 0x01, 0x0002, &id1);
    r2 = _bus_read(pa, 0x01, 0x0003, &id2);
    rc = _bus_read(pa, 0x1e, 0x400d, &crc);
    ok = (r1 == 0 && r2 == 0 && id1 == 0x3590 && id2 == 0x5085);

    printk("BF-IDSTEP[%d]: after %s id=0x%04x:0x%04x (rc%d/%d) 400d=0x%04x(rc%d) %s\n",
           _bf_step_no, desc, id1, id2, r1, r2, crc, rc, ok ? "ok" : "FAILED");

    if (bgw_bf_skip > 0 && _bf_step_no >= bgw_bf_skip)
    {
        printk("BF-SKIP: stopping after step %d (%s); bgw_bf_skip=%d\n",
               _bf_step_no, desc, bgw_bf_skip);
        return -1;
    }
    return 0;
}

/* #146: vendor-faithful 5499x load sequence, transcribed from load_5499x at
 * VA 0xffffffc00046f4f0 in work/re_cfe/vmlinux_4151.bin (load base
 * 0xffffffc000080000).  All addresses/devads are the vendor's own immediates
 * (see work/bf-upload-diff.md for the instruction-by-instruction table).
 *
 *   per PHY (bit set in phy->map):
 *     0x01:a81a = 0xf000        (0xfffff000 -> 16 bit)
 *     0x01:a819 = 0x3000
 *     0x01:a81c = 0x0000
 *     0x01:a81b = 0x0121        <-- NOT 0x0020
 *     0x01:a817 = 0x0009
 *     0x1e:80a6 = 0x0000        <-- we never wrote this
 *     0x01:a010 = 0x0000        <-- we never wrote this
 *     0x01:0000 = 0x8000        (soft reset, per-PHY address, AFTER the mailbox init)
 *     0x1e:4110 = 0x0001        <-- we never wrote this
 *     0x1e:4107 = 0x0401 | (addr << 5)
 *   then (once, for the PHY being loaded):
 *     printk "Upload the firmware into the on-chip memory"
 *     0x01:a81a = 0x0000, 0x01:a819 = 0x0000, 0x01:a817 = 0x0038
 *     for each of the 73680 words: 0x01:a81c = word >> 16, 0x01:a81b = word
 *     0x01:a817 = 0x0000
 *   then per PHY:
 *     0x1e:4117 = 0xf001
 *   then verify: up to 1001 x udelay(4784 us) until 0x01:0000 == 0x2040
 *   then CRC:    0x1e:400d & 0xc000 == 0x4000
 */
/* #148: "did the write land?" probe.  Reads one register through BOTH devads so
 * one boot log answers "which devad is the mailbox window on".
 *
 * Return-value semantics of _bus_read() -> bus_drv->c45_read ->
 * bus_6858_lport_c45_read -> lport_mdio45_rd() (shared/opensource/drv/lport/
 * lport_mdio.c:718):
 *   rc == 0  : the MDIO controller completed the clause-45 ADDRESS phase and
 *              the READ phase with fail==0 and start_busy==0 (10 us poll loop),
 *              and *data is the CMD register's data field.
 *              It means "the transaction was acknowledged without an MDIO
 *              error"; it does NOT prove the PHY decoded that devad/regad --
 *              an unsupported combination can still complete and return
 *              0x0000/0xffff.  Hence we always print the value.
 *   rc != 0  : LPORT_ERR_IO (-3) from "interface not ready", "too many
 *              retries" or "fail/busy set".
 */
static void _bf_mb_rb(uint32_t pa, uint16_t reg, uint16_t wrote, const char *tag)
{
    uint16_t r01 = 0xdead, r1e = 0xdead;
    int rc01 = _bus_read(pa, 0x01, reg, &r01);
    int rc1e = _bus_read(pa, 0x1e, reg, &r1e);

    printk("BF-MB-RB[%s]: a%03x wrote=0x%04x read01=0x%04x(rc%d) read1e=0x%04x(rc%d)\n",
           tag, (unsigned)reg, (unsigned)wrote,
           (unsigned)r01, rc01, (unsigned)r1e, rc1e);
}

/* #158: vendor helpers copied verbatim from work/vendor-phy-src/phy_drv_ext3.c
 * (phy_count / get_base_phy_addr / bcast_phy_map / _bus_write_and_verify_all).
 * _bus_read_all() and _bus_write_all() above were already byte-identical.
 */
static int _bus_write_and_verify_all(uint32_t phy_map, uint16_t dev, uint16_t reg, uint16_t val, uint32_t mask)
{
    int ret;
    uint32_t i, j;
    uint16_t _val;

    for (i = 0; i < 32; i++)
    {
        if (!(phy_map & (1 << i)))
            continue;

                j = 1000;
                do
                {
                    udelay(1000);
                    if ((ret = _bus_write(i, dev, reg, val)))
                        return ret;

                    if ((ret = _bus_read(i, dev, reg, &_val)))
                        return ret;
            } while (((_val & 0xffff) != val) && j--);

            if (j == 0)
            {
                printk("MDIO Bus Write and Verify is failed \n");
                return -1;
            }
    }

    return 0;
}

static int phy_count (uint32_t phy_map)
{
    int cnt;
    for (cnt = 0; phy_map != 0; phy_map &= (phy_map - 1))
        cnt++;

    return cnt;
}

static uint32_t get_base_phy_addr(uint32_t phy_map)
{
    int flag = 1;
    int cnt = 0;
    while ((flag & phy_map) == 0)
        {
            flag <<= 1;
            cnt ++;
        }

    return cnt;
}

static uint32_t bcast_phy_map(uint32_t phy_map)
{
    return (phy_map & ~(1 << get_base_phy_addr(phy_map)));
}

/* #158: load_5499x() copied VERBATIM from the vendor source (only the name has a
 * v_ prefix); every printk, delay and write order is the vendor's.
 */
static int v_load_5499x(phy_desc_t *phy)
{
    int i, cnt, step, ret, base_phy_addr, phy_cnt;
    uint32_t phy_map, *firmware_data, firmware_size, b_phy_map;

    printk("Firmware version: %s\n", phy->firmware->version);

    phy_map = phy->map;
    base_phy_addr = get_base_phy_addr(phy_map); /* select the min PHY address for broadcast operation */
    b_phy_map = bcast_phy_map(phy_map); /* phy map for broadcast configuration - exclude the min PHY address */
    phy_cnt = phy_count(phy_map);
    firmware_data = phy->firmware->data;
    firmware_size = phy->firmware->size;

    cnt = firmware_size / sizeof(uint32_t);
    step = cnt / 100;

    /* Download firmware with broadcast mode to up to 32 phys, according to the phy map */
    printk("Loading firmware into phys: map=0x%x\n", phy_map);

    /* 1. Halt the BCM6499X processors operation */
    printk("Halt the phys processors operation\n");

    BUS_WRITE_ALL(phy_map, 0x1e, 0x4110, 0x0001);

    BUS_WRITE_ALL(phy_map, 0x1e, 0x418c, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4188, 0x48f0);

    BUS_WRITE_ALL(phy_map, 0x01, 0xa81a, 0xf000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa819, 0x3000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa81c, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa81b, 0x0121);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa817, 0x0009);

    BUS_WRITE_ALL(phy_map, 0x1e, 0x80a6, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x1, 0xa010, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x1, 0x0000, 0x8000);

    udelay(1000);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4110, 0x0001);
    udelay(1000);

    /* 2. If more than one PHY, turn on broadcast mode to accept write operations for addr = base_phy_addr */
    if (phy_cnt > 1)
    {
        printk("Turn on broadcast mode to accept write operations\n");
        BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4107, 0x0401 | ((base_phy_addr & 0x1f) << 5));
        BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4117, 0xf001);
    }

    /* 3. Upload the firmware into the on-chip memory of the devices */
    printk("Upload the firmware into the on-chip memory\n");

    BUS_WRITE(base_phy_addr, 0x01, 0xa81a, 0x0000);
    BUS_WRITE(base_phy_addr, 0x01, 0xa819, 0x0000);
    BUS_WRITE(base_phy_addr, 0x01, 0xa817, 0x0038);

    for (i = 0; i < cnt; i++)
    {
        BUS_WRITE(base_phy_addr, 0x01, 0xa81c, firmware_data[i] >> 16); /* upper 16 bits */
        BUS_WRITE(base_phy_addr, 0x01, 0xa81b, firmware_data[i] & 0xffff); /* lower 16 bits */

        if (i == i / step * step)
            printk("\r%d%%", i / step);
    }
    printk("\n");

    BUS_WRITE(base_phy_addr, 0x01, 0xa817, 0x0000);

    /* 4. Disable broadcast if phy cnt > 1 */
    if (phy_cnt > 1)
    {
        BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4107, 0x0000);
        BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4117, 0x0000);
    }

    /* 5. Reset the processors to start execution of the code in the on-chip memory */
    printk("Reset the processors to start execution of the code in the on-chip memory\n");

    BUS_WRITE_ALL(phy_map, 0x01, 0xa81a, 0xf000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa819, 0x3000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa81c, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa81b, 0x0020);
    BUS_WRITE_ALL(phy_map, 0x01, 0xa817, 0x0009);

    udelay(2000);
    
    /* 6. Verify that the processors are running */
    printk("Verify that the processors are running: ");

    i = 1000;
    do
    {
        udelay(2000);
        ret  = _bus_read_all(phy_map, 0x01, 0x0000, 0x2040, 0xffff);
    } while ((ret != phy_map) && i--);

    printk("%s\n", ret != phy_map ? "Failed" : "OK");

    ret = ret != phy_map;
    if (ret)
        goto Exit;

    /* 7. Verify that the firmware has been loaded into the on-chip memory with a good CRC */
    printk("Verify that the firmware has been loaded with good CRC: ");

    i = 1000;
    do 
    {
        udelay(2000);
        ret  = _bus_read_all(phy_map, 0x1e, 0x400d, 0x4000, 0xc000);
    } while ((ret != phy_map) && i--);

    printk("%s\n", ret != phy_map ? "Failed" : "OK");

    ret = ret != phy_map;
    if (ret)
        goto Exit;

    printk("Firmware loading completed successfully\n\n");

Exit:
    return ret;
}


/* #154: transcription of the vendor helper at 0xffffffc000470000 */
static void _bf_401x_set(phy_desc_t *phy, uint32_t phy_addr, int enable)
{
    uint16_t v401a = 0, v401c = 0, v400e = 0;
    int is54991 = ((phy->phyid1 & 0xff00) == 0x3500);

    _bus_read(phy_addr, 0x1e, 0x401a, &v401a);
    _bus_read(phy_addr, 0x1e, 0x401c, &v401c);
    printk("BF-401X: phyid=0x%04x:0x%04x %s branch, before 0x401a=0x%04x 0x401c=0x%04x\n",
           (unsigned)phy->phyid1, (unsigned)phy->phyid2,
           is54991 ? "54991" : "other", (unsigned)v401a, (unsigned)v401c);

    if (is54991)
    {
        uint16_t nv = enable ? (uint16_t)(v401c | 0x0100) : (uint16_t)(v401c & 0xfeff);
        _bus_write(phy_addr, 0x1e, 0x401c, nv);
        printk("BF-401X: 0x1e:0x401c 0x%04x -> 0x%04x (bit8 %s)\n",
               (unsigned)v401c, (unsigned)nv, enable ? "set" : "clear");
    }
    else
    {
        uint16_t nv = enable ? (uint16_t)(v401a | 0x8000) : (uint16_t)(v401a & 0x7fff);
        _bus_write(phy_addr, 0x1e, 0x401a, nv);
        printk("BF-401X: 0x1e:0x401a 0x%04x -> 0x%04x (bit15 %s)\n",
               (unsigned)v401a, (unsigned)nv, enable ? "set" : "clear");
    }

    mdelay(2);   /* vendor delay constant 0x418958 (~2.4 ms) */
    _bus_read(phy_addr, 0x1e, 0x400e, &v400e);
    _bus_read(phy_addr, 0x1e, 0x401a, &v401a);
    _bus_read(phy_addr, 0x1e, 0x401c, &v401c);
    printk("BF-401X: after 0x400e=0x%04x 0x401a=0x%04x 0x401c=0x%04x\n",
           (unsigned)v400e, (unsigned)v401a, (unsigned)v401c);
}

static int _bf_vendor_seq(phy_desc_t *phy, uint32_t phy_addr)
{
    uint32_t words = phy->firmware->size / 4;
    uint32_t w;
    int i, polls, ret = 0, nmap = 0, base_addr = 0;
    uint16_t v = 0;
    uint16_t mbd = (uint16_t)bgw_bf_mb_dev;

    for (i = 0; i < 32; i++)
    {
        if (!(phy->map & (1u << i)))
            continue;
        if (!nmap)
            base_addr = i;
        nmap++;
    }

    printk("BF-VSEQ: vendor load_5499x sequence (mailbox init -> reset -> 4107 -> upload -> 4117 -> verify)\n");

    /* #154: vendor's phy_dev_enable() work, before the halt leg */
    if (bgw_bf_401x)
        _bf_401x_set(phy, phy_addr, 1);

    for (i = 0; i < 32; i++)
    {
        if (!(phy->map & (1u << i)))
            continue;

        /* halt leg of load_5499x (@0x46f5e0/0x46f650/0x46f6a8): 3 writes only */
        _bus_write((uint32_t)i, 0x1e, 0x4110, 0x0001);
        _bus_write((uint32_t)i, 0x1e, 0x418c, 0x0000);
        _bus_write((uint32_t)i, 0x1e, 0x4188, 0x48f0);
        if (bgw_bf_halt_set)
        {
            /* the other loader @0x4702a0 extra halt writes (A/B only) */
            _bus_write((uint32_t)i, 0x1e, 0x4181, 0x017c);
            _bus_write((uint32_t)i, 0x1e, 0x4186, 0x8000);   /* 0xffff8000 */
            _bus_write((uint32_t)i, 0x1e, 0x4181, 0x0040);
            _bus_write((uint32_t)i, 0x1e, 0x4186, 0x8000);   /* 0xffff8000 */
            _bus_write((uint32_t)i, 0x1e, 0x4181, 0x0000);
            printk("BF-VSEQ: phy %d halt set 1 (4181/4186) applied\n", i);
        }
        /* mailbox init (0x46f700..0x46f8a8): devad 0x01, a81b = 0x0121 */
        _bus_write((uint32_t)i, mbd, 0xa81a, 0xf000);
        _bus_write((uint32_t)i, mbd, 0xa819, 0x3000);
        _bus_write((uint32_t)i, mbd, 0xa81c, 0x0000);
        _bus_write((uint32_t)i, mbd, 0xa81b, 0x0121);
        _bus_write((uint32_t)i, mbd, 0xa817, 0x0009);
        _bus_write((uint32_t)i, 0x1e, 0x80a6, 0x0000);
        _bus_write((uint32_t)i, mbd, 0xa010, 0x0000);
        /* soft reset, per-PHY address, AFTER the mailbox init (0x46f948) */
        _bus_write((uint32_t)i, mbd, 0x0000, 0x8000);
        _bus_write((uint32_t)i, 0x1e, 0x4110, 0x0001);
        /* #148: immediate read-back of every mailbox write, both devads */
        _bf_mb_rb((uint32_t)i, 0xa81a, 0xf000, "init");
        _bf_mb_rb((uint32_t)i, 0xa819, 0x3000, "init");
        _bf_mb_rb((uint32_t)i, 0xa81c, 0x0000, "init");
        _bf_mb_rb((uint32_t)i, 0xa81b, 0x0121, "init");
        _bf_mb_rb((uint32_t)i, 0xa817, 0x0009, "init");
        _bf_mb_rb((uint32_t)i, 0xa010, 0x0000, "init");
        printk("BF-VSEQ: phy %d mbdev=%02x halt_set=%d mailbox+reset done\n",
               i, (unsigned)mbd, bgw_bf_halt_set);
    }

    /* #155: vendor delays twice with the constant 0x418958 (~2.4 ms):
     * once after the 0x01:0x0000=0x8000 reset loop (0x46f96c) and once after
     * the 0x1e:0x4110=1 loop (0x46f9d0).  We had neither.
     */
    udelay(1000);
    printk("BF-VSEQ: udelay(1000) after reset (vendor source)\n");

    /* #155: the 0x1e:0x4107 = 0x0401|(i<<5) write sits behind
     *   0x46f9e0  cmp w22,#1      ; w22 = popcount(phy->map) (0x46f570-0x46f580)
     *   0x46f9e4  b.le 0x46fa54   ; single-PHY map -> SKIP the 4107 window write
     * so on this board (one PHY per phy_desc) the vendor never programs 4107.
     */
    if (nmap > 1)
    {
        /* source: BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4107, 0x0401 | ((base & 0x1f) << 5));
         *         BUS_WRITE_ALL(b_phy_map, 0x1e, 0x4117, 0xf001);
         * b_phy_map = map without the base (min) address.
         */
        uint32_t bmap = phy->map & ~(1u << base_addr);

        for (i = 0; i < 32; i++)
        {
            if (!(bmap & (1u << i)))
                continue;
            _bus_write((uint32_t)i, 0x1e, 0x4107,
                       (uint16_t)(0x0401 | ((base_addr & 0x1f) << 5)));
            _bus_write((uint32_t)i, 0x1e, 0x4117, 0xf001);
        }
        printk("BF-VSEQ: phy_cnt=%d > 1 -> broadcast 4107/4117=0xf001 armed (b_phy_map=0x%x)\n",
               nmap, (unsigned)bmap);
    }
    else
    {
        printk("BF-VSEQ: phy_cnt=1 -> NO 4107/4117 writes at all (vendor source: only under phy_cnt>1)\n");
    }

    printk("Upload the firmware into the on-chip memory (vendor order, mbdev=%02x)\n",
           (unsigned)bgw_bf_mb_dev);
    _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa81a, 0x0000);
    _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa819, 0x0000);
    _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa817, 0x0038);

    for (w = 0; w < words; w++)
    {
        uint32_t word = phy->firmware->data[w];

        if (bgw_bf_upaddr_each)
        {
            _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa81a, (uint16_t)(w >> 16));
            _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa819, (uint16_t)(w & 0xffff));
            if (w < 4)
                printk("BF-UP-ADDR[%u]: a81a=0x%04x a819=0x%04x written before the data halves\n",
                       w, (unsigned)(w >> 16), (unsigned)(w & 0xffff));
        }
        _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa81c, (uint16_t)(word >> 16));
        _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa81b, (uint16_t)(word & 0xffff));

        if (w < 8 || w >= words - 2)
            printk("BF-UP-W[%u]: dev=%02x a81c=0x%04x a81b=0x%04x (word=0x%08x)\n",
                   w, (unsigned)bgw_bf_mb_dev, (unsigned)(word >> 16),
                   (unsigned)(word & 0xffff), (unsigned)word);

        /* #148: first 8 words - read both halves back through both devads */
        if (w < 8)
        {
            uint16_t hi01 = 0xdead, hi1e = 0xdead, lo01 = 0xdead, lo1e = 0xdead;
            int a = _bus_read(phy_addr, 0x01, 0xa81c, &hi01);
            int b = _bus_read(phy_addr, 0x1e, 0xa81c, &hi1e);
            int c = _bus_read(phy_addr, 0x01, 0xa81b, &lo01);
            int d = _bus_read(phy_addr, 0x1e, 0xa81b, &lo1e);

            printk("BF-UP-RB2[%u]: a81c read01=0x%04x(rc%d) read1e=0x%04x(rc%d) (want 0x%04x) | "
                   "a81b read01=0x%04x(rc%d) read1e=0x%04x(rc%d) (want 0x%04x)\n",
                   w, (unsigned)hi01, a, (unsigned)hi1e, b, (unsigned)(word >> 16),
                   (unsigned)lo01, c, (unsigned)lo1e, d, (unsigned)(word & 0xffff));
        }
    }

    _bus_write(phy_addr, (uint16_t)bgw_bf_mb_dev, 0xa817, 0x0000);
    printk("BF-VSEQ: upload done, %u words, a817=0\n", (unsigned)words);

    /* #148: after a817=0 - did the write pointer advance / is it back to 0? */
    _bf_mb_rb(phy_addr, 0xa81a, 0x0000, "end");
    _bf_mb_rb(phy_addr, 0xa819, 0x0000, "end");
    _bf_mb_rb(phy_addr, 0xa81c, 0x0000, "end");
    _bf_mb_rb(phy_addr, 0xa81b, 0x0000, "end");
    _bf_mb_rb(phy_addr, 0xa817, 0x0000, "end");

    /* #147: which devad actually answers on this PHY? (read-only, before 4117) */
    {
        uint16_t r1 = 0xdead, r2 = 0xdead, r3 = 0xdead, r4 = 0xdead;
        int e1 = _bus_read(phy_addr, 0x01, 0x0000, &r1);
        int e2 = _bus_read(phy_addr, 0x1e, 0x0000, &r2);
        int e3 = _bus_read(phy_addr, 0x01, 0xa81a, &r3);
        int e4 = _bus_read(phy_addr, 0x1e, 0xa81a, &r4);

        printk("BF-DEVCHK: 0x01:0x0000=0x%04x(rc%d) 0x1e:0x0000=0x%04x(rc%d) "
               "0x01:0xa81a=0x%04x(rc%d) 0x1e:0xa81a=0x%04x(rc%d)\n",
               (unsigned)r1, e1, (unsigned)r2, e2, (unsigned)r3, e3, (unsigned)r4, e4);
    }

    /* Source (load_5499x step 4/5): when phy_cnt > 1, clear the broadcast window
     * first; then reprogram the boot mailbox and delay 2000 us.  For a single
     * PHY the vendor does neither 4107 nor 4117.
     */
    if (nmap > 1)
    {
        uint32_t bmap = phy->map & ~(1u << base_addr);

        for (i = 0; i < 32; i++)
        {
            if (!(bmap & (1u << i)))
                continue;
            _bus_write((uint32_t)i, 0x1e, 0x4107, 0x0000);
            _bus_write((uint32_t)i, 0x1e, 0x4117, 0x0000);
        }
        printk("BF-VSEQ: broadcast window cleared (4107=0, 4117=0)\n");
    }

    printk("Reset the processors to start execution of the code in the on-chip memory\n");
    for (i = 0; i < 32; i++)
    {
        if (!(phy->map & (1u << i)))
            continue;
        _bus_write((uint32_t)i, mbd, 0xa81a, 0xf000);
        _bus_write((uint32_t)i, mbd, 0xa819, 0x3000);
        _bus_write((uint32_t)i, mbd, 0xa81c, 0x0000);
        _bus_write((uint32_t)i, mbd, 0xa81b, 0x0020);
        _bus_write((uint32_t)i, mbd, 0xa817, 0x0009);
    }
    udelay(2000);
    printk("BF-VSEQ: boot mailbox programmed, udelay(2000)\n");

    /* vendor: 1001 x 4.784 ms waiting for reg0 == 0x2040 */
    for (polls = 0; polls < 1001; polls++)
    {
        udelay(2000);
        if (_bus_read(phy_addr, 0x01, 0x0000, &v) == 0 && v == 0x2040)
            break;
        if (polls == 0 || (polls % 100) == 99)
            printk("BF-RESET: reg0=0x%04x polls=%d/1001\n", (unsigned)v, polls + 1);
    }
    printk("BF-RESET: after %d polls (%u ms): reg0=0x%04x -> %s\n",
           polls, (unsigned)(polls * 4784 / 1000), (unsigned)v,
           (v == 0x2040) ? "RUNNING" : "STILL NOT RUNNING");

    for (polls = 0; polls < 1001; polls++)
    {
        udelay(2000);
        if (_bus_read(phy_addr, 0x1e, 0x400d, &v) == 0 && (v & 0xc000) == 0x4000)
            break;
        if (polls == 0 || (polls % 100) == 99)
            printk("BF-CRC: 0x400d=0x%04x polls=%d/1001\n", (unsigned)v, polls + 1);
    }
    printk("BF-STATE: %u:0x1e:0x400d = 0x%04x -> %s (vendor prints 'CRC: OK' here)\n",
           phy_addr, (unsigned)v,
           ((v & 0xc000) == 0x4000) ? "GOOD" : "BAD/UNKNOWN");

    _bf_pmd_report(4, "after-vendor-seq");
    return ret;
}

static int _firmware_load_blackfin(phy_desc_t *phy)
{
    int i, cnt, step, ret = 0;
    uint32_t phy_map, *firmware_data, firmware_size, phy_addr = 0;

    _bf_step_no = 0;

    printk("Firmware version: %s\n", phy->firmware->version);
    /* #139: identity of the embedded blob (294720 B = 73680 words, word[0]
     * 0xea000017, word[1] 0xe59ff018; the 73680 little-endian words hash to
     * md5 83f60e8cd08e7f77e4595f62c0c4a731).
     */
    printk("EXT3-FW: blob \"%s\" %u bytes / %u words, word[0]=0x%08x word[1]=0x%08x "
           "(expect 0xea000017 / 0xe59ff018)\n",
           phy->firmware->version, phy->firmware->size, phy->firmware->size / 4,
           phy->firmware->data[0], phy->firmware->data[1]);
    printk("EXT3-FW: loading %s (id %x:%x) into map=0x%08x, %u bytes [blackfin path]\n",
           phy->name, phy->phyid1, phy->phyid2, phy->map, phy->firmware->size);
    printk("Loading firmware into phys: map=0x%x\n", phy->map);

    phy_map = phy->map;
    {
        uint32_t b;
        for (b = 0; b < 32; b++)
        {
            if (phy->map & (1u << b)) { phy_addr = b; break; }
        }
    }
    firmware_data = phy->firmware->data;
    firmware_size = phy->firmware->size;
    cnt = firmware_size / sizeof(uint32_t);
    step = cnt ? cnt / 100 : 1;

    /* #123: land test before touching the firmware sequence */
    {
        uint32_t b;
        uint32_t pa = 0;
        for (b = 0; b < 32; b++)
        {
            if (phy->map & (1u << b)) { pa = b; break; }
        }
        _bf_mask_scan(pa);
        _bf_land_test(pa);
    }

    /* #137: the single most important line -- state of the PHY before we write ANY
     * register.  #136 showed BF-IDSTEP[1] (right after 0x418c=0) already FAILED,
     * but without this baseline we cannot tell whether 0x418c did it or the PHY
     * was already silent when we got here.
     */
    _bf_baseline(phy_addr, "fw-load-entry (before any write)");

    /* #141: echo every knob that shapes this sequence, so the log proves what the
     * module parameters actually resolved to (the 4.1 kernel writes module params
     * through the exported symbols, so this is the ground truth).
     */
    printk("EXT3-PARAM: order=%d orderv=%d trigger=0x%04x upaddr_mode=%d upaddr=%u up_cmd=0x%02x "
           "skipreset=%d phy_init=%d mode=%d local=%d bcast=%d endian=%d\n",
           bgw_bf_order, bgw_bf_orderv, (uint16_t)bgw_bf_trigger, bgw_bf_upaddr_mode,
           (unsigned)bgw_bf_upaddr, (unsigned)bgw_bf_up_cmd, bgw_bf_skipreset,
           bgw_lport_phy_init, bgw_bf_mode, bgw_bf_local, bgw_bf_bcast, bgw_bf_endian);

    if (!bgw_phy_vendor)
    {
        _bf_c45_matrix();
        _bf_pmd_report(phy_addr, "before-trigger");
    }

    if (bgw_bf_seq >= 1)
    {
        /* #158: the vendor's own load_5499x(), verbatim */
        ret = v_load_5499x(phy);
        goto Exit;
    }

    if (bgw_bf_order >= 3)
    {
        ret = _bf_vendor_seq(phy, phy_addr);
        goto Exit;
    }

    if (!bgw_phy_vendor)
        _bf_wrchk(phy_addr, "pre-halt");

    /* 1. Halt the processors (per PHYS, no global broadcast) */
    printk("Halt the phys processors operation\n");

    /* #142: step 0 = pure baseline before any write of this function. */
    {
        uint16_t b1 = 0, b2 = 0, bc = 0;
        int r1 = _bus_read(phy_addr, 0x01, 0x0002, &b1);
        int r2 = _bus_read(phy_addr, 0x01, 0x0003, &b2);
        int rc = _bus_read(phy_addr, 0x1e, 0x400d, &bc);
        printk("BF-IDSTEP[0]: baseline (no write yet) id=0x%04x:0x%04x (rc%d/%d) 400d=0x%04x (rc%d) %s\n",
               b1, b2, r1, r2, bc, rc,
               (r1 == 0 && r2 == 0 && b1 == 0x3590 && b2 == 0x5085) ? "ok" : "FAILED");
    }

    for (i = 0; i < 32; i++)
    {
        if (!(phy_map & (1u << i)))
            continue;

        /* #123: vendor's very first write (0x470274) is 0x1e:0x418c = 0x0000 --
         * it was missing from our sequence.
         */
        BUS_WRITE(i, 0x1e, 0x418c, 0x0000);
        printk("BF-HALT[%u]: 0x1e:0x418c = 0x0000 rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x418c=0x0000")) goto Exit;
        BUS_WRITE(i, 0x1e, 0x4188, 0x48f0);
        printk("BF-HALT[%u]: 0x1e:0x4188 = 0x48f0 rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4188=0x48f0")) goto Exit;
        BUS_WRITE(i, 0x1e, 0x4181, 0x017c);
        printk("BF-HALT[%u]: 0x1e:0x4181 = 0x017c rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4181=0x017c")) goto Exit;
        BUS_WRITE(i, 0x1e, 0x4186, 0xffff8000);
        printk("BF-HALT[%u]: 0x1e:0x4186 = 0xffff8000 (#1) rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4186=0xffff8000 #1")) goto Exit;
        udelay(2000);
        BUS_WRITE(i, 0x1e, 0x4181, 0x0040);
        printk("BF-HALT[%u]: 0x1e:0x4181 = 0x0040 rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4181=0x0040")) goto Exit;
        BUS_WRITE(i, 0x1e, 0x4186, 0xffff8000);
        printk("BF-HALT[%u]: 0x1e:0x4186 = 0xffff8000 (#2) rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4186=0xffff8000 #2")) goto Exit;
    }

    BUS_WRITE(0, 0x01, 0xa819, 0x0000);
    if (_bf_idcheck(phy_addr, "0x01:0xa819=0x0000 (mailbox)")) goto Exit;
    BUS_WRITE(0, 0x01, 0xa81a, 0xc300);
    if (_bf_idcheck(phy_addr, "0x01:0xa81a=0xc300 (mailbox)")) goto Exit;
    BUS_WRITE(0, 0x01, 0xa81b, 0x0001);
    if (_bf_idcheck(phy_addr, "0x01:0xa81b=0x0001 (mailbox)")) goto Exit;
    BUS_WRITE(0, 0x01, 0xa81c, 0x0000);
    if (_bf_idcheck(phy_addr, "0x01:0xa81c=0x0000 (mailbox)")) goto Exit;
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    if (_bf_idcheck(phy_addr, "0x01:0xa817=0x0009 (mailbox)")) goto Exit;

    if (bgw_bf_skip_upload)
    {
        printk("BF-SKIP: bgw_bf_skip_upload=1 -> halt+mailbox only, no upload, no start\n");
        goto Exit;
    }

    for (i = 0; i < 32; i++)
    {
        if (!(phy_map & (1u << i)))
            continue;

        BUS_WRITE(i, 0x1e, 0x4181, 0x0000);
        printk("BF-HALT[%u]: 0x1e:0x4181 = 0x0000 rc=%d\n", i, ret);
        if (_bf_idcheck(i, "0x1e:0x4181=0x0000")) goto Exit;
        /* explicit per-PHY select: 0x0401 | (addr << 5) */
        BUS_WRITE(i, 0x1e, 0x4107, (uint16_t)(0x0401 | (i << 5)));
        printk("BF-HALT[%u]: 0x1e:0x4107 = 0x%04x rc=%d\n", i, 0x0401 | (i << 5), ret);
        if (_bf_idcheck(i, "0x1e:0x4107=0x0401|(addr<<5)")) goto Exit;
    }

    _bf_trace("3-before-upload(after-halt)", phy_addr);

    /* 2. Upload the firmware into the on-chip memory */
    printk("Upload the firmware into the on-chip memory\n");

    /* #142: does the PHY still answer after the halt section? */
    {
        uint16_t p1 = 0, p2 = 0, pc = 0;
        int r1 = _bus_read(phy_addr, 0x01, 0x0002, &p1);
        int r2 = _bus_read(phy_addr, 0x01, 0x0003, &p2);
        int rc = _bus_read(phy_addr, 0x1e, 0x400d, &pc);
        printk("BF-PRE-UP: id=0x%04x:0x%04x (rc%d/%d) 400d=0x%04x (rc%d) %s\n",
               p1, p2, r1, r2, pc, rc,
               (r1 == 0 && r2 == 0 && p1 == 0x3590 && p2 == 0x5085) ? "PHY still answers after halt"
                                                                   : "PHY SILENT after halt section");
    }

    /* #122: the vendor writes the upload words to PHY address 0 (w0 = w26 = 0),
     * devad 0x01, registers 0xa81c (hi) / 0xa81b (lo). We do the same, but the
     * address / hi-lo order / broadcast window are now switchable so the board
     * can tell us where the words actually land.
     */
    {
        uint32_t up = (uint32_t)bgw_bf_upaddr;
        uint32_t up_addr;
        uint16_t up_dev;
        uint32_t pa = 0;    /* #127: the real enabled PHY address for the data ports */
        {
            uint32_t b;
            for (b = 0; b < 32; b++)
            {
                if (phy->map & (1u << b)) { pa = b; break; }
            }
        }
        int ok = 0, bad = 0;
        int rcw;
        uint16_t lo = 0, hi = 0;

        /* #133: pick the (address, devad) pair for the data/mailbox words.
         * bgw_bf_upaddr_mode=0 keeps the vendor's addr 0 + devad 0x01.
         */
        switch (bgw_bf_upaddr_mode)
        {
        case 1:  up_addr = pa; up_dev = 0x01; break;
        case 2:  up_addr = pa; up_dev = 0x1e; break;
        case 0:
        default: up_addr = 0;  up_dev = 0x01; break;
        }
        if (!bgw_phy_vendor)
            _bf_wrchk(pa, "post-halt-pre-upload");
        if (bgw_bf_upmode)
            printk("LPORT-B: BF-UP data ports = 0x%04x(hi)/0x%04x(lo) on devad 0x1e addr=%u "
                   "(mailbox a81c/a81b unused for data)\n",
                   (uint16_t)bgw_bf_dp_hi, (uint16_t)bgw_bf_dp_lo, pa);
        printk("BF-UP: loops words write path: mode=%d addr=%u devad=0x%02x (bgw_bf_upaddr=%u) "
               "hi_reg=0xa81c lo_reg=0xa81b cmd=0x%02x endian=%d bcast=%d total_words=%d upmode=%d\n",
               bgw_bf_upaddr_mode, up_addr, up_dev, up, (unsigned)bgw_bf_up_cmd,
               bgw_bf_endian, bgw_bf_bcast, cnt, bgw_bf_upmode);
        printk("BF-UP: upaddr_mode=%d channel = %s\n", bgw_bf_upaddr_mode,
               bgw_bf_upaddr_mode == 1 ? "real PHY addr + devad 0x01 (the MATCHing pair)"
             : bgw_bf_upaddr_mode == 2 ? "real PHY addr + devad 0x1e (vendor window)"
             : "vendor addr 0 + devad 0x01");

        if (bgw_bf_bcast)
        {
            printk("BF-BCAST: opening broadcast window (0x1e:0x4117=0xf003, 0x1e:0x4107=0x0401)\n");
            rcw = _bus_write(i, 0x1e, 0x4117, 0xf003);
            printk("BF-BCAST: 0x1e:0x4117=0xf003 rc=%d\n", rcw);
            rcw = _bus_write(i, 0x1e, 0x4107, 0x0401);
            printk("BF-BCAST: 0x1e:0x4107=0x0401 rc=%d\n", rcw);
        }

        rcw = _bus_write(up_addr, up_dev, 0xa81a, 0x0000);
        printk("BF-UP[0]: addr=%u devad=0x%02x reg=0xa81a val=0x0000 rc=%d\n", up_addr, up_dev, rcw);
        rcw = _bus_write(up_addr, up_dev, 0xa819, 0x0000);
        printk("BF-UP[1]: addr=%u devad=0x%02x reg=0xa819 val=0x0000 rc=%d\n", up_addr, up_dev, rcw);
        rcw = _bus_write(up_addr, up_dev, 0xa817, (uint16_t)bgw_bf_up_cmd);
        printk("BF-UP[2]: addr=%u devad=0x%02x reg=0xa817 val=0x%04x rc=%d (bgw_bf_up_cmd)\n",
               up_addr, up_dev, (uint16_t)bgw_bf_up_cmd, rcw);
        if (_bf_idcheck(phy_addr, "upload: 0xa817=cmd")) goto Exit;

        for (i = 0; i < cnt; i++)
        {
            uint32_t w = firmware_data[i];
            uint16_t wh = (uint16_t)(w >> 16);
            uint16_t wl = (uint16_t)(w & 0xffff);

            if (bgw_bf_upmode)
            {
                /* #126 path B: the only two registers that kept their value on
                 * this PHY are 0x4180 and 0x4182 -- use them as lo/hi data ports.
                 */
                /* #127: the loop index is the WORD index; writing 0x418x with it
                 * meant addr=0,1,2,... hence rc=-3 after the first word.  Use the
                 * enabled PHY address (same parameters as the BF-418X probe).
                 */
                rcw = _bus_write(pa, 0x1e, (uint16_t)bgw_bf_dp_lo, wl);
                rcw |= _bus_write(pa, 0x1e, (uint16_t)bgw_bf_dp_hi, wh);
            }
            else if (bgw_bf_endian)
            {
                rcw = _bus_write(up_addr, up_dev, 0xa81b, wh);
                rcw |= _bus_write(up_addr, up_dev, 0xa81c, wl);
            }
            else
            {
                rcw = _bus_write(up_addr, up_dev, 0xa81c, wh);
                rcw |= _bus_write(up_addr, up_dev, 0xa81b, wl);
            }

            if (rcw)
                bad++;
            else
                ok++;

            /* #133: NO read-back gating. #132 proved these mailbox/FIFO style
             * registers are consumed by the write, so a 0 read-back does not mean
             * the write failed. Samples below are REFERENCE ONLY and never affect
             * ok/bad or the control flow.
             */
            if (i == 0 || i == 1 || i == 99 || i == 999 || i == 9999 || i == cnt - 1)
            {
                if (_bf_idcheck(phy_addr, (i == 0) ? "upload word[0]" :
                                           (i == 1) ? "upload word[1]" :
                                           (i == 99) ? "upload word[99]" :
                                           (i == 999) ? "upload word[999]" :
                                           (i == 9999) ? "upload word[9999]" : "upload last word"))
                    goto Exit;
                if (bgw_bf_up_first)
                {
                    printk("BF-SKIP: bgw_bf_up_first=1 -> stopping after the first upload word\n");
                    goto Exit;
                }
            }

            if (i < 3 || i == 1000 || i == 30000 || i == cnt - 1)
            {
                int rl, rh;
                if (bgw_bf_upmode)
                {
                    rl = _bus_read(pa, 0x1e, (uint16_t)bgw_bf_dp_lo, &lo);
                    rh = _bus_read(pa, 0x1e, (uint16_t)bgw_bf_dp_hi, &hi);
                    printk("BF-DL[ref %d]: wrote=0x%04x%04x -> 0x%04x=0x%04x(rc%d) 0x%04x=0x%04x(rc%d) (reference only)\n",
                           i, wh, wl, (uint16_t)bgw_bf_dp_hi, hi, rh,
                           (uint16_t)bgw_bf_dp_lo, lo, rl);
                }
                else
                {
                    rl = _bus_read(up_addr, up_dev, 0xa81b, &lo);
                    rh = _bus_read(up_addr, up_dev, 0xa81c, &hi);
                    printk("BF-DL[ref %d]: addr=%u wrote=0x%04x%04x -> a81c=0x%04x(rc%d) a81b=0x%04x(rc%d) (reference only)\n",
                           i, up_addr, wh, wl, hi, rh, lo, rl);
                }
            }
        }
        printk("\n");
        printk("BF-UP: done, %d words, transaction_ok=%d transaction_err=%d (no read-back gating; verdict = reg0/CRC below)\n", cnt, ok, bad);

        rcw = _bus_write(up_addr, up_dev, 0xa817, 0x0000);
        printk("BF-UP: a817=0 rc=%d\n", rcw);
        rcw = _bus_write(up_addr, up_dev, 0xa008, 0x0000);
        printk("BF-UP: a008=0 rc=%d\n", rcw);

        /* #145: did the 73,680 words actually land in PHY RAM? */
        _bf_up_verify(phy, pa);
    }

    /* 3. Start the processors */
    printk("Reset the processors to start execution of the code in the on-chip memory\n");

    if (bgw_bf_start == 0)
    {
        /* #114 bisect step 0: firmware uploaded, start sequence NOT executed.
         * The MDIO must stay alive here (this is the pre-#112 baseline).
         */
        printk("BF-START: start sequence SKIPPED (bgw_bf_start=0) -> expecting reg0=0x8000, MDIO alive\n");
    }
    else
    {
        printk("BF-START: start sequence, budget=%d, global-write phy addr=%d, delay=%d ms\n",
               (bgw_bf_start < 0) ? -1 : bgw_bf_start,
               (bgw_bf_tgt < 0) ? 0 : bgw_bf_tgt, bgw_bf_delay_ms);

        /* #145: for the vendor sequence (order>=2) these two writes live inside the
         * branch below, so keep them from being issued twice.
         */
        if (bgw_bf_order < 2)
        {
            if ((ret = _bf_start_write((uint32_t)bgw_bf_reset_addr, 0x01, 0x8003, 0x0000)))
                goto Exit;
            if ((ret = _bf_start_write((uint32_t)bgw_bf_reset_addr, 0x01, 0x0000, 0x8000)))
                goto Exit;
        }

        /* first set bit of phy_map = the PHY address the vendor uses (30 here) */
        for (i = 0; i < 32; i++)
        {
            if (phy_map & (1u << i))
                break;
        }

        if (bgw_bf_order >= 2)
        {
            /* #141 vendor-faithful start sequence:
             *   0x01:0x8003 = 0            (release the "keep in reset" bit, global)
             *   0x01:0x0000 = 0x8000       (soft reset)
             *   poll 0x01:0x0000 == 0x2040 for up to 1001 x 4.784 ms  (vendor timeout)
             *   0x1e:0x4107 = 0x0401|(addr<<5), 0x1e:0x4186 = 0xffff8000 x2 (2 ms apart)
             *   0x1e:0x8004 = 0x5555
             *   0x01:0xa81a=0xf000, a819=0x3000, a81c=0, a81b=0x0020, a817=0x0009 (mailbox)
             *   0x1e:0x4117 = bgw_bf_trigger  (LAST)
             */
            int polls;

            printk("BF-START: ORDER=2 (vendor sequence), trigger=0x%04x, orderv=%d\n",
                   (uint16_t)bgw_bf_trigger, bgw_bf_orderv);

            if ((ret = _bf_start_write((uint32_t)bgw_bf_reset_addr, 0x01, 0x8003, 0x0000)))
                goto Exit;
            _bf_rb(i, 0x01, 0x8003, 0x0000);                    /* #145: did 0x8003=0 land? */
            if ((ret = _bf_start_write((uint32_t)bgw_bf_reset_addr, 0x01, 0x0000, (uint16_t)bgw_bf_release)))
                goto Exit;
            printk("BF-RB: release word: bgw_bf_release=0x%04x written to %u:0x01:0x0000 "
                   "(vendor 0x8000; try 0x0000 / 0x2040)\n",
                   (uint16_t)bgw_bf_release, (unsigned)bgw_bf_reset_addr);
            _bf_rb(i, 0x01, 0x0000, (uint16_t)bgw_bf_release);  /* #145: read it back */

            /* vendor waits 1001 x 4.784 ms for the Blackfin to come out of reset */
            for (polls = 0; polls < 1001; polls++)
            {
                uint16_t r0 = 0;
                int rr;

                udelay(4784);
                rr = _bus_read(i, 0x01, 0x0000, &r0);
                if (rr == 0 && r0 == 0x2040)
                    break;
                if (polls == 0 || (polls % 100) == 99)
                    printk("BF-RESET: reg0=0x%04x (rc%d) polls=%d/%d\n", r0, rr, polls + 1, 1001);
            }
            {
                uint16_t r0 = 0;
                int rr = _bus_read(i, 0x01, 0x0000, &r0);
                printk("BF-RESET: after %d polls (%u ms): reg0=0x%04x (rc%d) -> %s\n",
                       polls, polls * 4784 / 1000, r0, rr,
                       (rr == 0 && r0 == 0x2040) ? "RUNNING" : "STILL NOT RUNNING");
            }

            if ((ret = _bf_start_write(i, 0x1e, 0x4107, (uint16_t)(0x0401 | (i << 5)))))
                goto Exit;
            if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                goto Exit;
            udelay(2000);
            if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                goto Exit;
            if ((ret = _bf_start_write(i, 0x1e, 0x8004, 0x5555)))
                goto Exit;
            _bf_rb(i, 0x1e, 0x8004, 0x5555);                    /* #145: did 0x8004 land? */

            if (bgw_bf_orderv == 1)
            {
                printk("BF-ORDERV: re-writing 0x4107/0x4186 right before the mailbox\n");
                if ((ret = _bf_start_write(i, 0x1e, 0x4107, (uint16_t)(0x0401 | (i << 5)))))
                    goto Exit;
                if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                    goto Exit;
                udelay(2000);
                if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                    goto Exit;
            }

            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81a, 0xf000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa819, 0x3000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81c, 0x0000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81b, 0x0020, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa817, 0x0009, bgw_bf_local == 1)))
                goto Exit;

            _bf_pre_trigger_report(i);
            {
                uint16_t pre4117 = 0;
                int rpre = _bus_read(i, 0x1e, 0x4117, &pre4117);
                printk("BF-RB: %u:1e:0x4117 before trigger = 0x%04x (rc%d)\n",
                       i, (unsigned)pre4117, rpre);
            }
            printk("BF-TRIGGER: writing 0x%u:0x1e:0x4117 = 0x%04x (bgw_bf_trigger, LAST)\n",
                   i, (uint16_t)bgw_bf_trigger);
            if ((ret = _bf_start_write(i, 0x1e, 0x4117, (uint16_t)bgw_bf_trigger)))
                goto Exit;

            msleep(5000);
            printk("BF-STATE(after 5s): trigger=0x%04x orderv=%d\n",
                   (uint16_t)bgw_bf_trigger, bgw_bf_orderv);
            _bf_pmd_report(i, "after-trigger");
            _bf_state_report(i);
            _bf_post_probe(i);
        }
        else
        if (bgw_bf_order == 1)
        {
            printk("BF-START: ORDER=1 (mailbox first, 0x4117 = start trigger last)\n");
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81a, 0xf000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa819, 0x3000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81c, 0x0000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81b, 0x0020, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa817, 0x0009, bgw_bf_local == 1)))
                goto Exit;
            /* #120: the two writes that were missing from the traced sequence.
             * Vendor order (0x4706a4/0x47071c then 0x47048c in the halt phase, and
             * re-asserted before start): per-PHY select + 0x4186 = 0xffff8000 twice.
             */
            if ((ret = _bf_start_write(i, 0x1e, 0x4107, (uint16_t)(0x0401 | (i << 5)))))
                goto Exit;
            if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                goto Exit;
            udelay(2000);
            if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                goto Exit;
            if ((ret = _bf_start_write(i, 0x1e, 0x8004, 0x5555)))
                goto Exit;

            /* #121: while the c45 window is still open -- firmware read-back
             * and a pre-trigger CRC check.
             */
            _bf_fw_readback(phy, i);
            {
                uint16_t r400d = 0;
                int rc4 = _bus_read(i, 0x1e, 0x400d, &r400d);
                printk("EXT3-CRC(pre-trigger): [c45 %u:0x1e:0x400d] rc=%d val=0x%04x -> %s\n",
                       i, rc4, r400d, (rc4 == 0 && (r400d & 0xc000) == 0x4000) ? "CRC OK" : "not OK");
            }

            /* #135: optional late re-write of the per-PHY select + 0x4186 pair */
            if (bgw_bf_orderv == 1)
            {
                printk("BF-ORDERV: orderv=1 -> re-writing 0x4107/0x4186 right before the trigger\n");
                if ((ret = _bf_start_write(i, 0x1e, 0x4107, (uint16_t)(0x0401 | (i << 5)))))
                    goto Exit;
                if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                    goto Exit;
                udelay(2000);
                if ((ret = _bf_start_write(i, 0x1e, 0x4186, 0xffff8000)))
                    goto Exit;
            }

            _bf_pre_trigger_report(i);

            printk("BF-TRIGGER: writing 0x%u:0x1e:0x4117 = 0x%04x (bgw_bf_trigger)\n",
                   i, (uint16_t)bgw_bf_trigger);
            if ((ret = _bf_start_write(i, 0x1e, 0x4117, (uint16_t)bgw_bf_trigger)))
                goto Exit;
            /* #135: vendor waits up to 1001 x 4.784 ms ~= 4.8 s for the core to boot */
            msleep(5000);
            printk("BF-STATE(after 5s): trigger=0x%04x orderv=%d\n",
                   (uint16_t)bgw_bf_trigger, bgw_bf_orderv);
            _bf_pmd_report(i, "after-trigger");
            _bf_state_report(i);
            _bf_post_probe(i);
        }
        else
        {
            _bf_pre_trigger_report(i);
            if ((ret = _bf_start_write(i, 0x1e, 0x4117, 0xf001)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x1e, 0x8004, 0x5555, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81a, 0xf000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa819, 0x3000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81c, 0x0000, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa81b, 0x0020, bgw_bf_local == 1)))
                goto Exit;
            if ((ret = _bf_start_write_ex(i, 0x01, 0xa817, 0x0009, bgw_bf_local == 1)))
                goto Exit;
        }

        /* #119: attempt to re-open the c45 window after 0x4117 = 0xf001 */
        if (bgw_bf_reopen)
        {
            uint16_t rv = 0;
            uint16_t val = (bgw_bf_reopen == 2) ? 0xf005 : 0xf003;
            int prc;

            printk("BF-REOPEN: writing 0x%u:0x1e:0x4117 = 0x%04x, then msleep(50) + c45 probe\n",
                   i, val);
            if ((ret = _bf_start_write(i, 0x1e, 0x4117, val)))
                goto Exit;
            msleep(50);
            prc = _bus_read(i, 0x01, 0x0000, &rv);
            printk("BF-REOPEN: probe[%u:0x01:0x0000] rc=%d val=0x%04x -> c45 window %s\n",
                   i, prc, rv, (prc == 0) ? "RE-OPENED" : "still closed");
        }
    }

    mdelay(bgw_bf_delay_ms > 0 ? bgw_bf_delay_ms : 1);

    /* #119: let the Blackfin core boot before polling (vendor polls 2ms x 1001
     * after its own delay; we give it a head start).
     */
    msleep(200);

    /* address of the single PHY of this board (first set bit of phy_map) */
    phy_addr = 0;
    for (i = 0; i < 32; i++)
    {
        if (phy_map & (1u << i))
        {
            phy_addr = (uint32_t)i;
            break;
        }
    }

    /* 4. Verify that the processors are running -- C45 ONLY.
     * The local(PMI) view used in #116/#117 is INVALID for this PHY (report SS20),
     * so the only meaningful criterion is the vendor's: c45 addr=PHY, devad 0x01,
     * reg 0x0000 == 0x2040 (mask 0xffff).
     */
    printk("Verify that the processors are running (c45 %u:0x01:0x0000 expect 0x2040): ", phy_addr);

    i = 1000;
    do
    {
        uint16_t reg0 = 0;
        int rc0 = _bus_read(phy_addr, 0x01, 0x0000, &reg0);
        int ok = (rc0 == 0 && reg0 == 0x2040);

        if (i > 992 || ok)
            printk("\n  EXT3-VRUN: poll %d [c45 %u:0x01:0x0000] rc=%d reg0=0x%04x -> %s\n",
                   (int)(1001 - i), phy_addr, rc0, reg0, ok ? "RUNNING" : "not yet");

        ret = ok ? 0 : 1;
        if (!ret)
            break;
        msleep(2);
    } while (i--);

    printk("%s\n", ret ? "Failed" : "OK");
    if (ret)
        goto Exit;

    /* 5. Verify the CRC of the downloaded firmware */
    printk("Verify that the firmware has been loaded with good CRC: ");

    i = 1000;
    do
    {
        uint16_t r400d = 0;
        int rc4 = _bus_read(phy_addr, 0x1e, 0x400d, &r400d);
        int ok = (rc4 == 0 && (r400d & 0xc000) == 0x4000);

        if (i > 980 || ok || (i % 100) == 0)
            printk("\n  EXT3-CRC: poll %d [c45 %u:0x1e:0x400d] rc=%d val=0x%04x -> %s\n",
                   (int)(1001 - i), phy_addr, rc4, r400d, ok ? "CRC OK" : "not yet");

        ret = ok ? 0 : 1;
        if (!ret)
            break;
        msleep(2);
    } while (i--);

    printk("%s\n", ret ? "Failed" : "OK");

Exit:
    if (!ret)
        printk("Firmware loading completed successfully\n\n");
    return ret;
}

static int _firmware_load(phy_desc_t *phy)
{
    int i, cnt, step, ret;
    uint32_t phy_map, *firmware_data, firmware_size;

    printk("Firmware version: %s\n", phy->firmware->version);
    printk("EXT3-FW: loading %s (id %x:%x) into map=0x%08x, %u bytes\n",
           phy->name, phy->phyid1, phy->phyid2, phy->map, phy->firmware->size);

    phy_map = phy->map;
    firmware_data = phy->firmware->data;
    firmware_size = phy->firmware->size;

    cnt = firmware_size / sizeof(uint32_t);
    step = cnt / 100;

    /* Download firmware with broadcast mode to up to 32 phys, according to the phy map */
    printk("Loading firmware into phys: map=0x%x\n", phy_map);

    /* 1. Turn on broadcast mode to accept write operations for addr = 0 */
    printk("Turn on broadcast mode to accept write operations\n");

    BUS_WRITE_ALL(phy_map, 0x1e, 0x4117, 0xf003);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4107, 0x0401);

    /* 2. Halt the BCM848XX processors operation */
    printk("Halt the phys processors operation\n");

    BUS_WRITE_ALL(phy_map, 0x1e, 0x4188, 0x48f0);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4186, 0x8000);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4181, 0x017c);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x4181, 0x0040);

    BUS_WRITE(0, 0x01, 0xa819, 0x0000);
    BUS_WRITE(0, 0x01, 0xa81a, 0xc300);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0010);
    BUS_WRITE(0, 0x01, 0xa81c, 0x0000);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0000);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x1018);
    BUS_WRITE(0, 0x01, 0xa81c, 0xe59f);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0004);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x1f11);
    BUS_WRITE(0, 0x01, 0xa81c, 0xee09);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0008);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0000);
    BUS_WRITE(0, 0x01, 0xa81c, 0xe3a0);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x000c);

    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x1806);
    BUS_WRITE(0, 0x01, 0xa81c, 0xe3a0);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0010);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0002);
    BUS_WRITE(0, 0x01, 0xa81c, 0xe8a0);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0014);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0001);
    BUS_WRITE(0, 0x01, 0xa81c, 0xe150);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0018);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0xfffc);
    BUS_WRITE(0, 0x01, 0xa81c, 0x3aff);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x001c);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0xfffe);
    BUS_WRITE(0, 0x01, 0xa81c, 0xeaff);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);
    BUS_WRITE(0, 0x01, 0xa819, 0x0020);
    BUS_WRITE(0, 0x01, 0xa81a, 0xffff);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0021);
    BUS_WRITE(0, 0x01, 0xa81c, 0x0004);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);

    BUS_WRITE_ALL(phy_map, 0x1e, 0x4181, 0x0000);

    /* 3. Upload the firmware into the on-chip memory of the devices */
    printk("Upload the firmware into the on-chip memory\n");

    BUS_WRITE(0, 0x01, 0xa81a, 0x0000);
    BUS_WRITE(0, 0x01, 0xa819, 0x0000);
    BUS_WRITE(0, 0x01, 0xa817, 0x0038);

    for (i = 0; i < cnt; i++)
    {
        BUS_WRITE(0, 0x01, 0xA81C, firmware_data[i] >> 16); /* upper 16 bits */
        BUS_WRITE(0, 0x01, 0xA81B, firmware_data[i] & 0xffff); /* lower 16 bits */

        if (i == i / step * step)
            printk("\r%d%%", i / step);
    }
    printk("\n");

    BUS_WRITE(0, 0x01, 0xa817, 0x0000);
    BUS_WRITE(0, 0x01, 0xa819, 0x0000);
    BUS_WRITE(0, 0x01, 0xa81a, 0xc300);
    BUS_WRITE(0, 0x01, 0xa81b, 0x0000);
    BUS_WRITE(0, 0x01, 0xa81c, 0x0000);
    BUS_WRITE(0, 0x01, 0xa817, 0x0009);

    /* 4. Reset the processors to start execution of the code in the on-chip memory */
    printk("Reset the processors to start execution of the code in the on-chip memory\n");

    BUS_WRITE(0, 0x01, 0xa008, 0x0000);
    BUS_WRITE_ALL(phy_map, 0x1e, 0x8004, 0x5555);
    BUS_WRITE(0, 0x01, 0x0000, 0x8000);

    /* 5. Verify that the processors are running */
    printk("Verify that the processors are running: ");

    i = 1000;
    do 
    {
        udelay(2000);
        ret  = _bus_read_all(phy_map, 0x01, 0x0000, 0x2040, 0xffff);
    } while ((ret != phy_map) && i--);

    printk("%s\n", ret != phy_map ? "Failed" : "OK");

    ret = ret != phy_map;
    if (ret)
        goto Exit;

    /* 6. Verify that the firmware has been loaded into the on-chip memory with a good CRC */
    printk("Verify that the firmware has been loaded with good CRC: ");

    i = 1000;
    do 
    {
        udelay(2000);
        ret  = _bus_read_all(phy_map, 0x1e, 0x400d, 0x4000, 0xc000);
    } while ((ret != phy_map) && i--);

    printk("%s\n", ret != phy_map ? "Failed" : "OK");


    ret = ret != phy_map;
    if (ret)
        goto Exit;

    printk("Firmware loading completed successfully\n\n");

Exit:
    return ret;
}

static int _phy_cfg(uint32_t enabled_phys)
{
    int i, j, ret = 0;
    uint32_t phy_map;

    if (!enabled_phys)
        return 0;

    /* #139: ALWAYS run the detection scan -- pure reads, and the only way to see
     * whether phy_desc[] matches this board.  Only the firmware *load* stays gated
     * on bgw_lport_phy_init (A path = leave the bootloader firmware alone).
     */
    printk("\nDetecting BCM848xx PHYs... (enabled_phys=0x%08x, phy_desc entries=%d, "
           "firmware load %s)\n", enabled_phys,
           (int)(sizeof(phy_desc) / sizeof(phy_desc[0])),
           bgw_lport_phy_init ? "ENABLED" : "disabled (A path)");


    for (i = 0; i < sizeof(phy_desc)/sizeof(phy_desc[0]); i++)
    {
        printk("%s %x:%x --> ", phy_desc[i].name, phy_desc[i].phyid1, phy_desc[i].phyid2);

        phy_map = (_bus_read_all(enabled_phys, 0x01, 0x0002,  phy_desc[i].phyid1, 0xffff)) &
            (_bus_read_all(enabled_phys, 0x01, 0x0003,  phy_desc[i].phyid2, 0xffff));

        phy_desc[i].map = phy_map;

        if (phy_map)
        {
            for (j = 0; j < 32 ; j++)
            {
                if (!(phy_map & (1 << j)))
                    continue;

                printk("0x%x ", j);
            }
            printk("\n");
        }
        else
        {
            printk("N/A\n");
        }
    }

    {
        int matched = 0;

        for (i = 0; i < sizeof(phy_desc)/sizeof(phy_desc[0]); i++)
            matched |= (phy_desc[i].map != 0);

        if (!matched)
        {
            /* #110 diagnostic: the table above matched nothing, so no firmware is
             * loaded and the 8488x command interface (devad 0x1e regad 0x4037/0x4005)
             * can never answer -> "Timed out waiting for command complete".
             * Dump what the PHYs actually report so the table can be fixed next round.
             */
            printk("EXT3-CFG: NO phy_desc matched (enabled_phys=0x%08x) -> firmware NOT loaded; "
                   "real clause-45 IDs per enabled address:\n", enabled_phys);

            for (i = 0; i < 32; i++)
            {
                uint16_t id1 = 0, id2 = 0;
                int r1, r2;

                if (!(enabled_phys & (1 << i)))
                    continue;

                r1 = _bus_read((uint32_t)i, 0x01, 0x0002, &id1);
                r2 = _bus_read((uint32_t)i, 0x01, 0x0003, &id2);

                printk("EXT3-CFG: NO match (addr=%d id=0x%04x:0x%04x rc=%d/%d)%s\n",
                       i, id1, id2, r1, r2,
                       (id1 && id1 != 0xffff) ? "" : "  [no/bad response]");
            }
        }
        else
        {
            for (i = 0; i < sizeof(phy_desc)/sizeof(phy_desc[0]); i++)
            {
                if (phy_desc[i].map)
                    printk("EXT3-CFG: matched %s id=0x%04x:0x%04x map=0x%08x -> firmware load\n",
                           phy_desc[i].name, phy_desc[i].phyid1, phy_desc[i].phyid2,
                           phy_desc[i].map);
            }
        }
    }

    /* #144: TRACE point 1 -- the scan has just read a valid ID; if this line is
     * already 0x0000 then the killer is somewhere between the read above and the
     * firmware load below (nothing in that gap writes today).
     */
    {
        int t;
        for (t = 0; t < 32; t++)
        {
            if (enabled_phys & (1u << t))
                _bf_trace("1-after-scan", (uint32_t)t);
        }
    }

    printk("\nLoading firmware into detected phys...\n");

    for (i = 0; i < sizeof(phy_desc)/sizeof(phy_desc[0]); i++)
    {
        if (!phy_desc[i].map)
            continue;

        if (phy_desc[i].phyid1 == 0x3590)
            _firmware_load_blackfin(&phy_desc[i]);
        else
            _firmware_load(&phy_desc[i]);
    }

    return ret;
}

static int _phy_dev_add(phy_dev_t *phy_dev)
{
    enabled_phys |= (1 << (phy_dev->addr));

    return 0;
}

static int _phy_dev_del(phy_dev_t *phy_dev)
{
    enabled_phys &= ~(1 << (phy_dev->addr));

    return 0;
}

static int _phy_drv_init(phy_drv_t *phy_drv)
{
    printk("EXT3: clause-45 only (PHY_READ/WRITE map to phy_bus_c45_read/write), "
           "enabled_phys=0x%08x\n", enabled_phys);

    if (_phy_cfg(enabled_phys))
    {
        printk("Failed to initialize the 848XX driver\n");
        return -1;
    }

    phy_drv->initialized = 1;

    return 0;
}

phy_drv_t phy_drv_ext3 =
{
    .phy_type = PHY_TYPE_EXT3,
    .name = "EXT3",
    /* #159: vendor 4.1.51 wire-up */
    .power_get = _phy_power_get,
    .power_set = _phy_power_set,
    .apd_get = _phy_apd_get,
    .apd_set = _phy_apd_set,
    .eee_get = _phy_eee_get,
    .eee_set = _phy_eee_set,
    .eee_resolution_get = _phy_eee_resolution_get,
    .read_status = _phy_read_status,
    .speed_set = _phy_speed_set,
    .caps_get = _phy_caps_get,
    .caps_set = _phy_caps_set,
    .phyid_get = _phy_phyid_get,
    .init = _phy_init,
    .dev_add = _phy_dev_add,
    .dev_del = _phy_dev_del,
    .drv_init = _phy_drv_init,
    .pair_swap_set = _phy_pair_swap_set,
    .isolate_phy = _phy_pair_isolate,
};
