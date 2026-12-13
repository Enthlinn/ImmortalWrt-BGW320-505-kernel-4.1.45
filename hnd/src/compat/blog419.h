/*
 * blog419.h - the sliver of the 4.19 blog API that impl87's src/glue/dhd_blog.c
 *             uses but the 4.1.45 kernel header does not carry.
 *
 * Pulled in from src/compat/dhd17_port_force_inc.h (force-include) when
 * -DBCM_BLOG is set, i.e. only for DHD_B_BLOG=1 builds.
 *
 * What is real and what is emulated (see src/compat/blog419_shim.c):
 *
 *   BlogFlushParams_t / blog_notify_async_wait(FLUSH, ...)
 *      4.19 added a parameterised flow flush.  The 4.1 kernel's blog.ko has the
 *      FLUSH enum value but no handler for it (no `case FLUSH` in
 *      net/core/blog.c, and no flush_dev/flush_dstmac fields anywhere), so the
 *      struct below is a dhd-side-only carrier and the notify is a no-op.
 *      CONSEQUENCE: flow-cache entries are not flushed on flowring
 *      delete/disconnect; they age out via the conntrack timeouts instead.
 *
 *   blog_get_dev_running_stats_wlan() / blog_clr_dev_stats()
 *      Mapped onto the 4.1 BLOG_DECL(FETCH_NETIF_STATS) notification
 *      (param1 = &BlogStats_t, param2 = NO_CLEAR / DO_CLEAR) - real support.
 *
 *   PKTSETFCDONE() / PKTCLRFCDONE()
 *      4.19-only "flow cache done" hints on the packet tag; the 4.1 blog does
 *      not consume them, so they are no-ops here.
 */
#ifndef _DHD17_PORT_BLOG419_H_
#define _DHD17_PORT_BLOG419_H_

#ifdef BCM_BLOG

#include <linux/types.h>
#include <linux/netdevice.h>
#include <linux/blog.h>

#ifndef PKTSETFCDONE
#define PKTSETFCDONE(skb)	do { (void)(skb); } while (0)
#endif
#ifndef PKTCLRFCDONE
#define PKTCLRFCDONE(skb)	do { (void)(skb); } while (0)
#endif

/* 4.19 flush parameter block.  Field order/meaning copied from the call sites
 * in dhd_blog.c (dhd_blog_flush_flowring / dhd_handle_blog_disconnect_event);
 * it is never dereferenced by the 4.1 kernel. */
typedef struct blog_flush_params {
	uint32_t	flush_dev;
	uint32_t	flush_meta;
	uint32_t	flush_dstmac;
	uint32_t	flush_srcmac;
	uint32_t	devid;
	uint8_t		mac[6];
	uint8_t		pad[2];
	void		*metadata_p;
	void		*func_p;
} BlogFlushParams_t;

extern void blog_notify_async_wait(BlogNotify_t event, struct net_device *dev,
                                   unsigned long param1, unsigned int param2);
extern int blog_get_dev_running_stats_wlan(struct net_device *dev, BlogStats_t *stats);
extern void blog_clr_dev_stats(struct net_device *dev);

#endif /* BCM_BLOG */

#endif /* _DHD17_PORT_BLOG419_H_ */
