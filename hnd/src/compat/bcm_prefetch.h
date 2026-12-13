/*
 * bcm_prefetch.h - 1-argument bcm_prefetch() for the impl87 glue sources.
 *
 * The 4.1.45 kernel's <linux/prefetch.h> already provides
 *
 *     static inline void bcm_prefetch(const void *addr, const int cachelines)
 *
 * (two arguments; a no-op on CONFIG_BCM96858, only 94908/963138/963148 emit
 * real PLD/PRFM instructions).  Every call site in the impl87 tree uses the
 * newer 4.19 one-argument form:
 *
 *     src/glue/dhd_nbuff.c:1088,1098   bcm_prefetch(cached_databuf);
 *     src/glue/dhd_pktfwd.c:2398       bcm_prefetch(fkb);
 *     src/glue/wl_pktfwd.c:3243,3249.. bcm_prefetch(pkt);
 *
 * so the name has to be re-bound rather than re-declared (a second 1-arg
 * definition would collide with the kernel's 2-arg inline).  <linux/prefetch.h>
 * is pulled in first so its inline is parsed before the macro takes over, and
 * the real arm64 prefetch() (asm/prefetch.h: "prfm pldl1keep") does the work.
 *
 * The SDK's own bcm_prefetch.h (opensource/include/bcm963xx) has the same
 * 1-arg shape but also collides, so this file supersedes it on -I order.
 */
#ifndef _DHD17_PORT_BCM_PREFETCH_H_
#define _DHD17_PORT_BCM_PREFETCH_H_

#include <linux/prefetch.h>

static inline void dhd17_port_bcm_prefetch(const void *addr)
{
	prefetch(addr);
}

/* Re-bind the name for the remaining translation unit. */
#define bcm_prefetch(addr)	dhd17_port_bcm_prefetch(addr)
#define bcm_prefetch_ld(addr)	dhd17_port_bcm_prefetch(addr)
#define bcm_prefetch_st(addr)	dhd17_port_bcm_prefetch(addr)

#endif /* _DHD17_PORT_BCM_PREFETCH_H_ */
