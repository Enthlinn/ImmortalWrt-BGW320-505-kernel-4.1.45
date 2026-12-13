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
 * lport_mdio.c
 *
 *  Created on: 24 Sep 2015
 *      Author: yonatani
 */
#ifndef _CFE_
#include <asm/delay.h>
#include <linux/completion.h>
#include <linux/jiffies.h>
#include <linux/atomic.h>
#include <linux/ratelimit.h>
#include <linux/errno.h>
#include <linux/moduleparam.h>
#include "lport_intr.h"
#define UDELAY udelay
#else
#include "lib_types.h"
#include "lib_printf.h"
#include "cfe_timer.h"
#define UDELAY(_a) cfe_usleep(_a)
#endif
#include "bcm6858_drivers_lport_ag.h"
#include "lport_defs.h"
#include "bcm6858_lport_mdio_ag.h"
#include "lport_mdio.h"

typedef enum
{
    MDIO_CL45 = 0,
    MDIO_CL22,
} E_MDIO_CL_TYPE;

typedef enum
{
    MDIO_CL45_ADDRESS =0,
    MDIO_WRITE,
    MDIO_CL45_RDINC,
    MDIO_CL22_RD = MDIO_CL45_RDINC,
    MDIO_CL45_RD,
} E_MDIO_OPCODE;

#define LPORT_ACCESS_MDIO_TRANSACTION_RETRY 1000
#define LPORT_ACCESS_MDIO_TRANSACTION_TIMEOUT_MS 1000

#if LPORT_MDIO_TRANS_LOCKED
#include <linux/mutex.h>
#define MDIO_CHECK_CNTX_LOCK do{ \
    if(in_interrupt()) BUG(); \
    mutex_lock(&mdio_mtx); \
}while(0);

#define MDIO_CNTX_UNLOCK mutex_unlock(&mdio_mtx)
DEFINE_MUTEX(mdio_mtx);
#else
#define MDIO_CHECK_CNTX_LOCK
#define MDIO_CNTX_UNLOCK
#endif

#if LPORT_MDIO_TRANS_INT
DECLARE_COMPLETION(mdio_done);
static uint32_t mdio_timeout;
#endif

/*
 * ===== BGW320 LPORT MDIO diagnostics (#109) =====
 * Pure diagnostics: no behaviour change. Purpose is to tell apart
 *   (a) the LPORT MDIO register block is not clocked/reset-released
 *       -> writes do not stick, readback != written value
 *   (b) the write sticks but the transaction never completes
 *       -> start_busy stays 1 / fail never set / completion times out
 *   (c) the transaction completes but the PHY does not answer
 *       -> busy drops, fail=1, data field = 0xffff/0x0000
 * Only the first MDIO_DBG_BUDGET transactions are traced; the selftest and the
 * c45/c22 probes set mdio_dbg_force so that they are always printed.
 */
#define MDIO_DBG_BUDGET     4
/* #142: the per-transaction MDIO trace is now OFF by default (it produced ~8
 * lines of noise on every attach and the PHY-side questions are answered by the
 * BF-* lines instead).  Boot arg: lport_mdio_dbg=1 re-enables it.
 */
static int mdio_dbg_left = 0;
static int lport_mdio_dbg;
static int __init lport_mdio_dbg_setup(char *str)
{
    lport_mdio_dbg = 1;
    mdio_dbg_left = MDIO_DBG_BUDGET;
    pr_err("MDIO-DBG: enabled by boot arg (budget %d)\n", mdio_dbg_left);
    return 1;
}
__setup("lport_mdio_dbg=", lport_mdio_dbg_setup);
static int mdio_dbg_force;
static int mdio_dbg_selftest_done;

/* Rebuild the 32-bit LPORT_MDIO CMD register value from the decoded fields.
 * Layout (BCM6858_A0_LPORT_AG.h): busy[29] fail[28] op[27:26] phy[25:21]
 * reg/dev[20:16] data[15:0].
 */
static uint32_t mdio_dbg_cmd_word(const lport_mdio_control *c)
{
    return ((uint32_t)(c->start_busy & 0x1) << 29) |
           ((uint32_t)(c->fail & 0x1) << 28) |
           ((uint32_t)(c->op_code & 0x3) << 26) |
           ((uint32_t)(c->phy_prt_addr & 0x1f) << 21) |
           ((uint32_t)(c->reg_dev_addr & 0x1f) << 16) |
           (uint32_t)(c->data_addr & 0xffff);
}

/* #124: the BCM6858 LPORT MDIO block only latches CMD.DATA[15:0] while
 * START_BUSY is 0.  Writing CMD once with START_BUSY=1 (what this driver used to
 * do) sends the *previous* frame's data -- exactly what the board showed
 * (cmd=0x04015085 after asking it to write 0x1234: op/phy/dev correct,
 * data = 0x5085 = the PHY ID left over from the last read).
 *   lport_mdio_preload  : 1 (default) = latch data with START_BUSY=0 first
 *   lport_mdio_datashift: 0 (default) = data in CMD[15:0]; 16 = data in CMD[31:16]
 */
int lport_mdio_preload = 1;
EXPORT_SYMBOL(lport_mdio_preload);
/* #149: 0 = current behaviour (fail_clear + data preload + explicit arm = 2-3 CMD
 * register writes per phase); 1 = vendor behaviour = exactly one CMD write per
 * phase.  Vendor lport_mdio45_wr @0xffffffc00044deb0 does address phase
 * (op=0) -> mdio_set_and_wait(), then data phase (op=1) -> mdio_set_and_wait();
 * mdio_set_and_wait() @0xffffffc00044ddb8 issues one control_set() and polls
 * control_get() up to 1000 times.  No fail clear, no preload write.
 */
int bgw_mdio_mode = 0;
EXPORT_SYMBOL(bgw_mdio_mode);
/* #157: 1 (default) = vendor-clean mode: skip every self test / probe / trace we
 * added to the LPORT MDIO block (mdio_probe_data_reg() writes 0xa5c35a3c into
 * MDIO base+0x08..0x1c, mdio_dbg_selftest() writes CFG/CMD/DATA magic).
 * 0 = keep the original diagnostics for A/B.
 */
int bgw_phy_vendor = 1;
EXPORT_SYMBOL(bgw_phy_vendor);
int lport_mdio_datashift = 0;
EXPORT_SYMBOL(lport_mdio_datashift);

/* #125: the 4.1 SDK AG header only declares CMD(0x0) and CFG(0x4) inside the
 * LPORT_MDIO block (base 0x8013d400), yet the hardware clearly keeps the write
 * payload somewhere else -- CMD[15:0] never latches our value.  Probe the
 * neighbouring offsets for a hidden DATA register and, if one answers, use it
 * instead of CMD[15:0].
 *   lport_mdio_dataoff : -1 = auto (probe), >=0 = forced offset from the block base
 */
int lport_mdio_dataoff = -1;
EXPORT_SYMBOL(lport_mdio_dataoff);

/*
 * ===== BGW320: LPORT MDIO transaction timeout + self-heal (bgw-mdio) =====
 * The historic failure (2026-11-29 01:01-01:11): a full net restart opens the
 * ports again while an MDIO transaction is in flight.  The DONE completion and
 * the command then get out of sync -- `mdio_done` keeps a completion credit
 * from the interrupted transaction, so the next wait returns immediately, the
 * readback still shows start_busy=1 and every following transaction reports
 * "busy=1" without ever touching the wire.  Both eth4 (EXT3 PHY 0x1e) and
 * eth0 (internal PHY 0x16) use this one LPORT MDIO block, so wired is gone.
 *
 *   bgw_mdio_timeout_ms : 0  = original code path, completely untouched: the
 *                             1 s legacy completion wait, no reinit, no
 *                             counters.  mdio_set_and_wait() itself is not
 *                             modified at all, the call sites only add a
 *                             `bgw_mdio_timeout_ms > 0` test.
 *                             (Evidence: work/mdio-harden/README.md §5.)
 *                         >0 = bounded wait, reinit before arming, counters,
 *                              rate-limited logs and (optionally) one retry
 *   bgw_mdio_recover    : 1  = after a completion timeout: mask DONE, re-arm
 *                             the block, retry the same transaction once
 *   bgw_mdio_busy_reset : consecutive busy/fail observations (default 32)
 *                         before an unconditional block re-arm; 0 = off
 * The variables live here (this file is built into vmlinux via brcmdrivers-y,
 * it is NOT part of bcm_enet.ko) and are registered twice: as core_param()
 * below -> /sys/module/kernel/parameters/ + kernel command line, and by
 * bcm_enet (impl7/bp_parsing.c) -> /sys/module/bcm_enet/parameters/.
 */
int bgw_mdio_timeout_ms = 20;
EXPORT_SYMBOL(bgw_mdio_timeout_ms);
int bgw_mdio_recover = 1;
EXPORT_SYMBOL(bgw_mdio_recover);
int bgw_mdio_busy_reset = 32;
EXPORT_SYMBOL(bgw_mdio_busy_reset);
#ifndef _CFE_
/* Built-in knobs: /sys/module/kernel/parameters/ + kernel command line
 * (bgw_mdio_timeout_ms=N).  bcm_enet additionally registers the same
 * variables so they also show up under /sys/module/bcm_enet/parameters/. */
core_param(bgw_mdio_timeout_ms, bgw_mdio_timeout_ms, int, 0644);
core_param(bgw_mdio_recover, bgw_mdio_recover, int, 0644);
core_param(bgw_mdio_busy_reset, bgw_mdio_busy_reset, int, 0644);
#endif

#define MDIO_BLK_BASE  ((unsigned long)RU_BLK(LPORT_MDIO).addr[0])

static void mdio_reg_dump(const char *tag)
{
    int i;
    unsigned long a = MDIO_BLK_BASE;

    pr_err("BF-REG[%s] LPORT_MDIO base=0x%08lx CMD off=0x%x addr=0x%08lx  CFG off=0x%x addr=0x%08lx  dataoff=%d\n",
           tag, a,
           LPORT_MDIO_CMD_REG_OFFSET, a + LPORT_MDIO_CMD_REG_OFFSET,
           LPORT_MDIO_CFG_REG_OFFSET, a + LPORT_MDIO_CFG_REG_OFFSET,
           lport_mdio_dataoff);

    for (i = 0; i < 8; i++)
    {
        uint32_t v = *(volatile uint32_t *)(a + i * 4);
        pr_err("BF-REG[%s] base+0x%02x = 0x%08x\n", tag, i * 4, v);
    }
}

/* Try to find a hidden DATA register in the MDIO block. */
static void mdio_probe_data_reg(void)
{
    static const unsigned long offs[] = { 0x08, 0x0c, 0x10, 0x14, 0x18, 0x1c };
    unsigned long a = MDIO_BLK_BASE;
    int i;

    mdio_reg_dump("probe");

    if (lport_mdio_dataoff >= 0)
    {
        pr_err("BF-REG[probe] dataoff forced to 0x%x (addr=0x%08lx), skipping scan\n",
               lport_mdio_dataoff, a + lport_mdio_dataoff);
        return;
    }

    for (i = 0; i < (int)(sizeof(offs) / sizeof(offs[0])); i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)(a + offs[i]);
        uint32_t old = *p;
        uint32_t rb;

        *p = 0xa5c35a3c;
        rb = *p;
        pr_err("BF-REG[probe] base+0x%02x (addr=0x%08lx): old=0x%08x wrote=0xa5c35a3c read=0x%08x %s\n",
               (unsigned)offs[i], a + offs[i], old, rb,
               (rb == 0xa5c35a3c) ? "WRITABLE -> DATA candidate" : "not writable");

        if (rb == 0xa5c35a3c && lport_mdio_dataoff < 0)
            lport_mdio_dataoff = (int)offs[i];

        *p = old;   /* restore */
    }

    pr_err("BF-REG[probe] result: dataoff=%d\n", lport_mdio_dataoff);
}

static void mdio_cmd_write_raw(uint32_t w)
{
    RU_REG_WRITE(0, LPORT_MDIO, CMD, w);
}

/* #124: raw CMD value for the write data phase, honouring lport_mdio_datashift */
static uint32_t mdio_cmd_word_write(const lport_mdio_control *c)
{
    uint32_t w = mdio_dbg_cmd_word(c);

    if (lport_mdio_datashift == 16)
    {
        w &= ~0xffffu;
        w |= ((uint32_t)(c->data_addr & 0xffff) << 16);
    }

    return w;
}

static void mdio_dbg_dump(const char *tag, const lport_mdio_control *c)
{
    pr_err("MDIO-DBG[%s] base=0x%08lx cmd=0x%08x busy=%d fail=%d op=%d phy=0x%02x reg/dev=0x%02x data=0x%04x\n",
           tag, (unsigned long)RU_BLK(LPORT_MDIO).addr[0], mdio_dbg_cmd_word(c),
           c->start_busy, c->fail, c->op_code, c->phy_prt_addr,
           c->reg_dev_addr, c->data_addr);
}

/* Decide whether this transaction is traced (first MDIO_DBG_BUDGET ones). */
static int mdio_dbg_trace(void)
{
    if (mdio_dbg_force)
        return 1;
    if (mdio_dbg_left <= 0)
        return 0;
    mdio_dbg_left--;
    return 1;
}

/*
 * Register block reachability + clause-45 probe. Called once from
 * lport_mdio_bus_init() (and again from lport_mdio_cfg_rearm() on the 2nd+ call
 * of lport_init_driver()).
 */
static void mdio_dbg_selftest(void)
{
    uint8_t fr, sp, div, cl, r_fr, r_sp, r_div, r_cl;
    lport_mdio_control c0, c1;
    uint16_t c45_id1 = 0, c45_id2 = 0, c22_id1 = 0, c22_id2 = 0;
    int rc, rc1, rc2, rc3, rc4;

    mdio_dbg_force = 1;

    /* 1) CFG register: write divider 13 (normal is 12) and read it back. */
    ag_drv_lport_mdio_cfg_get(&fr, &sp, &div, &cl);
    rc = ag_drv_lport_mdio_cfg_set(fr, sp, 13, cl);
    ag_drv_lport_mdio_cfg_get(&r_fr, &r_sp, &r_div, &r_cl);
    pr_err("MDIO-DBG[selftest-cfg] wrote div=13 (was %d) rc=%d, readback free_run=%d suppress=%d div=%d clause=%d -> %s\n",
           div, rc, r_fr, r_sp, r_div, r_cl,
           (r_div == 13) ? "CFG register WRITABLE" : "CFG register NOT writable (block not accessible)");
    ag_drv_lport_mdio_cfg_set(fr, sp, div, cl);

    /* 2) CMD/DATA register: write a magic data value with start_busy=0 (no
     *    transaction is started) and read it back. */
    ag_drv_lport_mdio_control_get(&c0);
    c1 = c0;
    c1.start_busy = 0;
    c1.fail = 0;
    c1.op_code = 0;
    c1.phy_prt_addr = 0;
    c1.reg_dev_addr = 0;
    c1.data_addr = 0xa5c3;
    ag_drv_lport_mdio_control_set(&c1);
    ag_drv_lport_mdio_control_get(&c1);
    pr_err("MDIO-DBG[selftest-cmd] wrote data=0xa5c3 busy=0, readback busy=%d fail=%d op=%d phy=0x%02x reg/dev=0x%02x data=0x%04x -> %s\n",
           c1.start_busy, c1.fail, c1.op_code, c1.phy_prt_addr, c1.reg_dev_addr, c1.data_addr,
           (c1.data_addr == 0xa5c3) ? "CMD/DATA register WRITABLE" : "CMD/DATA register NOT writable");
    ag_drv_lport_mdio_control_set(&c0);        /* restore */

    /* 3) Clause-45 probe: the exact transaction phy_drv_ext3.c uses to read the
     *    PHY ID of an external 8488x (addr from board param / module param). */
    rc1 = lport_mdio45_rd(0x1e, 0x01, 0x0002, &c45_id1);   /* PHY ID1 */
    rc2 = lport_mdio45_rd(0x1e, 0x01, 0x0003, &c45_id2);   /* PHY ID2 */
    pr_err("MDIO-DBG[probe-c45] addr=0x1e devad=0x01 regad=0x0002 rc=%d id1=0x%04x ; regad=0x0003 rc=%d id2=0x%04x\n",
           rc1, c45_id1, rc2, c45_id2);

    /* 4) Clause-22 probe for contrast (same PHY address, regs 2/3). */
    rc3 = lport_mdio22_rd(0x1e, 0x0002, &c22_id1);
    rc4 = lport_mdio22_rd(0x1e, 0x0003, &c22_id2);
    pr_err("MDIO-DBG[probe-c22] addr=0x1e reg=0x0002 rc=%d val=0x%04x ; reg=0x0003 rc=%d val=0x%04x\n",
           rc3, c22_id1, rc4, c22_id2);

    mdio_dbg_force = 0;
}

#if LPORT_MDIO_TRANS_INT
/* ---- BGW320 mdio timeout/self-heal state (interrupt build only) ---- */
static atomic64_t bgw_mdio_tx = ATOMIC64_INIT(0);
static atomic64_t bgw_mdio_err = ATOMIC64_INIT(0);
static atomic64_t bgw_mdio_cnt_timeout = ATOMIC64_INIT(0);
static atomic64_t bgw_mdio_cnt_timeout2 = ATOMIC64_INIT(0);
static atomic64_t bgw_mdio_cnt_bus_reset = ATOMIC64_INIT(0);
static int bgw_mdio_busy_cur;          /* consecutive busy/fail observations */
static int bgw_mdio_busy_max;          /* high-water mark of the above */
static unsigned long bgw_mdio_tx_mark; /* tx count at the last summary line */
static unsigned long bgw_mdio_sum_next;
static int bgw_mdio_sum_dirty;
/* at most 10 timeout/re-arm lines and one summary line per 10 s */
static DEFINE_RATELIMIT_STATE(bgw_mdio_rl, 10 * HZ, 10);

/* Print the aggregate line at most once per 10 s (or per 1000 transactions),
 * and only if something went wrong since the previous line. */
static void bgw_mdio_summary(void)
{
    unsigned long long tx;

    if (!bgw_mdio_sum_dirty)
        return;

    tx = (unsigned long long)atomic64_read(&bgw_mdio_tx);
    if (time_before(jiffies, bgw_mdio_sum_next) &&
        (tx - bgw_mdio_tx_mark) < 1000)
        return;

    pr_err("bgw-mdio: tx=%llu err=%llu to=%llu to2=%llu busrst=%llu busy_max=%d\n",
           tx,
           (unsigned long long)atomic64_read(&bgw_mdio_err),
           (unsigned long long)atomic64_read(&bgw_mdio_cnt_timeout),
           (unsigned long long)atomic64_read(&bgw_mdio_cnt_timeout2),
           (unsigned long long)atomic64_read(&bgw_mdio_cnt_bus_reset),
           bgw_mdio_busy_max);

    bgw_mdio_sum_dirty = 0;
    bgw_mdio_tx_mark = (unsigned long)tx;
    bgw_mdio_sum_next = jiffies + msecs_to_jiffies(10000);
}

/*
 * Bring the LPORT MDIO block back to a known state.
 * The 4.1 AG headers declare only CMD(0x0) and CFG(0x4) for this block and no
 * reset/disable bit, so there is nothing to pulse.  What we can do, and what
 * the board already relies on after a serdes/LPORT core reset
 * (lport_mdio_cfg_rearm()), is: mask DONE, drop the pending DONE/ERR status,
 * force CMD.busy=0 + clear the sticky W1C fail bit, re-program the MDIO clock
 * (free_run=1, divider=12) and finally drop any completion credit.
 * The completion reinit alone is what turns a permanently locked bus back into
 * a working one on the next transaction.
 */
static void bgw_mdio_bus_rearm(const char *why)
{
    lport_mdio_control c;
    uint8_t free_run = 0, suppress = 0, divider = 0, clause = 0;
    int have_cmd = !ag_drv_lport_mdio_control_get(&c);

    /* 1) mask DONE first: a late DONE must not leave completion credit */
    lport_mdio_intr_enable(LPORT_MDIO_DONE, 0);
    lport_mdio_intr_clear(LPORT_MDIO_DONE);
    lport_mdio_intr_clear(LPORT_MDIO_READ_ERROR);

    /* 2) CMD: no transaction running, clear the sticky fail bit (W1C) */
    if (have_cmd)
    {
        c.start_busy = 0;
        c.fail = 1;
        c.op_code = 0;
        ag_drv_lport_mdio_control_set(&c);
    }

    /* 3) re-program the MDIO clock block, same values as lport_mdio_bus_init() */
    if (!ag_drv_lport_mdio_cfg_get(&free_run, &suppress, &divider, &clause))
        ag_drv_lport_mdio_cfg_set(1, suppress, 12, clause);

    /* 4) no stale completion credit */
    reinit_completion(&mdio_done);

    atomic64_inc(&bgw_mdio_cnt_bus_reset);
    bgw_mdio_sum_dirty = 1;
    if (__ratelimit(&bgw_mdio_rl))
        pr_err("bgw-mdio: bus re-arm (%s) cnt=%llu busy_run=%d\n",
               why,
               (unsigned long long)atomic64_read(&bgw_mdio_cnt_bus_reset),
               bgw_mdio_busy_cur);
}

/* bad != 0: one more busy/fail observation; bad == 0: the bus works again. */
static void bgw_mdio_health(int bad)
{
    if (!bad)
    {
        bgw_mdio_busy_cur = 0;
        bgw_mdio_summary();
        return;
    }

    if (bgw_mdio_busy_cur < 0x7fffffff)
        bgw_mdio_busy_cur++;
    if (bgw_mdio_busy_cur > bgw_mdio_busy_max)
        bgw_mdio_busy_max = bgw_mdio_busy_cur;

    if (bgw_mdio_busy_reset > 0 && bgw_mdio_busy_cur >= bgw_mdio_busy_reset)
    {
        bgw_mdio_busy_cur = 0;
        bgw_mdio_bus_rearm("busy-storm");
    }
    bgw_mdio_summary();
}

/* Cheap in the default path: one load + test when the feature is off. */
#define BGW_MDIO_HEALTH(bad) do { if (bgw_mdio_timeout_ms > 0) bgw_mdio_health(bad); } while (0)

/* Firewall between the untouched original wait and the hardened one: with
 * bgw_mdio_timeout_ms == 0 the call site calls mdio_set_and_wait() verbatim
 * (its body is not modified at all), otherwise it calls the hardened version. */
static uint32_t mdio_set_and_wait(lport_mdio_control *control);
#define BGW_MDIO_WAIT(c) \
    ((bgw_mdio_timeout_ms > 0) ? bgw_mdio_set_and_wait(c) : mdio_set_and_wait(c))

/* Hardened replacement for the wait below; only reached when
 * bgw_mdio_timeout_ms > 0.  Same protocol (arm DONE, write CMD, wait, read
 * back) but with a deterministic completion state and a bounded wait. */
static uint32_t bgw_mdio_set_and_wait(lport_mdio_control *control)
{
    int rc = LPORT_ERR_OK;
    int trace = mdio_dbg_trace();
    int attempt;
    int max_attempts = (bgw_mdio_recover > 0) ? 2 : 1;
    unsigned long timeout = msecs_to_jiffies(bgw_mdio_timeout_ms);
    long w;

    if (trace)
        mdio_dbg_dump("pre", control);

    if (bgw_mdio_mode == 0)
        lport_mdio_fail_clear();

    atomic64_inc(&bgw_mdio_tx);

    for (attempt = 0; attempt < max_attempts; attempt++)
    {
        /* Deterministic completion state.  This is the actual lockup fix: drop
         * whatever credit an interrupted transaction left behind *before*
         * arming, so the wait below can only be satisfied by our own DONE. */
        lport_mdio_intr_clear(LPORT_MDIO_DONE);
        reinit_completion(&mdio_done);
        lport_mdio_intr_enable(LPORT_MDIO_DONE, 1);
        ag_drv_lport_mdio_control_set(control);

        if (trace)
        {
            lport_mdio_control rb = *control;
            ag_drv_lport_mdio_control_get(&rb);
            mdio_dbg_dump("post-write", &rb);
        }

        w = wait_for_completion_timeout(&mdio_done, timeout);
        if (w > 0)
            break;                      /* our DONE arrived */

        /* No DONE inside the budget: mask the interrupt immediately so a late
         * DONE cannot deposit credit for the next transaction. */
        lport_mdio_intr_enable(LPORT_MDIO_DONE, 0);
        atomic64_inc(&bgw_mdio_cnt_timeout);
        bgw_mdio_sum_dirty = 1;
        if (__ratelimit(&bgw_mdio_rl))
            pr_err("bgw-mdio: timeout phy=%d reg=%#x cnt=%llu\n",
                   control->phy_prt_addr, control->reg_dev_addr,
                   (unsigned long long)atomic64_read(&bgw_mdio_cnt_timeout));

        if (attempt + 1 >= max_attempts)
        {
            if (max_attempts > 1)
                atomic64_inc(&bgw_mdio_cnt_timeout2);
            atomic64_inc(&bgw_mdio_err);
            bgw_mdio_health(1);
            bgw_mdio_summary();
            return (uint32_t)-ETIMEDOUT; /* callers only test != 0 */
        }

        /* One self-heal attempt: un-stick the block, then re-issue exactly the
         * same command (control still carries start_busy/op/phy/dev/data). */
        bgw_mdio_bus_rearm("timeout");
    }

    rc = ag_drv_lport_mdio_control_get(control);
    if (rc || control->fail || control->start_busy)
    {
        pr_err("%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control->fail, control->start_busy);
        rc = LPORT_ERR_IO;
        atomic64_inc(&bgw_mdio_err);
        bgw_mdio_health(1);
    }
    else
    {
        bgw_mdio_health(0);
    }

    if (trace)
        mdio_dbg_dump("done", control);

    bgw_mdio_summary();
    return rc;
}

static void mdio_trans_done_isr(const lport_intr_info_s *info, void *priv)
{
    struct completion *mdio_done_isr = (struct completion *)priv;
    lport_mdio_intr_enable(LPORT_MDIO_DONE,0);
    lport_mdio_intr_clear(LPORT_MDIO_DONE);
    complete(mdio_done_isr);
}

static uint32_t mdio_set_and_wait(lport_mdio_control *control)
{
    int rc = LPORT_ERR_OK;
    int trace = mdio_dbg_trace();

    if (trace)
        mdio_dbg_dump("pre", control);

    if (bgw_mdio_mode == 0)
        lport_mdio_fail_clear();        /* #113 W1C-sticky; #149: vendor has no such write */

    //First Arm the mdio interrupt
    lport_mdio_intr_clear(LPORT_MDIO_DONE);
    lport_mdio_intr_enable(LPORT_MDIO_DONE,1);

    ag_drv_lport_mdio_control_set(control);

    if (trace)
    {
        lport_mdio_control rb = *control;
        ag_drv_lport_mdio_control_get(&rb);
        mdio_dbg_dump("post-write", &rb);
    }

    if (!wait_for_completion_interruptible_timeout(&mdio_done,mdio_timeout))
    {
        if (trace)
        {
            lport_mdio_control rb = *control;
            ag_drv_lport_mdio_control_get(&rb);
            mdio_dbg_dump("completion-timeout", &rb);
        }
        rc =  LPORT_ERR_IO;
        goto done;
    }

    rc = ag_drv_lport_mdio_control_get(control);
    if (rc || control->fail || control->start_busy)
    {
        pr_err("%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control->fail, control->start_busy);
        rc =  LPORT_ERR_IO;
    }

    if (trace)
        mdio_dbg_dump("done", control);

done:
    return rc;
}

#else
#define BGW_MDIO_HEALTH(bad) do { } while (0)   /* polling build (CFE): no completion */
#define BGW_MDIO_WAIT(c) mdio_set_and_wait(c)

static uint32_t mdio_set_and_wait(lport_mdio_control *control)
{
    int rc = LPORT_ERR_OK;
    uint32_t retries = LPORT_ACCESS_MDIO_TRANSACTION_RETRY;
    int trace = mdio_dbg_trace();

    if (trace)
        mdio_dbg_dump("pre", control);

    if (bgw_mdio_mode == 0)
        lport_mdio_fail_clear();        /* #113 W1C-sticky; #149: vendor has no such write */

    rc = ag_drv_lport_mdio_control_set(control);
    if (trace)
    {
        lport_mdio_control rb = *control;
        ag_drv_lport_mdio_control_get(&rb);
        mdio_dbg_dump("post-write", &rb);
    }
    if (rc)
    {
        pr_err("%s(%d):LPORT MDIO interface is not ready, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, control->fail, control->start_busy);
        return LPORT_ERR_IO;

    }

    /* Poll for transaction end & not error */
    do
    {
        UDELAY(10);
        rc = ag_drv_lport_mdio_control_get(control);
    }while ((!rc) && retries-- && control->start_busy && (!control->fail));

    if (!retries)
    {
        pr_err(
            "%s(%d):LPORT MDIO write transaction passed too many retries rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control->fail, control->start_busy);
        return LPORT_ERR_IO;
    }
    else if (control->fail || control->start_busy || rc)
    {
        pr_err(
            "%s(%d):LPORT MDIO write transaction failed or busy rc=%d,fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control->fail, control->start_busy);
        if (trace)
            mdio_dbg_dump("fail", control);
        return LPORT_ERR_IO;
    }
    if (trace)
        mdio_dbg_dump("done", control);
    return rc;
}
#endif


/*
 * ===== #113: fail bit is sticky (write-1-to-clear) =====
 * Every transaction below used to write fail = 0 together with the new command.
 * On this LPORT MDIO block the fail bit is sticky: once the first transaction
 * fails (e.g. while the external PHY core is still halted during firmware
 * load) it stays 1, and every following read reports fail=1 even though the
 * PHY answered -> the firmware verify loop never sees a success.
 * Clear it by writing 1 (W1C) before arming the next transaction.
 */
void lport_mdio_fail_clear(void)
{
    static int dbg_left = 8;
    lport_mdio_control c;

    if (ag_drv_lport_mdio_control_get(&c))
        return;
    if (!c.fail)
        return;

    c.start_busy = 0;
    c.op_code = 0;
    c.fail = 1;                 /* W1C */
    ag_drv_lport_mdio_control_set(&c);
    ag_drv_lport_mdio_control_get(&c);

    if (dbg_left-- > 0)
        pr_err("MDIO-FAILCLEAR: wrote fail=1 -> readback fail=%d busy=%d data=0x%04x\n",
               c.fail, c.start_busy, c.data_addr);
}

/* Raw snapshot of the CMD/DATA register, for diagnostics even when a
 * transaction failed (lport_mdio45_rd() returns before giving the data back).
 */
void lport_mdio_snapshot(uint32_t *cmd, int *fail, int *busy, uint16_t *data)
{
    lport_mdio_control c;

    if (ag_drv_lport_mdio_control_get(&c)) {
        if (cmd)
            *cmd = 0xffffffff;
        return;
    }
    if (cmd)
        *cmd = mdio_dbg_cmd_word(&c);
    if (fail)
        *fail = c.fail;
    if (busy)
        *busy = c.start_busy;
    if (data)
        *data = c.data_addr;
}

int lport_mdio_bus_init(void)
{
    int rc = LPORT_ERR_OK;
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;

#if LPORT_MDIO_TRANS_LOCKED
    mutex_init(&mdio_mtx);
#endif
#if LPORT_MDIO_TRANS_INT
    init_completion(&mdio_done);
    lport_mdio_intr_register(LPORT_MDIO_DONE,mdio_trans_done_isr, &mdio_done);
    mdio_timeout = msecs_to_jiffies(LPORT_ACCESS_MDIO_TRANSACTION_TIMEOUT_MS);
    pr_debug ("LPORT MDIO on Interrupt mode\n");
#endif

    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble,&mdio_clk_divider,&mdio_clause);
    /*
     * Reference clock (typically 250 MHz) is divided by 2x(mdio_clk_divider+1) to generate MDIO clock(MDC),
     * For example: 0 = 125MHz, 9 = 12.5MHz,  12 = 9.6MHz, 63 = 1.95MHz, 127 = 0.98MHz, 255 = 0.49MHz
     */
    mdio_clk_divider = 12;
    free_run_clk_enable = 1;
    rc = rc ? rc: ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble,mdio_clk_divider,mdio_clause);

    if (!bgw_phy_vendor && !mdio_dbg_selftest_done)
    {
        mdio_dbg_selftest_done = 1;
        mdio_probe_data_reg();
        if (!bgw_phy_vendor)
        mdio_dbg_selftest();
    }

    return rc;
}

/*
 * BGW320 (port4 = LPORT XFI + external NBASE-T PHY):
 * once a port is configured as PORT_XFI/PORT_HSGMII (serial), lport_serdes_init()
 * runs merlin_core_init()/lane init, which resets the LPORT core. The LPORT MDIO
 * CFG register (free_run_clk_enable / mdio_clk_divider) then falls back to its
 * default value -> MDC does not toggle and every c45 access fails with
 * fail=1 busy=0 (board: all 848xx probes report N/A).
 * This only rewrites the MDIO CFG; it does not re-register the interrupt or
 * re-init the completion (unlike lport_mdio_bus_init()).
 */
int lport_mdio_cfg_rearm(void)
{
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;
    int rc;

    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble,&mdio_clk_divider,&mdio_clause);
    pr_err("LPORT mdio cfg before re-arm: free_run=%d suppress=%d div=%d clause=%d (rc=%d)\n",
        free_run_clk_enable, supress_preamble, mdio_clk_divider, mdio_clause, rc);

    free_run_clk_enable = 1;
    mdio_clk_divider = 12;
    rc = rc ? rc : ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble,mdio_clk_divider,mdio_clause);
    if (rc)
        pr_err("LPORT mdio cfg re-arm write failed rc=%d\n", rc);

    /* post-serdes diagnostic snapshot: same checks as at bus init, for comparison */
    mdio_dbg_selftest();

    return rc;
}

/* #124: wait for a transaction that was already armed by mdio_arm_write().
 * Polling is used here on purpose: the interrupt path in mdio_set_and_wait()
 * re-writes CMD, which would clobber the just-latched data field.
 */
static uint32_t mdio_set_and_wait_armed(lport_mdio_control *control)
{
    uint32_t retries = LPORT_ACCESS_MDIO_TRANSACTION_RETRY;

    while (retries--)
    {
        ag_drv_lport_mdio_control_get(control);

        if (!control->start_busy)
            break;
    }

    if (control->start_busy)
    {
        pr_err("%s(%d):LPORT MDIO armed transaction timed out, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, control->fail, control->start_busy);
        BGW_MDIO_HEALTH(1);
        return LPORT_ERR_IO;
    }

    if (control->fail)
    {
        pr_err("%s(%d):LPORT MDIO armed transaction completed with fail=1, op=%d phy=0x%02x dev=0x%02x\n",
            __FUNCTION__, __LINE__, control->op_code, control->phy_prt_addr,
            control->reg_dev_addr);
        BGW_MDIO_HEALTH(1);
        return LPORT_ERR_IO;
    }

    return LPORT_ERR_OK;
}

int lport_mdio22_wr(uint16_t phyid,uint16_t addr, uint16_t data)
{
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;
    lport_mdio_control control;
    int rc = LPORT_ERR_OK;

    MDIO_CHECK_CNTX_LOCK;

    rc = ag_drv_lport_mdio_control_get(&control);
    if (rc || control.start_busy)
    {
        pr_err("%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control.fail, control.start_busy);
        BGW_MDIO_HEALTH(1);
        rc =  LPORT_ERR_IO;
        goto done;
    }
    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble,&mdio_clk_divider,&mdio_clause);

    mdio_clause = MDIO_CL22;

    rc = rc ? rc: ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble,mdio_clk_divider,mdio_clause);

    control.phy_prt_addr = phyid;
    control.reg_dev_addr = addr;
    control.data_addr = data;
    control.op_code =MDIO_WRITE;
    if (lport_mdio_preload && bgw_mdio_mode == 0)
    {
        lport_mdio_control p = control;
        p.start_busy = 0;
        mdio_cmd_write_raw(mdio_cmd_word_write(&p));
    }
    control.start_busy = 1;
    control.fail = 0;

    if ( BGW_MDIO_WAIT(&control) )
    {
        pr_err("%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control.fail, control.start_busy);
        rc =  LPORT_ERR_IO;
        goto done;
    }

done:
    MDIO_CNTX_UNLOCK;
    return rc;
}
#ifndef _CFE_
EXPORT_SYMBOL(lport_mdio22_wr);
#endif

int lport_mdio22_rd(uint16_t phyid,uint16_t addr, uint16_t *data)
{
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;
    lport_mdio_control control;
    int rc = LPORT_ERR_OK;

    MDIO_CHECK_CNTX_LOCK;
    rc = ag_drv_lport_mdio_control_get(&control);
    if(rc /* || control.fail */ || control.start_busy)
    {
        pr_err("%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control.fail, control.start_busy);
        BGW_MDIO_HEALTH(1);
        rc =  LPORT_ERR_IO;
        goto done;
    }
    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble,&mdio_clk_divider,&mdio_clause);

    mdio_clause = MDIO_CL22;

    rc = rc ? rc: ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble,mdio_clk_divider,mdio_clause);

    control.phy_prt_addr = phyid;
    control.reg_dev_addr = addr;
    control.start_busy = 1;
    control.op_code =MDIO_CL22_RD;
    control.fail = 0;

    if ( BGW_MDIO_WAIT(&control) )
    {
        pr_err("%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__,__LINE__, rc, control.fail, control.start_busy);
        rc =  LPORT_ERR_IO;
        goto done;
    }

    //read the result,mdio_set_and_wait also fetch the result
    *data = control.data_addr;

done:
    MDIO_CNTX_UNLOCK;
    return rc;
}
#ifndef _CFE_
EXPORT_SYMBOL(lport_mdio22_rd);
#endif

/* #124: latch the data field (START_BUSY=0) and then arm the transaction. */
static void mdio_arm_write(lport_mdio_control *control)
{
    if (lport_mdio_dataoff >= 0)
    {
        /* #125: payload goes to the (possibly hidden) DATA register, CMD carries
         * no data field at all -- this is the layout the hardware seems to want.
         */
        volatile uint32_t *dp =
            (volatile uint32_t *)(MDIO_BLK_BASE + lport_mdio_dataoff);
        lport_mdio_control p = *control;

        *dp = (uint32_t)(control->data_addr & 0xffff);
        p.data_addr = 0;
        p.start_busy = 0;
        mdio_cmd_write_raw(mdio_cmd_word_write(&p));   /* op/addr latch */
        control->data_addr = 0;
        control->start_busy = 1;
        mdio_cmd_write_raw(mdio_cmd_word_write(control));  /* arm */
        control->data_addr = 0;
        return;
    }

    if (lport_mdio_preload && bgw_mdio_mode == 0)
    {
        lport_mdio_control p = *control;

        p.start_busy = 0;
        mdio_cmd_write_raw(mdio_cmd_word_write(&p));   /* data + op latch here */
    }

    control->start_busy = 1;
    mdio_cmd_write_raw(mdio_cmd_word_write(control));  /* arm */
}

int lport_mdio45_rd(uint16_t phyid, uint16_t devid, uint16_t addr, uint16_t *data)
{
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;
    lport_mdio_control control;
    int rc = LPORT_ERR_OK;

    MDIO_CHECK_CNTX_LOCK;
    rc = ag_drv_lport_mdio_control_get(&control);
    if (rc || control.start_busy)
    {
        pr_err(
            "%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        BGW_MDIO_HEALTH(1);
        rc = LPORT_ERR_IO;
        goto done;
    }
    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble, &mdio_clk_divider,
        &mdio_clause);

    mdio_clause = MDIO_CL45;

    rc = rc ?
        rc :
        ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble, mdio_clk_divider,
            mdio_clause);

    //write the CL45 address
    control.phy_prt_addr = phyid;
    control.reg_dev_addr = devid;
    control.data_addr = addr;
    control.start_busy = 1;
    control.op_code = MDIO_CL45_ADDRESS;
    control.fail = 0;

    if (BGW_MDIO_WAIT(&control))
    {
        pr_err(
            "%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        rc = LPORT_ERR_IO;
        goto done;
    }

    //write the read request
    control.start_busy = 1;
    control.op_code = MDIO_CL45_RD;

    if (BGW_MDIO_WAIT(&control))
    {
        pr_err(
            "%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        rc = LPORT_ERR_IO;
        goto done;
    }

    //read the result,mdio_set_and_wait also fetch the result
    *data = control.data_addr;
done:
    MDIO_CNTX_UNLOCK;
    return rc;
}
#ifndef _CFE_
EXPORT_SYMBOL(lport_mdio45_rd);
#endif

int lport_mdio45_wr(uint16_t phyid, uint16_t devid, uint16_t addr,
    uint16_t data)
{
    uint8_t free_run_clk_enable;
    uint8_t supress_preamble;
    uint8_t mdio_clk_divider;
    uint8_t mdio_clause;
    lport_mdio_control control;
    int rc = LPORT_ERR_OK;

    MDIO_CHECK_CNTX_LOCK;
    rc = ag_drv_lport_mdio_control_get(&control);
    if (rc || control.start_busy)
    {
        pr_err( "%s(%d):LPORT MDIO interface is not ready rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        BGW_MDIO_HEALTH(1);
        rc = LPORT_ERR_IO;
        goto done;
    }
    rc = ag_drv_lport_mdio_cfg_get(&free_run_clk_enable,&supress_preamble, &mdio_clk_divider,
        &mdio_clause);

    mdio_clause = MDIO_CL45;

    rc = rc ?
        rc :
        ag_drv_lport_mdio_cfg_set(free_run_clk_enable,supress_preamble, mdio_clk_divider,
            mdio_clause);

    //write the CL45 address
    control.phy_prt_addr = phyid;
    control.reg_dev_addr = devid;
    control.data_addr = addr;
    control.start_busy = 1;
    control.op_code = MDIO_CL45_ADDRESS;
    control.fail = 0;

    if (BGW_MDIO_WAIT(&control))
    {
        pr_err(
            "%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        rc = LPORT_ERR_IO;
        goto done;
    }

    //write the data phase -- #124: latch data with START_BUSY=0 first
    control.op_code = MDIO_WRITE;
    control.data_addr = data;
    mdio_arm_write(&control);

    if (mdio_set_and_wait_armed(&control))
    {
        pr_err(
            "%s(%d):LPORT MDIO transaction failed rc=%d, fail=%d, busy=%d\n",
            __FUNCTION__, __LINE__, rc, control.fail, control.start_busy);
        rc = LPORT_ERR_IO;
        goto done;
    }

done:
    MDIO_CNTX_UNLOCK;
    return rc;
}
#ifndef _CFE_
EXPORT_SYMBOL(lport_mdio45_wr);
#endif
