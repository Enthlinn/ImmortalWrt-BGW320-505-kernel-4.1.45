/*
 * dhd17_port_force_inc.h - force-included (-include) into every translation
 * unit of this out-of-tree dhd build.
 *
 * Purpose: declare the handful of vendor-BSP entry points that HND 17.10.188
 * (a 675x / 4.19 tree) expects from <linux/gbpm.h> but that the 4.1.45 kernel
 * in work/sdk-build-41 does not have.  Keeping the declarations here (instead
 * of editing upstream sources) keeps src/ byte-identical to the impl87 drop.
 *
 * Only plain C types are used on purpose: this header is parsed before any
 * other include, so it must not depend on typedefs.h / osl.h / linux/types.h.
 *
 * Consumers:
 *   src/dhd_sys/dhd_linux.c:6973   fkb->recycle_hook = gbpm_recycle_pNBuff;
 *   src/dhd_sys/dhd_msgbuf.c:4504  fkb->recycle_hook = gbpm_recycle_pNBuff;
 * both inside `#if defined(BCM_NBUFF_PKT_BPM)`, which is switched on by the
 * kernel's CONFIG_BCM_BPM_MODULE.  The 4.19 BSP defines it as a static inline
 * wrapping gbpm_g.recycle_pNBuff(); the implementation lives in
 * src/compat/dhd17_port_compat.c and maps it onto the 4.1 gbpm_free_buf().
 */
#ifndef DHD17_PORT_FORCE_INC_H
#define DHD17_PORT_FORCE_INC_H

/*
 * A-56: in the passive runner build dhd_msgbuf_watchdog() can be entered while
 * dhd->prot is still NULL (watchdog thread starts before the protocol context is
 * fully attached), which panics on the first prot-> read (translation fault at
 * +0x18).  Leave the thread running but skip the body; print once per call at
 * KERN_DEBUG so the condition is still diagnosable.  Expands to nothing in every
 * other build, so a53 stays byte-identical.
 */
#if defined(BCM_DHD_RUNNER) && defined(BGW_RNR_PASSIVE)
#define BGW_RNR_PROT_GUARD(_p)	do { if (!(_p)) return; } while (0)
#else
#define BGW_RNR_PROT_GUARD(_p)
#endif

/*
 * A-54j: in the passive runner build GCC inlines dhd_prot_rxbuf_post() into
 * dhd_prot_init() (+432 bytes vs a53), which changes the first RXPOST shape and
 * leaves the dongle's ioctl completion without a landing buffer.  Keep it out of
 * line for that build only; empty elsewhere so the RUNNER=0 rebuild stays
 * byte-identical to a53.
 */
#if defined(BCM_DHD_RUNNER) && defined(BGW_RNR_PASSIVE)
#define BGW_RNR_NOINLINE	__attribute__((__noinline__))
#else
#define BGW_RNR_NOINLINE
#endif


/* RecycleFuncP: void (*)(void *nbuff_p, unsigned long context, uint32_t flags) */
void gbpm_recycle_pNBuff(void *pNBuff, unsigned long context,
                         unsigned int recycle_action);

/* board-provided MAC/boardtype helpers (module wide) */
#ifdef DHD17_PORT_BOARD_MAC
#include <dhd17_port_boardmac.h>
#endif

/* AP bandwidth override helpers (dhd_ap_chanspec), see SS7.10. */
#ifdef DHD17_PORT_APBW
#include <dhd17_port_apbw.h>
#endif

/* country downlink helpers (bgw_country), see dhd17_port_bgwc.h. */
#ifdef DHD17_PORT_BGWC
#include <dhd17_port_bgwc.h>
#endif

/* 4.19 blog API sliver, only for BLOG builds (no-op otherwise). */
#ifdef BCM_BLOG
#include <blog419.h>
#endif

/* ---- A-54: runner-port shims (inert unless -DBCM_DHD_RUNNER) ---- */
#ifdef BCM_DHD_RUNNER

/*
 * 4.19 BSP:   int BcmMemReserveGetByName(char *name, void **virt_addr,
 *                                       phys_addr_t *phys_addr, unsigned int *size)
 * 4.1.45 BSP: int BcmMemReserveGetByName(char *name, void **addr,
 *                                       unsigned int *size)
 *           (addr = phys_to_virt(phys), i.e. a linear-map address, so the
 *            physical base the runner needs is virt_to_phys(addr)).
 * dhd_runner.c needs all three outputs -> adapter below.  The plain 3-arg
 * function is declared here as well because 4.1.45 has no <bcm_rsvmem.h>.
 */
extern int BcmMemReserveGetByName(char *name, void **addr, unsigned int *size);
extern int dhd17_bcm_mem_reserve_get_by_name(char *name, void **virt_addr,
                                             phys_addr_t *phys_addr,
                                             unsigned int *size);
#define BcmMemReserveGetByName4(n, v, p, s) \
	dhd17_bcm_mem_reserve_get_by_name((n), (v), (p), (s))

/* 4.19-only helper: collect per-netdev statistics into an rtnl_link_stats64.
 * Absent from 4.1.45; dhd_get_stats() only checks the return value (it copies
 * ifp->stats into *stats right afterwards), see dhd17_port_compat.c. */
struct rtnl_link_stats64;
struct net_device;
/* non-static in src/dhd_sys/dhd_linux.c:18699 (returns DHD_DEV_IFIDX(dev)); the
 * 4.1 multicast hook needs it to turn the net_device* handed over by wfd.ko
 * (xrdp_wfd_inline.h:219) into an ifidx, exactly like the SDK 4.1 glue
 * (wl/shared/impl1/dhd_wfd.c:246). */
extern int dhd_dev_get_ifidx(struct net_device *dev);
extern struct rtnl_link_stats64 *net_dev_collect_stats64(struct net_device *net,
	struct rtnl_link_stats64 *stats);

/* The 4.1.45 RDD macro takes one argument (virt_to_phys of the reserved-memory
 * linear-map address); impl87 calls the 4.19 3-argument form
 * (virt_base, phys_base, addr).  Both compute the same physical address on this
 * platform because BcmMemReserveGetByName() hands back phys_to_virt(). */
#define DHD17_RNR_RSV_VIRT_TO_PHYS(_virt_base, _phys_base, _addr) \
	RDD_RSV_VIRT_TO_PHYS(_addr)

/* rdpa_dhd_init_cfg_t fields that only exist in the 4.19 header.  Setting them
 * is a no-op for the running 4.1 rdpa.ko (see work/dhd-runner-port-report.md
 * "init_cfg 布局"): tx_post_mgmt_arr_entry_count would land in the 4-byte hole
 * at offset 0x5c, and everything from 0x78 on is past the end of the 120-byte
 * 4.1 structure, i.e. it is truncated away by bdmf before rdpa sees it. */
#define DHD17_RNR_HAVE_TXPOST_MGMT_CNT	0	/* 4.19 field @0x5c */
/* B7b: our rdpa ABI now carries the 4.1.51 second wakeup register at 0x78
 * (rdpa_dhd_helper_basic.h: dongle_wakeup_register_2 +
 * RDPA_DHD_HELPER_FEATURE_HWA_WAKEUP_SUPPORT).  That enables the 4.19 code path
 * in dhd_runner.c which fills *_2 and sets rnr_en_feat.hwawkup=1. */
/* v18 (B8): pair with the B7d-era rdpa (ABI 120, no register_2). */
#define DHD17_RNR_HAVE_WAKEUP_REG2	1
/* NB: do NOT define RNR_DHD_HLPR_HWA_WAKEUP.  That 4.19 block also sets
 * dongle_wakeup_register_virt/_2_virt/dongle_wakeup_hwa, which our 4.1 ABI does
 * not have; the *_2 fill is done with a small DHD17_RNR_HAVE_WAKEUP_REG2 block
 * in dhd_runner.c instead. */
#define DHD17_RNR_HAVE_HBQD_MODE	0	/* 4.19 field @0x90 */

/* rdpa_dhd_cpu_data_t.set_exception_tc_to_rxq: 4.19-only trailing boolean.
 * The 4.1 cpu_data write handler does not touch tc_to_rxq at all, and impl87
 * programs tc_to_rxq explicitly with rdpa_cpu_tc_to_rxq_set() beforehand, so
 * both values of the flag are already satisfied by the 4.1 handler. */
#define DHD17_RNR_HAVE_EXCEPTION_TC_TO_RXQ	0

/* A-16i: the vendor 4.1.51 rdpa *does* carry the "rx_post_reinit" attribute
 * (id 17, W:bool).  The A-16x overlay SDK now ships the 4.1.51
 * rdpa_dhd_helper.h/rdpa_ag_dhd_helper.h pair, so use the real attribute
 * instead of emulating it with rx_post_uninit + rx_post_init. */
#define DHD17_RNR_HAVE_RX_POST_REINIT	1

/* --------------------------------------------------------------------------
 * v2: perim-lock swap around bdmf_new_and_set() in dhd_runner_init().
 *
 * HND 17.10 defines DHD_RNR_INIT_PERIM_UNLOCK(dhdp) = DHD_UNLOCK(dhdp) for
 * BCA_HNDROUTER builds (src/glue/dhd_runner.c) because on a HND router the
 * caller of the H2R_INIT_NOTIF is supposed to already hold the dhd perim lock.
 * In this port the caller is dhd_prot_init() -> dhd_bus_start(), and neither
 * takes the perim lock, so DHD_UNLOCK() would call
 * dhd_perim_unlock() -> spin_unlock_bh(&perim_lock) on a lock this CPU does
 * not hold:
 *   __raw_spin_unlock_bh() = do_raw_spin_unlock() +
 *                            __local_bh_enable_ip(ip, SOFTIRQ_LOCK_OFFSET)
 * which subtracts SOFTIRQ_LOCK_OFFSET-1 from preempt_count (0xfffffe01) and
 * therefore sets the HARDIRQ bits.  The very next bdmf call then trips
 * bdmf_fastlock_lock(): BUG_ON(in_irq()) at
 * work/sdk-build-41/rdp/drivers/bdmf/framework/bdmf_object.c:212,
 * i.e. the "insmod panic" seen on the board (dhd_runner_notify+0xbf0 ->
 * bdmf_new_and_set -> bdmf_get).
 *
 * The vendor 4.1.51 dhd (17.10.77) does not have the unlock before
 * bdmf_new_and_set in its dhd_runner path, i.e. its macro is a no-op.  Match
 * that: keep the code, make the swap a no-op (0).  Set to 1 only if the
 * notifier is ever called with the perim lock held.
 * ------------------------------------------------------------------------ */
#ifndef DHD17_RNR_PERIM_SWAP
#define DHD17_RNR_PERIM_SWAP	0
#endif

/* --------------------------------------------------------------------------
 * v2: msgring format advertisement for TxPost.
 *
 * The dongle advertises H2D TxPost type 2 (MSGBUF_WI_CWI64, 32B item) on every
 * boot of this board (production log: "Protocol: H2D TxPost : format 1
 * [type 2 size 32 ...]").  17.10 only advertises CWI64 to the runner when
 * RDPA_DHD_HELPER_MIXED_CWI64_CWI32_MSGFORMAT_SUPPORT is visible, and the
 * 4.1.45 rdpa header does not define it while the 4.19 one does.  Without it
 * dhd_runner advertises TxP 0x1 (legacy only), the negotiated type 2 is
 * rejected, and the TX offload is force disabled:
 *   "dor0: TxP ring format type [2] not supported by Runner"
 *   "Force disabling Runner Offload for TX"
 * The vendor 4.1.51 dhd advertises TxP 0x5 / RxP,TxC,RxC 0x3 on this board,
 * which is exactly what this define produces.  The resulting
 * dhd_init_cfg.flow_ring_format is 1 (CWI32 runner PD), which the 4.1 rdpa
 * implements (rdp/firmware/dhd_offload/xrdp/rdd_dhd_helper.c FR_FORMAT_WI_CWI32).
 * ------------------------------------------------------------------------ */
#ifndef DHD17_RNR_ADVERTISE_CWI64
#define DHD17_RNR_ADVERTISE_CWI64	1
#endif
#if DHD17_RNR_ADVERTISE_CWI64 && !defined(RDPA_DHD_HELPER_MIXED_CWI64_CWI32_MSGFORMAT_SUPPORT)
#define RDPA_DHD_HELPER_MIXED_CWI64_CWI32_MSGFORMAT_SUPPORT	1
#endif


/* --------------------------------------------------------------------------
 * v3: runner txpost memory for this board.
 *
 * Each radio has a 14 MiB CFE reservation (boardparams bp_ucDHDMemReserveN =
 * 0x00e00000) but the upstream 17.10.188 flowring profile 3 asks for 18.25 MiB
 * of txpost descriptors (128 ucast rings/AC + 16 bcmc rings, 32 B CWI64 items),
 * and dhd_runner_flowmgr_init() aborts the whole attach when full offload does
 * not fit.  With this knob the built-in profile uses {512,1024,512,512,512}
 * items = 10.25 MiB, the same descriptor counts the vendor 4.1.51 dhd ran on
 * this board, so a plain insmod fits without any nvram key.
 * nvram dhd<N>_rnr_flowring_profile still overrides it per radio.
 * Set to 0 to get the upstream defaults back (needs >=19 MiB per radio).
 * ------------------------------------------------------------------------ */
#ifndef DHD17_RNR_TXPOST_ITEM_LIMIT
#define DHD17_RNR_TXPOST_ITEM_LIMIT	1
#endif

/* --------------------------------------------------------------------------
 * v4 (a): pktid -> packet validation guard.
 *
 * This build has no pktid map: dhd_msgbuf.c:1835 undefines DHD_PCIE_PKTID for
 * BCM_ROUTER_DHD && !CONFIG_ARM_LPAE (both true here), so a pktid *is* the low
 * 32 bits of the FKB virtual address (dhd_msgbuf.c:2803-2807) and
 * dhd_pktid_to_native() rebuilds the pointer as `DHD_PKTPTR32(pktid) |
 * pktidmaphigh`.  A zero pktid therefore rebuilds to the base of the linear
 * map, and any other bogus value that lands in mapped memory is accepted as a
 * "packet".
 *
 * The v3 board crash was exactly this on the RxPost reclaim path:
 *   dhd_pkt_unlink+0x14  (str x3,[x2], x2 = 0)
 *   <- dhd_prot_rxpost_reclaim_pkt.isra.12+0x70
 *   <- dhd_prot_process_hwa_event+0x404  (WLC_E_HWA_RX_STOP)
 *   x1(pkt) = ffffffc019100100, tag node next_p = prev_p = 0
 * i.e. a mapped FKB address whose embedded dll node was not linked into any
 * DHD_PKT_LIST, so dll_delete() (src/include/bcmutils.h:1242) wrote through a
 * NULL prev_p.
 *
 * bgw_dhd_pktid_guard: 1 (default) refuses to unlink a packet that is not on a
 * list, and refuses pktid 0; 0 restores the upstream behaviour; 2 additionally
 * checks that the two neighbouring nodes point back at the packet (diagnostic,
 * two extra memory reads).
 * ------------------------------------------------------------------------ */
extern int bgw_dhd_pktid_guard;
extern unsigned long dhd17_pktid_guard_skip(const char *reason, uint32 pktid,
                                            void *pkt, uint32 pkttype);
extern unsigned long dhd17_pktid_guard_count(void);

/* --------------------------------------------------------------------------
 * v4 (b): create the per-radio rdpa CPU object when WFD has not.
 *
 * dhd_runner_cfg_cpu_queue() (XRDP) needs the rdpa_cpu object whose index is
 * rdpa_cpu_wlan0 + radio, because that object owns the 128-entry exception
 * queue the runner redirects to the host and the D2H TxCpln ring that keeps
 * offloaded TX packets freeing.  On this SDK those objects are created by WFD
 * (bcmdrivers/opensource/include/bcm963xx/xrdp_wfd_inline.h:456-471,
 * wfd_rdpa_init(), called from wfd_bind()), and WFD is not part of this stack:
 * our wl never binds WFD, so nothing ever creates them and the runner init
 * fails with "rdpa_cpu_get(4, ...) returned -5" (v3 board log), after which the
 * port downgrades to classic flowrings *while the dongle runs with a runner
 * configuration* - that half state is what the v3 crash came from.
 *
 * bgw_dhd_runner_mkcpu: 1 (default) creates the object the way wfd_rdpa_init()
 * does (index, num_queues = 2 WFD queues + 1 DHD exception queue, interrupt
 * connect) when rdpa_cpu_get() reports BCME_NOTFOUND; 0 keeps the old
 * fail-and-downgrade behaviour.
 * ------------------------------------------------------------------------ */
extern int bgw_dhd_runner_mkcpu;

/* --------------------------------------------------------------------------
 * v5: create/bind the rdpa port object for the radio as well.
 *
 * wfd_rdpa_init() does two things after the cpu object that v4 skipped
 * (bcmdrivers/opensource/include/bcm963xx/xrdp_wfd_inline.h:456-505):
 *
 *   rdpa_port_index_set(attrs, rdpa_if_wlan0 + radio);
 *   rdpa_port_cpu_obj_set(attrs, cpu_obj);
 *   bdmf_new_and_set(rdpa_port_drv(), NULL, attrs, &port_obj);
 *   rdpa_port_cfg_get(port_obj, &cfg); cfg.ls_fc_enable = 1;
 *   rdpa_port_cfg_set(port_obj, &cfg);
 *
 * Without the port object the rdpa-side metadata of every packet that the
 * runner hands to the host cpu queue has no port, which is what the v4 board
 * log shows ("Unknown HW port type 0", 19x vs 3x on production, plus
 * "br_fp_add_or_modify_mac_tbl_entry ... invalid entry src dev wl0"); the
 * poisoned bridge fast-path entry then breaks all bridged traffic, including
 * ethernet.
 *
 * bgw_dhd_runner_mkport: 0 = do not create the port (v4 behaviour)
 *                        1 = create it bound to the cpu object (default,
 *                            same as wfd_rdpa_init())
 *                        2 = create it WITHOUT the cpu object binding (fallback
 *                            if binding makes WLAN RX land on cpu queues that
 *                            only WFD would drain)
 * ------------------------------------------------------------------------ */
extern int bgw_dhd_runner_mkport;

/* v6: port fastpath (rdpa_port_cfg.ls_fc_enable) is a separate knob.  The
 * vendor turns it on in wfd_rdpa_init() because WFD/pktrunner program the
 * runner flow table for every WLAN client; our build installs no flows at all
 * (see the v6 report section), so enabling it can only create a fastpath that
 * has nothing to hit.  Default 0 = leave the port's flow cache alone.
 */
extern int bgw_dhd_runner_lsfc;

/* v6: reverse probes.  After runner init a delayed work prints a compact
 * counter line every bgw_runner_probe_period seconds, bgw_runner_probe_count
 * times, so a board session without ssh can still tell "TX does not leave"
 * from "RX never comes back".
 */
extern int bgw_dhd_runner_probe;
extern int bgw_runner_probe_period;
extern int bgw_runner_probe_count;
extern void bgw_runner_probe_start(void);
extern void bgw_runner_probe_stop(void);
extern void dhd17_runner_probe_dump(void);

/* --------------------------------------------------------------------------
 * v8: BCM_BLOG + BCM_WFD glue
 *
 * (a) wmf_emf_pointers.  dhd_wmf_linux.c's WLEMF_CMD_STA_OFFLOAD_CHECK case
 *     uses it, and in the SDK drop the only definition lives in
 *     src/emf_include/emf/emf/emfc_export.h:344-347 *inside #ifdef DSLCPE*
 *     (this board is a BCA router, so DSLCPE is off and the type is missing).
 *     The layout is a two-pointer bag and the code only ever reads ->p1
 *     (the FKB) and ->p2 (the "is this STA hw accelerated" byte array), so
 *     spelling it out here is the same contract, not a guess.
 *
 * (b) BlogRnr_t.llcsnap_flag does not exist in the 4.1.45 blog.h
 *     (kernel/linux-4.1/include/linux/blog.h:1820-1843 has reserved1:9 there;
 *     4.19 added the bit).  Nothing in this SDK reads it: grep for
 *     llcsnap_flag under sdk-build-41/rdp and bcmdrivers/opensource returns
 *     nothing, and the runner PD's LLC/SNAP decision comes from
 *     rdpa_dhd_init_cfg_t.add_llcsnap_header (set by dhd_runner.c), so the
 *     field is informational only here.
 * ------------------------------------------------------------------------ */
#if defined(BCM_NBUFF_WLMCAST) && !defined(DSLCPE)
typedef struct {
	void *p1;
	void *p2;
} wmf_emf_pointers;
#endif

#define DHD17_BLOG_RNR_LLCSNAP	0

/* BlogRnr_t.flow_prio / blog_t.iq_prio / flow_prio_{normal,exclusive,high} /
 * BLOG_IQ_PRIO_HIGH are 4.19 blog concepts: the 4.19 flow cache tags a runner
 * flow with a priority class so the IQ can treat high priority flows
 * specially.  The 4.1.45 blog has only BlogRnr_t.priority:3 (written from the
 * 802.1D user priority); the vendor's own 4.1 runner glue
 * (sdk-build-41/.../wl/shared/impl1/dhd_wfd.c:104-123) likewise writes only
 * is_tx_hw_acc_en/is_wfd/flowring_idx/ssid/priority/radio_idx and stops there.
 * So DHD17_BLOG_RNR_FLOWPRIO stays 0 and the block is compiled out. */
#define DHD17_BLOG_RNR_FLOWPRIO	0

/* --------------------------------------------------------------------------
 * v8: WFD ABI (4.1 wfd.ko) vs the 4.19 calls in the 17.10 glue.
 *
 * Our wfd.ko is the SDK's impl1 build and exports the 4.1 signature
 *   int wfd_bind(struct net_device *, enumWFD_WlFwdHookType, bool chain,
 *                HOOK4PARM fwd, HOOK32 complete, HOOK3PARM mcast, int radio);
 * (bcmdrivers/opensource/include/bcm963xx/wfd_dev.h:41-47) while 17.10's
 * dhd_wfd.c calls the 4.19 one that carries a pktlist_context as the 2nd
 * argument.  bgw_wfd_bind41() drops that argument and forwards the rest.
 *
 * WFD_NOT_SUPPORTED does not exist in the 4.1 header; in 4.19 it is the
 * "radio not supported" return value (negative).  Treat any negative return
 * as "not supported" - dhd_wfd_bind() already handles < 0 the same way.
 *
 * v9: wfd_dev_by_id_get(uint32_t radio_id, uint32_t if_id) now IS exported by
 * our wfd.ko (Module.symvers: wfd_dev_by_id_get ../../bcmdrivers/opensource/
 * net/wfd/bcm96858/wfd EXPORT_SYMBOL, wfd_dev.h:52), so the reference is a
 * normal strong undefined symbol again - no weak fallback, and BGW_WFD_DEV_PRESENT()
 * is unconditionally true (dhd has no "wfd loaded but no dev" state any more:
 * dhd_wfd_bind() already fails the radio when wfd_bind() returns < 0).
 * ------------------------------------------------------------------------ */
#ifndef WFD_NOT_SUPPORTED
#define WFD_NOT_SUPPORTED	(-1)
#endif

/* The bgw_wfd_bind41() prototype needs enumWFD_WlFwdHookType/HOOK* which only
 * exist after <wfd_dev.h>; it is declared in src/compat/dhd17_wfd41.h, which
 * dhd_wfd.c includes after its own headers. */
extern struct net_device *wfd_dev_by_id_get(uint32_t radio_id, uint32_t if_id);
#define BGW_WFD_DEV_PRESENT(_radio, _ifidx)	1

/* --------------------------------------------------------------------------
 * v10: RX chain diagnostics + iDMA wakeup register knob.
 *
 * Board evidence (v9): the dongle is configured for runner RX offload
 * (rxoffl=1, "Rx Offload - Enabled"), the host keeps telling the runner to
 * process D2H RxCompl (h2r_rxcpl grows 1..3), but the runner never reports one
 * back (r2h_rxcpl == 0) and wlX rx_pkt stays 0.  These counters split the chain
 * into its legs so one board run says which leg is dead:
 *   RINGWC        - dhd_prot_ring_write_complete() calls (all H2D rings)
 *   RXPOST_CALL   - dhd_prot_rxbuf_post() calls (host posts RX buffers)
 *   RXPOST_ITEMS  - buffers handed to dhd_prot_ring_write_complete() by rxpost
 *   RXPOST_DB     - doorbells rung for the RxPost ring
 *   RXPOST_DBVAL  - last RxPost doorbell value (DMA type <<4 | index)
 *   DPC           - dhd_bus_dpc() entries (host interrupt/cpu-queue servicing)
 *   CPUQ_RX       - runner cpu-queue RX-packet messages processed
 *   IDX_WR / IDX_WRVAL - H2R_IDX_BUF_WR_REQUEST for the RxPost ring (the
 *                        index the runner polls) and its last value
 * ------------------------------------------------------------------------ */
enum bgw_rx_diag_idx {
	BGW_RX_DIAG_RINGWC = 0,
	BGW_RX_DIAG_RXPOST_CALL,
	BGW_RX_DIAG_RXPOST_ITEMS,
	BGW_RX_DIAG_RXPOST_DB,
	BGW_RX_DIAG_RXPOST_DBVAL,
	BGW_RX_DIAG_DPC,
	BGW_RX_DIAG_CPUQ_RX,
	BGW_RX_DIAG_IDX_WR,
	BGW_RX_DIAG_IDX_WRVAL,
	BGW_RX_DIAG_MAX
};

extern unsigned long bgw_dhd_rx_diag[BGW_RX_DIAG_MAX];
extern int bgw_dhd_idma_wakeup;
extern int bgw_dhd_runner_rxoffl;
extern int bgw_dhd_rnr_rxpost_idx;
extern int bgw_dhd_rnr_rxpost_force;
extern int bgw_dhd_hwa_rxpost;

/* v11: print the RxPost ring / index-array / doorbell-address facts from inside
 * dhd_msgbuf.c (dhd_prot_t and msgbuf_ring_t are private to that file). */
extern void dhd17_rxpost_diag_dump(void *dhd_pub);
extern void dhd17_hwa_rxpost_log(void *dhd_pub);

/* --------------------------------------------------------------------------
 * v13: pure diagnostics for the "runner consumed but host never got it" gap
 * (work/dhd-rx-enable-gap.md section 8).  All of these are read-only state
 * plus counters; nothing here changes a data path.
 * ------------------------------------------------------------------------ */
enum bgw_rnr_hwa_ev {
	BGW_RNR_HWA_RX_STOP = 0,
	BGW_RNR_HWA_RX_STOP_REFILL,
	BGW_RNR_HWA_RX_POST,
	BGW_RNR_HWA_RX_REINIT,
	BGW_RNR_HWA_DHD_DUMP,
	BGW_RNR_HWA_MAX
};

extern unsigned long bgw_rnr_txpost_calls;
extern unsigned long bgw_rnr_policy_hw;
extern unsigned long bgw_rnr_policy_sw;
extern int bgw_rnr_policy_last;		/* -1 = never called, 0 = SW, 1 = HW */
extern unsigned long bgw_rnr_hwa[BGW_RNR_HWA_MAX];

/* v13: dump the first 4 items of d2hring_rx_cpln (raw hex) plus the ring's
 * rd/wr and the DMA index array values.  slot only labels the snapshot. */
extern void dhd17_rxcpl_diag_dump(void *dhd_pub, int slot);

static inline void bgw_dhd_rx_diag_inc(int idx)
{
	if ((idx >= 0) && (idx < BGW_RX_DIAG_MAX))
		bgw_dhd_rx_diag[idx]++;
}

static inline void bgw_dhd_rx_diag_set(int idx, unsigned long val)
{
	if ((idx >= 0) && (idx < BGW_RX_DIAG_MAX))
		bgw_dhd_rx_diag[idx] = val;
}

/* --------------------------------------------------------------------------
 * v5: WLAN netdev_path hw_port numbering.
 *
 * rdpa_mw_root_dev2rdpa_if() (bcmdrivers/opensource/char/rdpa_mw/impl1/
 * rdpa_mw_blog_parse.c:42-75) turns a netdev into an rdpa_if through
 * netdev_path_get_hw_port_type()/netdev_path_get_hw_port(); for BLOG_WLANPHY
 * on XRDP it returns rdpa_if_wlan0 + WLAN_RADIO_GET(hw_port), and for anything
 * else it prints "Unknown HW port type %u" and returns rdpa_if_none.
 *
 * Both rdpa_types.h:717 and the enet/wl shared headers define
 * WL_NUM_OF_SSID_PER_UNIT as 8, so the vendor numbering is
 *   hw_port = subunit + unit * 8     (WLAN_NETDEVPATH_HWPORT())
 *   radio   = hw_port / 8            (WLAN_RADIO_GET())
 * Our dhd has to use the very same numbering or WLAN_RADIO_GET() maps radios
 * 1/2 back to wlan0 (the !BCM_WFD default of hwport = 0 does exactly that).
 * ------------------------------------------------------------------------ */
#ifndef WL_NUM_OF_SSID_PER_UNIT
#define WL_NUM_OF_SSID_PER_UNIT 8
#endif

/* A-16j: force one host-side RxPost fill after the runner acked
 * H2R_RXPOST_NOTIF (defined in src/dhd_sys/dhd_msgbuf.c). */
struct dhd_pub;
extern void bgw_dhd_rxpost_kick(struct dhd_pub *dhd);
/* A-16k: explicit "hwa_rx_en" send (defined in src/dhd_sys/dhd_linux.c). */
extern int bgw_dhd_hwa_rx_en(struct dhd_pub *dhdp);

#endif /* BCM_DHD_RUNNER */

#endif /* DHD17_PORT_FORCE_INC_H */

/* A-63: explicit one-shot init of dhd->rnr_offl for the passive build.  The
 * runner attach path is the only place that ever cleared this word, so in the
 * passive build it stayed whatever the allocation happened to contain. */
#if defined(BCM_DHD_RUNNER) && defined(BGW_RNR_PASSIVE)
#define BGW_RNR_CLR_OFFL(_dhd)  DHD_RNR_CLR_OFFL(_dhd)
#else
#define BGW_RNR_CLR_OFFL(_dhd)  do { } while (0)
#endif
