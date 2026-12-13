/*
 * bpm.h - compatibility shim for the newer (4.19) BPM header layout.
 *
 * impl87's src/include/linux_pkt.h and src/glue/nbuff_pkt.h include <bpm.h>
 * whenever CONFIG_BCM_BPM(_MODULE) is set (it is: CONFIG_BCM_BPM_MODULE=1 in
 * this kernel).  The 4.1.45 SDK has no bpm.h - its BPM interface is the plain
 * buffer API in <linux/gbpm.h> - so this file supplies the pieces the impl87
 * headers actually reference:
 *
 *   SKB_BPM_TAINTED(skb)  - used by dhd_xlate_to_skb() in src/glue/dhd_nbuff.c
 *                           (an fkb -> skb conversion result must be marked so
 *                           BPM never recycles it).  The kernel exports
 *                           skb_bpm_tainted() for exactly this.
 *   gbpm_alloc_buf_skb_attach(len)
 *                         - declared only.  Its callers (PKTPOOLGET in
 *                           src/glue/nbuff_pkt.h and dhd_nbuff_bpm_skb_get())
 *                           are all inside
 *                           #if defined(BCM_NBUFF_PKT_BPM_SKB) /
 *                           #ifdef CC_BPM_SKB_POOL_BUILD, neither of which is
 *                           enabled in this build: the 4.1 BPM has no SKB pool.
 *                           If that variant is ever enabled, a real allocator
 *                           has to be provided here (see the kernel's own
 *                           gbpm.c:gbpm_alloc_buf_skb_attach()).
 *
 * RISK: losing the BPM SKB pool means pool-type packets (PKTPOOLGET) fall back
 * to ordinary skb allocation; nothing in the current component set calls it.
 */
#ifndef _DHD17_PORT_BPM_H_
#define _DHD17_PORT_BPM_H_

#include <linux/skbuff.h>
#include <linux/gbpm.h>

#ifndef SKB_BPM_TAINTED
#define SKB_BPM_TAINTED(skb)	skb_bpm_tainted((struct sk_buff *)(skb))
#endif

/* Only meaningful with a BPM SKB pool (not present in the 4.1.45 kernel). */
void *gbpm_alloc_buf_skb_attach(unsigned int len);

#endif /* _DHD17_PORT_BPM_H_ */
