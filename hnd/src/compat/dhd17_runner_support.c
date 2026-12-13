/*
 * dhd17_runner_support.c -- A-54b: host-side definitions for the runner knobs
 * and diagnostics that dhd_runner.c (and the runner hooks in the dhd sources)
 * reference.
 *
 * Why this file exists
 * --------------------
 * The runner glue was developed in work/hnd17-port-runner on top of a dhd tree
 * that carries those definitions in src/compat/dhd17_port_compat.c,
 * src/dhd_sys/dhd_linux.c and src/dhd_sys/dhd_msgbuf.c.  The A-53 baseline tree
 * (work/hnd17-port) does not carry those edits, so a DHD_B_RUNNER=1 build there
 * leaves ~20 bgw_ and dhd17_ prefixed symbols undefined and the module
 * cannot insmod
 * ("Unknown symbol ...", 21 lines, then "wl driver adapter failed").
 *
 * In the passive step (A-54: attach only, advertise no offload) every one of
 * these is either
 *   - a knob whose default keeps the feature OFF, or
 *   - a diagnostic that is never called on the passive path,
 * so defining them here is behaviourally inert for A-54 while making the
 * module loadable.
 *
 * IMPORTANT: anything that becomes load-bearing from A-55 on (txoffl/wakeup,
 * rx offload, rxpost kick, HWA rx enable, mem-reserve) must be replaced with
 * the real implementation from work/hnd17-port-runner instead of the inert
 * default below.
 *
 * Compiled only when DHD_B_RUNNER=1 (see Kbuild), so DHD_B_RUNNER=0 builds stay
 * byte-identical to the a53 baseline.
 */

#include <linux/types.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>

#include <bcmutils.h>
#include <dhd.h>

/*
 * A-54g: the knobs are inert in the passive build, but registering them as
 * module parameters still creates sysfs nodes whose *default values* become
 * observable runtime state (and A-27 tuned some of them for the non-runner
 * build).  In passive we keep the variables (dhd_runner.c references them at
 * compile time) but register no parameter, so the runtime surface is exactly
 * the a53 one.
 */
#if defined(BGW_RNR_PASSIVE)
#define BGW_RNR_PARAM(_name, _type)
#else
#define BGW_RNR_PARAM(_name, _type)	module_param(_name, _type, 0644)
#endif

struct dhd_pub;

/* ------------------------------------------------------------------------ */
/* Knobs (module parameters).  Defaults mirror the runner branch so that a    */
/* later step that reuses them keeps the same semantics; several are only     */
/* read on paths the passive build never reaches.                             */
/* ------------------------------------------------------------------------ */
int bgw_dhd_runner_mkcpu = 1;
BGW_RNR_PARAM(bgw_dhd_runner_mkcpu, int);

int bgw_dhd_runner_mkport = 1;
BGW_RNR_PARAM(bgw_dhd_runner_mkport, int);

int bgw_dhd_runner_lsfc = 0;
BGW_RNR_PARAM(bgw_dhd_runner_lsfc, int);

int bgw_dhd_runner_rxoffl = -1;
BGW_RNR_PARAM(bgw_dhd_runner_rxoffl, int);

int bgw_dhd_idma_wakeup = 0;	/* A-27: stock PCIH2D_MailBox 0x140, no hwawkup */
BGW_RNR_PARAM(bgw_dhd_idma_wakeup, int);

int bgw_dhd_rnr_rxpost_idx = 0;	/* A-27: stock (no forced rxpost wr sync) */
BGW_RNR_PARAM(bgw_dhd_rnr_rxpost_idx, int);

int bgw_dhd_rnr_rxpost_force = 0;
BGW_RNR_PARAM(bgw_dhd_rnr_rxpost_force, int);

int bgw_dhd_hwa_rxpost = 1;
BGW_RNR_PARAM(bgw_dhd_hwa_rxpost, int);

int bgw_dhd_pktid_guard = 1;
BGW_RNR_PARAM(bgw_dhd_pktid_guard, int);

int bgw_dhd_runner_probe = 1;
BGW_RNR_PARAM(bgw_dhd_runner_probe, int);

int bgw_runner_probe_period = 30;
BGW_RNR_PARAM(bgw_runner_probe_period, int);

int bgw_runner_probe_count = 5;
BGW_RNR_PARAM(bgw_runner_probe_count, int);

/* ------------------------------------------------------------------------ */
/* Counters / per-event arrays (diagnostics only).                           */
/* ------------------------------------------------------------------------ */
unsigned long bgw_rnr_txpost_calls;
unsigned long bgw_rnr_policy_hw;
unsigned long bgw_rnr_policy_sw;
int bgw_rnr_policy_last = -1;		/* -1 = never called, 0 = SW, 1 = HW */
unsigned long bgw_rnr_hwa[BGW_RNR_HWA_MAX];
unsigned long bgw_dhd_rx_diag[BGW_RX_DIAG_MAX];

/* ------------------------------------------------------------------------ */
/* Diagnostics / probes: no-ops on the passive path.                         */
/* ------------------------------------------------------------------------ */
void bgw_runner_probe_start(void)
{
}

void bgw_runner_probe_stop(void)
{
}

unsigned long dhd17_pktid_guard_skip(const char *reason, uint32 pktid,
                                     void *pkt, uint32 pkttype)
{
	return 0UL;
}

unsigned long dhd17_pktid_guard_count(void)
{
	return 0UL;
}

void dhd17_rxpost_diag_dump(void *dhd_pub)
{
}

void dhd17_hwa_rxpost_log(void *dhd_pub)
{
}

void dhd17_rxcpl_diag_dump(void *dhd_pub, int slot)
{
}

void bgw_dhd_rxpost_kick(struct dhd_pub *dhd)
{
}

int bgw_dhd_hwa_rx_en(struct dhd_pub *dhdp)
{
	return 0;
}

/*
 * BcmMemReserveGetByName() in this 4.1.45 BSP has the 3-argument form
 * (name, void **addr, unsigned int *size) and there is no <bcm_rsvmem.h>;
 * the 4-arg adapter the runner wants is only used when the runner actually
 * programmes its reserved-memory window, which the passive build skips.
 */
int dhd17_bcm_mem_reserve_get_by_name(char *name, void **virt_addr,
                                      phys_addr_t *phys_addr,
                                      unsigned int *size)
{
	return -1;
}

/*
 * A-54c: the runner stats path (src/dhd_sys/dhd_linux.c, dhd_runner_get_stats)
 * returns net_dev_collect_stats64(net, stats) unless BCM_COUNTER_EXTSTATS is
 * defined.  That helper is a BCM kernel patch (lives next to bcm_enet); this
 * 4.1.45 tree neither defines nor exports it - the board's /proc/kallsyms has
 * no such symbol either.  dev_get_stats() is the upstream equivalent and is
 * EXPORT_SYMBOL'd by this kernel, so provide the missing name as a thin
 * wrapper.  Only referenced from the runner build.
 */
struct rtnl_link_stats64 *
net_dev_collect_stats64(struct net_device *net, struct rtnl_link_stats64 *stats)
{
	if ((net == NULL) || (stats == NULL)) {
		return stats;
	}

	/*
	 * A-54d: NEVER call dev_get_stats() from here.  This function is the
	 * fallback tail of _dhd_stats_runner_update(), which itself is reached
	 * from dhd_get_stats() (netdev_ops->ndo_get_stats64).  dev_get_stats()
	 * dispatches back into ndo_get_stats64 => dhd_get_stats => here, i.e.
	 * unbounded recursion that panics the box as soon as netlink fills
	 * rtnl_ifinfo (a54c on board: soft lockup, then dhdpci_bus_read_frames
	 * starvation).  netdev_stats_to_stats64() is a plain copy with no
	 * callbacks and matches what the non-runner (a53) path returns.
	 */
	netdev_stats_to_stats64(stats, &net->stats);

	return stats;
}
