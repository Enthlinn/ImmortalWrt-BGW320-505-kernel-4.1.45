/*
 * BGW320-505 TX sysb delay-release, "precise hold" edition
 *                                        (work/rdpa-delay/0002, see README.md)
 *
 * Problem this module addresses
 * -----------------------------
 * The QM TX "completion" ring is a *credit* ring: as soon as the QM has
 * consumed an outbound PD it returns the host buffer handle through the
 * recycle ring, long before the MAC has finished reading the frame out of
 * host DDR.  rdp_cpu_ring.c then calls bdmf_sysb_free() -> dev_kfree_skb_any()
 * immediately, so the frame memory can be handed to another CPU (or to
 * another skb) while the hardware is still DMA-reading it.
 *
 * Fix "A": do not free in the recycle callback; hold the sysb
 * bgw_tx_hdelay_us microseconds and free it afterwards.
 *
 * Why this version exists (measured on the board)
 * ----------------------------------------------
 * v1 (b65b05fb...) drained from a kthread with
 *     usleep_range(delay/2, delay)
 * and the measured hold time was 29-79 ms for a configured 2 ms.  Two kernel
 * facts explain that, both verified in this build tree:
 *
 *  1. kernel/linux-4.1/.config line 76: "# CONFIG_HIGH_RES_TIMERS is not set"
 *     and CONFIG_HZ=100.  usleep_range() is schedule_hrtimeout_range(), i.e. a
 *     hrtimer.  Without CONFIG_HIGH_RES_TIMERS __hrtimer_start_range_ns()
 *     (kernel/time/hrtimer.c) takes the "!hrtimer_is_hres_active()" branch and
 *     just enqueues on the jiffies-based timer base; expiry is only evaluated
 *     by hrtimer_run_queues() from the 10 ms tick.  So *every* usleep_range()
 *     in this kernel rounds up to 1-2 jiffies = 10-20 ms, no matter what is
 *     requested.  Adding slack/preemption gives the observed 29-79 ms.
 *  2. hrtimers cannot be used from this module anyway: every hrtimer symbol
 *     in kernel/linux-4.1/Module.symvers is EXPORT_SYMBOL_GPL
 *     (hrtimer_init, hrtimer_start, hrtimer_start_range_ns, hrtimer_cancel,
 *     hrtimer_try_to_cancel) and rdpa.ko is a Proprietary module, so modpost
 *     fails with "GPL-incompatible module rdpa.ko uses GPL-only symbol ..."
 *     exactly like ktime_get() did in v1.  A workqueue would be legal
 *     (schedule_delayed_work -> queue_delayed_work_on, EXPORT_SYMBOL) but its
 *     earliest expiry is also one jiffy, so it cannot be more precise either.
 *
 * Therefore the precision comes from the *producer* path instead of a timer:
 * bgw_txhold() is called for every locally generated frame (71 kpps measured
 * on the board, i.e. every ~14 us), and it now expires + frees the entries
 * that are already due *before* enqueueing the new one.  Expiry granularity
 * under load is therefore the inter-packet gap (tens of microseconds), the
 * hold time is delay + O(gap), and no timer/kthread wakeup is involved.
 *
 * Freeing there is safe: that is the very same context (recycle softirq with
 * BH disabled) in which the original code already called bdmf_sysb_free() ->
 * nbuff_free() -> dev_kfree_skb_any(); we free *older* sysbs whose pointers we
 * have already detached from the ring, and we never free under the spinlock.
 * The batch is bounded (BGW_TXH_INBAND_MAX) so the BH-disabled window cannot
 * grow with the queue depth.
 *
 * The kthread is kept as a *backup* only: it covers the tail left over when
 * the traffic stops (nothing would expire in-band any more) and prints the
 * 2 s summary.  Its usleep_range() is computed from the time to the earliest
 * expiry as requested, but on this kernel it still rounds to a jiffy, which is
 * precisely why it is no longer on the critical path.
 *
 * Hard rules honoured here
 * ------------------------
 *  - bgw_tx_hdelay_us == 0 (default) means the recycle callback takes exactly
 *    the original path: test the global, then call bdmf_sysb_free() itself.
 *    This file then never holds, never frees and never touches a sysb; the
 *    code in rdp_cpu_ring.c is *unchanged* by this version, so the default
 *    path is bit-identical to v1 (and to the original) at the object level.
 *  - No skb_get() / no reference counting: we only *postpone* the free that
 *    the original code would have done right away.  Every queued sysb is
 *    freed exactly once, either in-band, by the kthread, or by the caller when
 *    the queue is full (bgw_txhold() returns 0 and the caller frees it).
 *  - The enqueue path only does spin_lock_irqsave() + two stores + counters,
 *    no allocation, no sleeping, no printk.
 *  - Only the "locally generated skb" branch of the recycle path is queued.
 *    The BPM feed-ring branch (rx_desc.abs.from_feed_ring) is never touched.
 *
 * Timing uses the raw monotonic clock (getrawmonotonic64(), EXPORT_SYMBOL and
 * therefore usable from this proprietary module), not jiffies, so the hold
 * window is exact in microseconds regardless of HZ.
 *
 * v3: per-interface exemption (work/txh-skip, work/txh-skip-report.md)
 * ------------------------------------------------------------------
 * The zero-frame race this module fixes was only ever measured on the GbE
 * (1G/5G) MACs.  The 2.5G AE port (netdev eth5) runs through the very same
 * rdpa host-TX ring, and there the hold is actively harmful: a held skb keeps
 * its socket's sk_wmem_alloc accounted for the whole hold time, so a
 * multi-stream sender stalls on wmem while the link, the CPU and the QM are
 * idle (measured: 2 streams 1716 Mbps with delay 0 vs 196+177 Mbps with
 * delay 2000, tx_dropped=0, CPU ~10%).
 *
 * Therefore the hold is now decided per egress interface.  The module
 * parameter bgw_txh_skip is a comma separated list of netdev names (default
 * "eth5").  A frame whose egress netdev name matches is *not* queued: the
 * recycle callback gets 0 back and frees it immediately, i.e. exactly the
 * original, pre-v2 path.  Every other interface keeps the v2 hold unchanged,
 * and with bgw_tx_hdelay_us == 0 the whole decision is never reached.
 *
 * Interface identification: the object passed to bgw_txhold() is the skb
 * itself.  rdp_cpu_ring.c hands over the same pointer it used to pass to
 * bdmf_sysb_free() (nbuff_free()), and enet passes
 * (bdmf_sysb)dispatch_info->pNBuff to rdpa_cpu_send_sysb(), so nbuff ==
 * sk_buff.  enet never rewrites skb->dev on the TX path: the stack or the
 * bridge sets it to the egress netdev and it is still valid when this
 * callback frees the skb, so skb->dev->name is a direct, cheap and exact
 * test.  A non-skbuff (fkbuff) or a NULL skb->dev does not match, which
 * keeps the v2 behaviour for that frame.
 */

#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/delay.h>
#include <linux/spinlock.h>
#include <linux/atomic.h>
#include <linux/timekeeping.h>
#include <linux/jiffies.h>
#include <linux/sched.h>
#include <linux/err.h>
#include <linux/netdevice.h>
#include <linux/printk.h>

#include "bdmf_dev.h"

/* Static ring: 16384 entries is the hard upper bound, bgw_txh_max sets the
 * effective capacity at run time.  16384 * (8 + 8) = 256 KiB of .bss. */
#define BGW_TXH_N              16384u
#define BGW_TXH_MASK           (BGW_TXH_N - 1u)
#define BGW_TXH_IDLE_MS        100      /* poll period while delay == 0 */
#define BGW_TXH_PRINT_MS       2000     /* summary period while delay > 0 */
#define BGW_TXH_SLEEP_CAP_US   20000    /* never ask to sleep longer than this */

/* Entries detached and freed per spin_lock/unlock in bgw_txh_drain().  Small
 * enough to keep the BH-disabled window short even when the queue is deep. */
#define BGW_TXH_BATCH          32u
/* Hard cap on entries freed per recycle callback (in-band drain).  At the
 * measured 71 kpps only ~2 entries per call are due with a 2 ms hold; the cap
 * only matters after a traffic pause and keeps the callback latency bounded. */
#define BGW_TXH_INBAND_MAX     64u

#define BGW_TXH_TICK_DEF_US    250
#define BGW_TXH_TICK_MIN_US    50
#define BGW_TXH_TICK_MAX_US    5000

/* 0 = original behaviour (free right away).  >0 = hold this many microseconds
 * before freeing.  Non-static on purpose: rdp_cpu_ring.c tests it directly so
 * that the default path stays a single "load global + branch". */
int bgw_tx_hdelay_us = 0;
module_param_named(bgw_tx_hdelay_us, bgw_tx_hdelay_us, int, 0644);
MODULE_PARM_DESC(bgw_tx_hdelay_us, "hold TX sysb this many usec before free (0=original)");

static int bgw_txh_max = 8192;
module_param_named(bgw_txh_max, bgw_txh_max, int, 0644);
MODULE_PARM_DESC(bgw_txh_max, "delay queue capacity (default 8192, max 16384)");

/* Granularity of the backup kthread's wakeup and of its sleep slack, in usec.
 * It is on the coarse (jiffies) path of this kernel; see the header comment. */
static int bgw_txh_tick_us = BGW_TXH_TICK_DEF_US;
module_param_named(bgw_txh_tick_us, bgw_txh_tick_us, int, 0644);
MODULE_PARM_DESC(bgw_txh_tick_us, "backup drain wakeup granularity in usec (50..5000, default 250)");

/* v3 per-interface exemption.  Comma separated netdev names whose TX sysbs
 * bypass the hold (default "eth5", the 2.5G AE port); "" disables the
 * exemption, i.e. every interface is held exactly like v2.  The list is
 * parsed once at module init: this module cannot be unloaded, so a run-time
 * change of the string has no effect on the match table. */
#define BGW_TXH_SKIP_MAX   8

static char *bgw_txh_skip = "eth5";
module_param_named(bgw_txh_skip, bgw_txh_skip, charp, 0644);
MODULE_PARM_DESC(bgw_txh_skip, "comma separated TX netdev names that skip the hold (default eth5)");

/* Diagnostics only: >0 logs the first few distinct egress dev names seen on
 * the hold path.  Never changes the data path; 0 keeps the board quiet. */
static int bgw_txh_dbg = 0;
module_param_named(bgw_txh_dbg, bgw_txh_dbg, int, 0644);
MODULE_PARM_DESC(bgw_txh_dbg, "log first distinct egress dev names on the TX hold path (debug)");

struct bgw_txh_skip_ent {
    char name[IFNAMSIZ];
    atomic64_t n_skipped;
    int logged;
};

static struct bgw_txh_skip_ent bgw_txh_skip_tab[BGW_TXH_SKIP_MAX];
static int bgw_txh_skip_cnt;    /* number of valid entries, 0 = exemption off */

static char bgw_txh_dbg_name[BGW_TXH_SKIP_MAX][IFNAMSIZ];
static int  bgw_txh_dbg_cnt;

/* Parse bgw_txh_skip into the match table.  Called from module init (process
 * context) before the TX path can run, so plain stores suffice; the data path
 * only ever reads the table afterwards.  Names longer than IFNAMSIZ-1 and
 * empty tokens are dropped (they simply never match). */
static void bgw_txh_skip_parse(const char *s)
{
    char buf[128];
    int len;
    int i = 0;
    int n = 0;

    memset(bgw_txh_skip_tab, 0, sizeof(bgw_txh_skip_tab));
    bgw_txh_skip_cnt = 0;
    if (!s || !*s)
        return;

    len = (int)strlen(s);
    if (len > (int)sizeof(buf) - 1)
        len = (int)sizeof(buf) - 1;
    memcpy(buf, s, len);
    buf[len] = 0;

    while (i <= len && n < BGW_TXH_SKIP_MAX)
    {
        char *tok;
        int tl;

        while (i < len && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == ','))
            i++;
        if (i >= len)
            break;
        tok = &buf[i];
        while (i < len && buf[i] != ',')
            i++;
        tl = (int)(&buf[i] - tok);
        while (tl > 0 && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t'))
            tl--;
        if (tl <= 0)
            continue;
        if (tl > IFNAMSIZ - 1)
            tl = IFNAMSIZ - 1;
        memcpy(bgw_txh_skip_tab[n].name, tok, tl);
        bgw_txh_skip_tab[n].name[tl] = 0;
        atomic64_set(&bgw_txh_skip_tab[n].n_skipped, 0);
        bgw_txh_skip_tab[n].logged = 0;
        n++;
    }
    bgw_txh_skip_cnt = n;
}

/* Match one egress netdev name against the skip table.  Returns the entry
 * index or -1.  One strncmp per configured name (normally exactly one). */
static inline int bgw_txh_skip_hit(const char *name)
{
    int i;

    for (i = 0; i < bgw_txh_skip_cnt; i++)
    {
        if (!strncmp(name, bgw_txh_skip_tab[i].name, IFNAMSIZ))
            return i;
    }
    return -1;
}

/* bgw_txh_dbg helper: remember and announce each distinct egress name once. */
static void bgw_txh_dbg_dev(const char *name, unsigned int ifidx)
{
    int i;

    if (bgw_txh_dbg <= 0)
        return;
    for (i = 0; i < bgw_txh_dbg_cnt; i++)
    {
        if (!strncmp(bgw_txh_dbg_name[i], name, IFNAMSIZ))
            return;
    }
    if (bgw_txh_dbg_cnt >= BGW_TXH_SKIP_MAX)
        return;
    strncpy(bgw_txh_dbg_name[bgw_txh_dbg_cnt], name, IFNAMSIZ - 1);
    bgw_txh_dbg_name[bgw_txh_dbg_cnt][IFNAMSIZ - 1] = 0;
    bgw_txh_dbg_cnt++;
    pr_info("bgw-txh: dbg hold dev=%s ifidx=%u\n", name, ifidx);
}

static void *bgw_txh_sysb[BGW_TXH_N];
static u64   bgw_txh_ns[BGW_TXH_N];
static DEFINE_SPINLOCK(bgw_txh_lock);

/* Monotonic counters: index = counter & BGW_TXH_MASK.  Using counters instead
 * of wrapped indices means a run-time change of bgw_txh_max can never make
 * two different live entries share a slot (it only changes the fullness
 * threshold). */
static u64 bgw_txh_head;
static u64 bgw_txh_tail;
static u64 bgw_txh_n_held;
static u64 bgw_txh_n_freed;
static u64 bgw_txh_n_drop_full;

/* Hold-time statistics for the 2 s summary line.  They describe the interval
 * since the previous print (reset on every print), so a run-time change of
 * bgw_tx_hdelay_us shows up in the very next line. */
static u64 bgw_txh_sum_ns;
static u64 bgw_txh_stat_cnt;
static u64 bgw_txh_max_ns;

static struct task_struct *bgw_txh_task;
/* Set while the module is being torn down: a recycle callback that raced with
 * bgw_txhold_stop() must free the sysb itself instead of queueing it after the
 * final drain (otherwise that one skb would leak). */
static int bgw_txh_stopping;

/* Raw monotonic time in ns.  ktime_get_ns() would be the natural call but
 * ktime_get() is EXPORT_SYMBOL_GPL and rdpa.ko is a proprietary module, so we
 * use the non-GPL getrawmonotonic64() (same clocksource, not NTP-corrected,
 * which is exactly what a hold interval wants). */
static inline u64 bgw_txh_now_ns(void)
{
    struct timespec64 ts;

    getrawmonotonic64(&ts);
    return (u64)ts.tv_sec * 1000000000ULL + (u64)ts.tv_nsec;
}

static inline unsigned int bgw_txh_tick(void)
{
    int t = READ_ONCE(bgw_txh_tick_us);

    if (t < BGW_TXH_TICK_MIN_US)
        t = BGW_TXH_TICK_MIN_US;
    else if (t > BGW_TXH_TICK_MAX_US)
        t = BGW_TXH_TICK_MAX_US;
    return (unsigned int)t;
}

/*
 * Pop every entry that is older than hold_ns (or all of them when all != 0)
 * and free it.  max_total != 0 limits the number of entries freed by this
 * call (used by the in-band path); 0 means "no limit".
 *
 * Entries are detached in batches under the lock and freed outside it.  A
 * detached slot cannot be reused for another BGW_TXH_BATCH (or, when the ring
 * is full, 16384) enqueues, and we only ever hold the pointer value, so the
 * free is safe after the unlock.
 */
static void bgw_txh_drain(u64 now, int all, u64 hold_ns, unsigned int max_total)
{
    void *batch[BGW_TXH_BATCH];
    unsigned long flags;
    unsigned int done = 0;
    unsigned int n;
    unsigned int i;
    u64 age;

    for (;;)
    {
        n = 0;
        spin_lock_irqsave(&bgw_txh_lock, flags);
        while (n < BGW_TXH_BATCH &&
               (max_total == 0 || done < max_total) &&
               bgw_txh_head != bgw_txh_tail)
        {
            age = now - bgw_txh_ns[bgw_txh_tail & BGW_TXH_MASK];
            if (!all && age < hold_ns)
                break;
            batch[n++] = bgw_txh_sysb[bgw_txh_tail & BGW_TXH_MASK];
            bgw_txh_sysb[bgw_txh_tail & BGW_TXH_MASK] = NULL;
            bgw_txh_tail++;
            bgw_txh_n_freed++;
            bgw_txh_sum_ns += age;
            bgw_txh_stat_cnt++;
            if (age > bgw_txh_max_ns)
                bgw_txh_max_ns = age;
        }
        spin_unlock_irqrestore(&bgw_txh_lock, flags);

        for (i = 0; i < n; i++)
        {
            if (batch[i])
                bdmf_sysb_free(batch[i]);
        }
        done += n;

        if (n < BGW_TXH_BATCH)
            break;                      /* queue empty or oldest not due yet */
        if (max_total != 0 && done >= max_total)
            break;                      /* in-band budget for this call used up */
        now = bgw_txh_now_ns();
    }
}

/*
 * Time until the oldest entry is due, in ns.  Returns 0 when the queue is
 * empty.  The values are read without the lock on purpose: a stale answer
 * only changes how long the *backup* kthread sleeps.
 */
static int bgw_txh_remain_ns(u64 hold_ns, u64 *remain)
{
    unsigned long flags;
    u64 tail;
    u64 head;
    u64 due;
    u64 now;

    spin_lock_irqsave(&bgw_txh_lock, flags);
    head = bgw_txh_head;
    tail = bgw_txh_tail;
    due = (head == tail) ? 0 : bgw_txh_ns[tail & BGW_TXH_MASK];
    spin_unlock_irqrestore(&bgw_txh_lock, flags);

    if (head == tail)
        return 0;

    now = bgw_txh_now_ns();
    due += hold_ns;
    *remain = (due > now) ? (due - now) : 0;
    return 1;
}

static void bgw_txh_summary(int delay_us, unsigned int tick_us)
{
    unsigned long flags;
    u64 held;
    u64 freed;
    u64 drop;
    u64 qlen;
    u64 cnt;
    u64 avg_ns;
    u64 max_ns;
    char skip[192];
    int pos = 0;
    int i;

    spin_lock_irqsave(&bgw_txh_lock, flags);
    held  = bgw_txh_n_held;
    freed = bgw_txh_n_freed;
    drop  = bgw_txh_n_drop_full;
    qlen  = bgw_txh_head - bgw_txh_tail;
    cnt   = bgw_txh_stat_cnt;
    avg_ns = cnt ? (bgw_txh_sum_ns / cnt) : 0;
    max_ns = bgw_txh_max_ns;
    bgw_txh_sum_ns = 0;
    bgw_txh_stat_cnt = 0;
    bgw_txh_max_ns = 0;
    spin_unlock_irqrestore(&bgw_txh_lock, flags);

    /* Per-interface exemption counters.  A skipped frame never enters the
     * queue, so avg_hold_us/max_hold_us describe only the *held* (non-skip)
     * interfaces; skip_<name> shows how many frames bypassed the hold. */
    skip[0] = 0;
    for (i = 0; i < bgw_txh_skip_cnt && pos < (int)sizeof(skip); i++)
    {
        u64 n = (u64)atomic64_read(&bgw_txh_skip_tab[i].n_skipped);
        int r;

        if (!n)
            continue;
        r = snprintf(skip + pos, sizeof(skip) - (size_t)pos,
                     " skip_%s=%llu", bgw_txh_skip_tab[i].name,
                     (unsigned long long)n);
        if (r < 0)
            break;
        pos += r;
    }

    pr_info("bgw-txh: delay_us=%d tick_us=%u held=%llu freed=%llu drop=%llu qlen=%d avg_hold_us=%llu max_hold_us=%llu%s\n",
            delay_us,
            tick_us,
            (unsigned long long)held,
            (unsigned long long)freed,
            (unsigned long long)drop,
            (int)qlen,
            (unsigned long long)(avg_ns / 1000ULL),
            (unsigned long long)(max_ns / 1000ULL),
            skip);
}

static int bgw_txh_thread(void *arg)
{
    unsigned long last_print = jiffies;
    unsigned int tick;
    unsigned int lo;
    unsigned int hi;
    u64 hold_ns;
    u64 remain;
    int d;

    (void)arg;

    while (!kthread_should_stop())
    {
        d = READ_ONCE(bgw_tx_hdelay_us);
        tick = bgw_txh_tick();

        if (d > 0)
        {
            hold_ns = (u64)d * 1000ULL;

            /* Backup drain: normally a no-op because the producer path has
             * already freed everything that was due.  It only matters for the
             * tail after the traffic stopped. */
            bgw_txh_drain(bgw_txh_now_ns(), 0, hold_ns, 0);

            if (time_after_eq(jiffies, last_print + msecs_to_jiffies(BGW_TXH_PRINT_MS)))
            {
                last_print = jiffies;
                bgw_txh_summary(d, tick);
            }

            /* Sleep until the earliest expiry (at least one tick, at most
             * BGW_TXH_SLEEP_CAP_US).  On this kernel (HZ=100, no high-res
             * timers) this still rounds up to a jiffy; the precise part of the
             * hold is done in-band, so that only affects the idle tail. */
            if (bgw_txh_remain_ns(hold_ns, &remain))
            {
                lo = (unsigned int)(remain / 1000ULL);
                if (lo < tick)
                    lo = tick;
                if (lo > BGW_TXH_SLEEP_CAP_US)
                    lo = BGW_TXH_SLEEP_CAP_US;
                hi = lo + tick;
                usleep_range(lo, hi);
            }
            else
            {
                /* Queue empty: stay responsive instead of sleeping 1 ms+. */
                usleep_range(200, 400);
            }
        }
        else
        {
            /* Delay switched off at run time: never leave anything held. */
            bgw_txh_drain(bgw_txh_now_ns(), 1, 0, 0);
            msleep(BGW_TXH_IDLE_MS);
        }
    }

    /* Module unload: release everything still queued. */
    bgw_txh_drain(bgw_txh_now_ns(), 1, 0, 0);

    return 0;
}

/*
 * Called from the recycle path (local_bh_disable context) when the caller has
 * already checked bgw_tx_hdelay_us > 0.
 *
 * Returns 1 when the sysb was queued (it will be freed later, either in-band
 * or by the kthread) and 0 when it must be freed by the caller right away
 * (queue full or NULL).  Never blocks.
 */
int bgw_txhold(void *sysb)
{
    unsigned long flags;
    unsigned int cap;
    u64 hold_ns;
    u64 now;
    int c;
    int d;
    int rc = 1;

    if (!sysb)
        return 0;
    if (READ_ONCE(bgw_txh_stopping))
        return 0;               /* teardown: let the caller free right away */

    d = READ_ONCE(bgw_tx_hdelay_us);
    if (d <= 0)
        return 0;               /* switched off concurrently: free right away */

    hold_ns = (u64)d * 1000ULL;

    /* v3: per-interface exemption (see the header comment).  Identify the
     * egress netdev through skb->dev (nbuff == sk_buff on this path), then
     * either bypass the hold for a configured name or fall through to the
     * unchanged v2 queue.  Both the skip test and the optional debug line are
     * off/cheap when they are not needed. */
    if (bgw_txh_skip_cnt || bgw_txh_dbg > 0)
    {
        struct sk_buff *skb;
        const char *name = NULL;
        unsigned int ifidx = 0;

        if (sysb && IS_SKBUFF_PTR(sysb) &&
            (skb = PNBUFF_2_SKBUFF(sysb)) != NULL && skb->dev)
        {
            name  = skb->dev->name;
            ifidx = (unsigned int)skb->dev->ifindex;
        }

        if (bgw_txh_dbg > 0 && name)
            bgw_txh_dbg_dev(name, ifidx);

        if (name && bgw_txh_skip_cnt)
        {
            int hit = bgw_txh_skip_hit(name);

            if (hit >= 0)
            {
                atomic64_inc(&bgw_txh_skip_tab[hit].n_skipped);
                if (!bgw_txh_skip_tab[hit].logged)
                {
                    bgw_txh_skip_tab[hit].logged = 1;
                    pr_info("bgw-txh: skip %s (ifidx=%u)\n",
                            bgw_txh_skip_tab[hit].name, ifidx);
                }
                /* Do not hold this frame: the caller frees it right away,
                 * exactly like the original pre-v2 code.  If frames of other
                 * interfaces are queued, still expire them in-band so that
                 * mixing AE with 1G traffic keeps the v2 hold timing for the
                 * ports that need it. */
                if (READ_ONCE(bgw_txh_head) != READ_ONCE(bgw_txh_tail))
                    bgw_txh_drain(bgw_txh_now_ns(), 0, hold_ns, BGW_TXH_INBAND_MAX);
                return 0;
            }
        }
    }

    now = bgw_txh_now_ns();

    /* In-band expiry: this is where the hold time is actually made precise.
     * The call rate is the TX packet rate, so entries are released within one
     * inter-packet gap of their due time instead of within one 10 ms tick. */
    bgw_txh_drain(now, 0, hold_ns, BGW_TXH_INBAND_MAX);

    c = READ_ONCE(bgw_txh_max);
    if (c <= 0)
        cap = 1u;
    else if (c > (int)BGW_TXH_N)
        cap = BGW_TXH_N;
    else
        cap = (unsigned int)c;

    spin_lock_irqsave(&bgw_txh_lock, flags);
    if ((bgw_txh_head - bgw_txh_tail) >= (u64)cap)
    {
        /* Full: let the caller free now; never leak, never spin. */
        bgw_txh_n_drop_full++;
        rc = 0;
    }
    else
    {
        bgw_txh_sysb[bgw_txh_head & BGW_TXH_MASK] = sysb;
        bgw_txh_ns[bgw_txh_head & BGW_TXH_MASK] = now;
        bgw_txh_head++;
        bgw_txh_n_held++;
    }
    spin_unlock_irqrestore(&bgw_txh_lock, flags);

    return rc;
}

/*
 * Start the release thread.  Called from rdpa_module_init() so that it is
 * never started from the BH-disabled recycle path (kthread_run sleeps).
 * With bgw_tx_hdelay_us == 0 the thread only sleeps and never frees anything.
 */
int bgw_txhold_init(void)
{
    if (bgw_txh_task)
        return 0;

    /* v3: build the per-interface exemption table before any TX can happen.
     * Empty/missing names leave bgw_txh_skip_cnt == 0 (v2 behaviour). */
    bgw_txh_skip_parse(bgw_txh_skip);
    if (bgw_txh_skip_cnt)
    {
        int i;

        for (i = 0; i < bgw_txh_skip_cnt; i++)
            pr_info("bgw-txh: skip-list[%d]=%s\n", i, bgw_txh_skip_tab[i].name);
    }
    else
    {
        pr_info("bgw-txh: skip-list empty, holding all interfaces\n");
    }

    WRITE_ONCE(bgw_txh_stopping, 0);
    bgw_txh_task = kthread_run(bgw_txh_thread, NULL, "bgw_txh");
    if (IS_ERR(bgw_txh_task))
    {
        int rc = (int)PTR_ERR(bgw_txh_task);

        bgw_txh_task = NULL;
        pr_err("bgw-txh: kthread_run failed (%d)\n", rc);
        return rc;
    }

    return 0;
}

/*
 * Stop the thread and free everything still queued.  Called from
 * rdpa_module_exit() *before* the rest of the teardown: setting the delay to 0
 * first makes any late recycle callback free immediately instead of queueing.
 */
void bgw_txhold_stop(void)
{
    WRITE_ONCE(bgw_txh_stopping, 1);
    WRITE_ONCE(bgw_tx_hdelay_us, 0);

    if (bgw_txh_task)
    {
        kthread_stop(bgw_txh_task);
        bgw_txh_task = NULL;
    }

    bgw_txh_drain(bgw_txh_now_ns(), 1, 0, 0);
}
