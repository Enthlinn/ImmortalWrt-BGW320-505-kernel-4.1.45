/*
 * dhd17_port_bgwc.c - country downlink for the 17.10 dhd port.
 *
 * See dhd17_port_bgwc.h for the whole chain.  This file only owns the module
 * parameter and the tiny "wlN:CC" parser; the actual dongle programming is
 * done from wl_cfg80211_start_ap()/wl_cfg80211_reg_notifier() in wl_cfg80211.c.
 */

#include <typedefs.h>
#include <bcmutils.h>
#include <linux/string.h>
#include <linux/module.h>

#include <dhd17_port_bgwc.h>

/*
 * "wl0:CN,wl1:CN,wl2:CN" or a bare "CN".
 * Empty (default) = feature off, the driver behaves exactly as before.
 * Written by /lib/netifd/wireless.uc before hostapd starts a radio.
 */
static char *bgw_country = NULL;
module_param(bgw_country, charp, 0644);
MODULE_PARM_DESC(bgw_country,
	"country code handed to the dongle before an AP starts, e.g. "
	"\"wl0:CN,wl1:CN,wl2:CN\" or a bare \"CN\" for all interfaces");

const char *
dhd17_bgw_country_param(void)
{
	return bgw_country;
}

/*
 * Parse bgw_country.  Entries are separated by ',' or ';' and are either
 * "ifname:CC" or a bare "CC".  Exact ifname wins; a bare code is the fallback.
 * Returns 0 when a code was written to out (out is 4 bytes, NUL padded).
 */
int
dhd17_bgw_country_lookup(const char *ifname, char *out)
{
	char *p;
	char bare[BGW_COUNTRY_BUF] = {0};
	int have_bare = 0;

	if (!bgw_country || !bgw_country[0] || !ifname || !out)
		return -1;

	p = bgw_country;
	while (*p) {
		char *e = p;
		char *colon = p;
		int klen, vlen;

		while (*e && *e != ',' && *e != ';')
			e++;
		while (colon < e && *colon != ':')
			colon++;

		if (colon < e) {
			klen = (int)(colon - p);
			vlen = (int)(e - colon - 1);
			if (vlen == 2 && klen > 0 &&
			    strlen(ifname) == (size_t)klen &&
			    !strncmp(p, ifname, (size_t)klen)) {
				out[0] = colon[1];
				out[1] = colon[2];
				out[2] = 0;
				out[3] = 0;
				return 0;
			}
		} else if (e - p == 2 && !have_bare) {
			bare[0] = p[0];
			bare[1] = p[1];
			bare[2] = 0;
			bare[3] = 0;
			have_bare = 1;
		}

		p = (*e) ? e + 1 : e;
	}

	if (have_bare) {
		out[0] = bare[0];
		out[1] = bare[1];
		out[2] = 0;
		out[3] = 0;
		return 0;
	}
	return -1;
}
