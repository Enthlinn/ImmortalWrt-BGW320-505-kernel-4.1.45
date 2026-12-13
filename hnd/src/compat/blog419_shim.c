/*
 * blog419_shim.c - 4.19 blog entry points that the 4.1.45 kernel does not
 *                  provide, expressed with what the 4.1.45 blog really has.
 *
 * Only compiled for DHD_B_BLOG=1 (see src/compat/blog419.h for the contract
 * and the exact behaviour that is lost).
 */

#include <typedefs.h>
#include <osl.h>
#include <bcmutils.h>
#include <linux/blog.h>

#include <blog419.h>

/*
 * 4.19: parameterised, possibly asynchronous flush of a device / a metadata
 * key (dhd uses it per flowring id and per station MAC).  4.1's blog.ko has
 * neither the parameter block nor a FLUSH handler, so the only honest
 * implementation is "nothing to do": entries are dropped by the conntrack
 * timeouts.  Kept as a real function (not a macro) so a future kernel that
 * gains the 4.19 semantics only needs this file changed.
 */
void
blog_notify_async_wait(BlogNotify_t event, struct net_device *dev,
                       unsigned long param1, unsigned int param2)
{
	(void)event; (void)dev; (void)param1; (void)param2;
}

/* 4.1 has a real stats fetch: FETCH_NETIF_STATS, param1 = &BlogStats_t. */
int
blog_get_dev_running_stats_wlan(struct net_device *dev, BlogStats_t *stats)
{
	if (dev == NULL || stats == NULL)
		return BCME_BADARG;

	blog_notify(FETCH_NETIF_STATS, dev, (unsigned long)stats, BLOG_PARAM2_NO_CLEAR);
	return BCME_OK;
}

void
blog_clr_dev_stats(struct net_device *dev)
{
	BlogStats_t scratch;

	if (dev == NULL)
		return;

	memset(&scratch, 0, sizeof(scratch));
	blog_notify(FETCH_NETIF_STATS, dev, (unsigned long)&scratch, BLOG_PARAM2_DO_CLEAR);
}
