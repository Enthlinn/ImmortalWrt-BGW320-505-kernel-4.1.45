/*
 * dhd17_port_apbw.c - AP bandwidth override for the 17.10 dhd port.
 *
 * See dhd17_port_apbw.h for the background (crippled vendor hostapd starts the
 * AP with a 20 MHz chandef although the dongle has 36/160, 100/160, 149/80) and
 * dhd17_port_apbw_pure.h for the grammar.  This file only owns the module
 * parameters and the exported wrappers around the shared pure logic.
 */

#include <typedefs.h>
#include <bcmutils.h>
#include <linux/string.h>
#include <linux/module.h>

#include <dhd17_port_apbw_pure.h>
#include <dhd17_port_apbw.h>

/*
 * "wl0:0xe832,wl1:0xe872,wl2:0x1006" or a bare "0xe832".
 * Empty (default) = feature off, the driver behaves exactly as before.
 */
static char *dhd_ap_chanspec = NULL;
module_param(dhd_ap_chanspec, charp, 0644);
MODULE_PARM_DESC(dhd_ap_chanspec,
	"AP chanspec override when hostapd starts the AP without a width, e.g. "
	"\"wl0:0xe832,wl1:0xe872\" or a bare \"0xe832\" for all AP interfaces");

/*
 * Optional IE consistency guard, see dhd17_port_apbw_pure.h:
 * 0 = off (default), 1 = drop HT/VHT/HE Operation IEs, 2 = also Capabilities.
 */
static int dhd_ap_bw_strip_ie = 0;
module_param(dhd_ap_bw_strip_ie, int, 0644);
MODULE_PARM_DESC(dhd_ap_bw_strip_ie,
	"0=off, 1=drop HT/VHT/HE Operation IEs from hostapd when dhd_ap_chanspec overrides the width, 2=also their Capabilities");

int
dhd17_ap_bw_enabled(void)
{
	return (dhd_ap_chanspec && dhd_ap_chanspec[0]) ? 1 : 0;
}

int
dhd17_ap_bw_lookup(const char *ifname, unsigned int *chspec)
{
	if (!dhd17_ap_bw_enabled())
		return -1;
	return dhd17_apbw_match(dhd_ap_chanspec, ifname, chspec);
}

const char *
dhd17_ap_bw_name(unsigned int chspec)
{
	return dhd17_apbw_name(chspec);
}

int
dhd17_ap_bw_strip_ie_level(void)
{
	if (dhd_ap_bw_strip_ie < 0)
		return 0;
	if (dhd_ap_bw_strip_ie > 2)
		return 2;
	return dhd_ap_bw_strip_ie;
}

int
dhd17_ap_bw_ie_strip(u8 *ies, int len, int level, int *dropped)
{
	return dhd17_apbw_ie_strip(ies, len, level, dropped);
}
