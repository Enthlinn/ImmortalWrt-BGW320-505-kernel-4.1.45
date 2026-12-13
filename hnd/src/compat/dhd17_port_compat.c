/*
 * dhd17_port_compat.c - host-side stopgaps for the HND 17.10.188.6401 dhd
 *                       build against the vendor 4.1.45 arm64 kernel.
 *
 * Only two symbols are needed to link the driver; both belong to the SROM /
 * nvram-var machinery that HND 17.10.188 keeps inside
 * `#if !defined(BCMDONGLEHOST)` blocks of sys/src/shared/{siutils,bcmsrom}.c.
 * The 7.14 tree used by this SDK keeps the same code compiled for the host
 * dhd via `#if !defined(BCMDONGLEHOST) || defined(BCM_ROUTER_DHD)` guards;
 * HND 17.10.188 (a 675x/4.19 tree) dropped those clauses, so the host build
 * has to supply the symbols another way.  See work/hnd17-port-report.md.
 *
 * NOTE: these are deliberately minimal.  They are *not* a substitute for a
 * proper back-port of the host-router srom code if dhd has to read board
 * variables out of the router flash by itself.
 */

#include <typedefs.h>
#include <osl.h>
#include <dhd17_port_boardmac.h>
#include <bcmutils.h>
#include <bcmnvram.h>
#include <siutils.h>
#include <bcmpcie.h>
#include <linux/gbpm.h>
/* FkBuff_t / BCM_PKTBUF_SIZE / BCM_MAX_PKT_LEN for gbpm_recycle_pNBuff() */
#include <linux/nbuff.h>

/*
 * HND 17.10 host build has no per-devpath nvram support (si_devpathvar() and
 * si_pcie_devpathvar() are compiled out as well), so fall back to the plain
 * nvram lookup.  Callers already fall back to getvar() when this returns NULL,
 * so behaviour is identical on boards that carry no devpath-prefixed vars.
 */
char *
si_getdevpathvar(si_t *sih, const char *name)
{
	(void)sih;
	return getvar(NULL, name);
}

/*
 * Reads nvram variables out of the *host* flash to append to the var block
 * downloaded into the dongle.  On this platform the authoritative nvram store
 * is the router's nvram partition reached through bcmnvram/wlcsm, and all vars
 * dhd needs (boardrev/boardtype/wlunit/...) are already emitted by
 * _dhdpcie_get_nvram_params() through getvar(), so report "nothing to add".
 * Returning non-zero only makes the caller print
 * "fail to read nvram from flash" and continue.
 */
/*
 * Real implementation (was a stopgap returning BCME_UNSUPPORTED).
 *
 * Contract with the caller (src/dhd_sys/dhd_pcie.c _dhdpcie_get_nvram_params):
 * append NUL separated "key=value" entries at *base, advance *base past them,
 * return 0 on success.  The entries become part of the nvram the dongle gets
 * at firmware download, and the caller already passes "wlunit=<instance>", so
 * each dongle picks its own wl<wlunit>_hwaddr from what we append here.
 *
 * The values come from board data at runtime (see dhd17_port_boardmac.c);
 * nothing is a compile-time constant.  Only MAC/board identity variables are
 * forwarded, so RF calibration and the rest still come from the dongle's own
 * nvram and this cannot change radio behaviour.
 */
int
dbushost_initvars_flash(si_t *sih, osl_t *osh, char **base, uint len)
{
#if defined(DHD17_PORT_BOARD_MAC)
	int n;
#endif
	(void)sih;
	(void)osh;

	if (!base || !*base)
		return BCME_ERROR;

#if defined(DHD17_PORT_BOARD_MAC)
	n = dhd17_boardmac_append_params(*base, (int)len);
	if (n <= 0)
		return BCME_UNSUPPORTED;	/* no board data: old behaviour */

	*base += n;
	return 0;
#else
	(void)len;
	return BCME_UNSUPPORTED;		/* DHD_PORT_BOARD_MAC=0: old stub */
#endif
}

/*
 * Compile-time proof of the PCIe-IPC contract this driver writes:
 *   - PCIE_IPC_REVISION == 0x85  (BCA base 0x80 | version 5)
 *   - pcie_ipc_t is 128 B and the rev-5 portion ends at offset 56
 * If the dongle firmware disagrees, dhd aborts in dhdpcie_readshared().
 */
int dhd17_port_abi_asserts(void);
int
dhd17_port_abi_asserts(void)
{
	/* total 32 words = 128 B, matching what the 43684 dongle writes */
	BUILD_BUG_ON(sizeof(pcie_ipc_t) != 128);
	BUILD_BUG_ON(PCIE_IPC_SZ != 128);
	/* host-driver revision 0x85 = BCA base 0x80 | PCIE_IPC_VERSION 5.
	 * DHD17_USER_IPC_REV relaxes this on purpose for the TX generation-gap
	 * experiment (DHD_IPC_REV=<n> in Kbuild): the driver that actually works
	 * on this board advertises 0x81 (see hnd17-stageB-report.md SS7.8). */
#ifndef DHD17_USER_IPC_REV
	BUILD_BUG_ON(PCIE_IPC_REVISION != 0x85);
#endif
	/* rev-5 section is 20 words / 80 B (see struct comment) */
	BUILD_BUG_ON(OFFSETOF(pcie_ipc_t, post_rev5_extn) != 80);
	/*
	 * haddr64_t is 8 B / 8-byte aligned on arm64 while the dongle is 32-bit.
	 * It sits at byte 56, i.e. already 8-byte aligned, so the arm64 host
	 * layout is bit-identical to the dongle layout - no padding divergence.
	 */
	BUILD_BUG_ON(OFFSETOF(pcie_ipc_t, host_mem_haddr64) != 56);
	return 0;
}

/*
 * ---- 4.19 BPM API back-fill ------------------------------------------------
 * HND 17.10.188 is a 675x/4.19 drop, so its dhd assumes the newer <linux/gbpm.h>
 * that exposes the packet-buffer pool as `gbpm_t gbpm_g` with a per-op slot
 * table (alloc_buf_skb_attach, recycle_pNBuff, attach_skb, ...).  The 4.1.45
 * kernel in work/sdk-build-41 predates that: its gbpm keeps the hooks in
 * separate statics and exports only the *buffer* API (gbpm_alloc_buf /
 * gbpm_free_buf / gbpm_resv_rx_buf / ...).
 *
 * dhd only touches the old API plus this single recycle hook, so the hook is
 * mapped onto gbpm_free_buf(): both hand the pNBuff back to the BPM pool that
 * bcm_bpm.ko registered through gbpm_bind().  The 4.19 version additionally
 * consults gbpm_g.recycle_pNBuff (hw-buffer aware path); on 4.1 there is no
 * hw-buffer manager, so plain free is the correct semantic.
 *
 * Declared out-of-band by src/compat/dhd17_port_force_inc.h (force-include),
 * because it is referenced from inside upstream dhd_linux.c / dhd_msgbuf.c.
 *
 * RISK: no accounting/refill difference is expected on 4.1 (BPM has no
 * HW-buffer variant), but this is a behavioural substitution, not a port.
 */
void
gbpm_recycle_pNBuff(void *pNBuff, unsigned long context, unsigned int recycle_action)
{
	(void)context;
	(void)recycle_action;

	if (pNBuff == NULL)
		return;

	/*
	 * DHD17_PORT_FIX (bus argument type - the important one):
	 *
	 * This hook is reachable from TWO kernel call sites that do not pass the
	 * same object:
	 *
	 *   1. net/core/nbuff.c:559  (FKB being freed)
	 *        fkbM_p->recycle_hook(FKBUFF_2_PNBUFF(fkbM_p), ...)  -> fkb | 3
	 *   2. net/core/skbuff.c skb_free_head()  (xlated RX skb being freed)
	 *        (*skb->recycle_hook)(skb, skb->recycle_context, ...) -> struct sk_buff *
	 *
	 * and skb_xlate_dp() (net/core/skbuff.c, F2S(recycle_hook)) copies the
	 * *FKB's* hook into the skb, so site 2 really does arrive here for every
	 * RX packet that dhd delivered through netif_rx/netif_receive_skb.
	 *
	 * Freeing that struct sk_buff with gbpm_free_buf() pushes an
	 * skbuff_head_cache object into the BPM buffer pool: the same memory is
	 * then simultaneously a live sk_buff and an RX data buffer, which is how
	 * an FKB header ends up inside a struct sk_buff (skb->sk != NULL with
	 * destructor == NULL -> BUG_ON(skb->sk) in skb_orphan()).
	 *
	 * Discriminate by the low tag bits (nbuff_types.h): xlated skbs are
	 * untagged, FKBs are tagged with FKBUFF_PTR (3).  For the skb case the
	 * FKB is recovered through skb->head, which skb_xlate_dp() sets to
	 * (unsigned char *)(fkb + 1); it is only freed when the recovered header
	 * is still self-consistent, otherwise it is dropped (leak rather than
	 * corrupt the pool).
	 */
	if (((uintptr_t)pNBuff & (uintptr_t)0x3) != 0) {
		/*
		 * DHD17_PORT_FIX: tagged pNBuff (fkb | 3).  4.1's gbpm_free_buf()
		 * stores the pointer verbatim in its ring; passing the tag through
		 * makes the next gbpm_alloc_mult_buf() return base|3, which then
		 * shifts every FKB by 3 B (the "+3 byte displacement" seen in the
		 * corruption dumps).  Mask the tag off, as every in-kernel caller
		 * does via PDATA_TO_PFKBUFF().
		 */
		gbpm_free_buf((void *)((uintptr_t)pNBuff & ~(uintptr_t)0x3));
		return;
	}

	{
		struct sk_buff *skb = (struct sk_buff *)pNBuff;
		FkBuff_t *fkb = NULL;
		bool ok = FALSE;

		if (skb->head != NULL && (((uintptr_t)skb->head & 0x3f) == 0)) {
			fkb = (FkBuff_t *)(skb->head - sizeof(FkBuff_t));
			/* header must still describe this very buffer */
			ok = ((uint8 *)fkb->data > (uint8 *)fkb) &&
			     ((uint8 *)fkb->data < (uint8 *)fkb +
				BCM_PKTBUF_SIZE) &&
			     (fkb->len <= BCM_MAX_PKT_LEN);
		}
#if defined(DHD17_FKB_AUDIT)
		{
			static uint32 dhd17_fkb_audit_recycle;
			if (dhd17_fkb_audit_recycle < 8) {
				dhd17_fkb_audit_recycle++;
				printk(KERN_ERR
				 "dhd17_fkb_audit: RECYCLE-SKB#%u skb=%p head=%p "
				 "fkb=%p data=%p len=%u hook=%p ctx=%lu act=%u %s\n",
				 dhd17_fkb_audit_recycle, skb, skb->head, fkb,
				 fkb ? fkb->data : NULL, fkb ? fkb->len : 0,
				 skb->recycle_hook, skb->recycle_context,
				 (unsigned)recycle_action, ok ? "FREED" : "DROPPED");
			}
		}
#endif /* DHD17_FKB_AUDIT */
		if (ok)
			gbpm_free_buf((void *)fkb);
		return;
	}
}
