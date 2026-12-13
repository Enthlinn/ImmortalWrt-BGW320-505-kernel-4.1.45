/*
 * dhd17_port_apbw.h - AP bandwidth override for the 17.10 dhd port.
 *
 * The vendor hostapd on this board is a crippled 2.7 build: ieee80211n/ac/ax,
 * vht_oper_chwidth, he_oper_chwidth and ht_capab are all "unknown item", so it
 * starts the AP with NL80211_CMD_START_AP and no width attribute.  cfg80211 then
 * hands the driver a 20 MHz chandef and wl_cfg80211_start_ap() programs a
 * 20 MHz chanspec - even though the dongle advertises bw_cap 5g 0xf and has
 * 36/160, 100/160, 149/80 in chanspecs.
 *
 * Module parameter (empty by default = feature off):
 *
 *   dhd_ap_chanspec=wl0:0xe832,wl1:0xe872,wl2:0x1006
 *   dhd_ap_chanspec=0xe832              (same value for every AP interface)
 *
 * Keys are matched by netdev name first (wl0, wl1, ...), then by the unit
 * number taken from the name (wl1 == 1 == unit1), and a bare value applies to
 * all interfaces.  Only used when the AP is started without an explicit width
 * (cfg80211 width 20/20_NOHT), i.e. never overrides a working configuration.
 */
#ifndef _DHD17_PORT_APBW_H_
#define _DHD17_PORT_APBW_H_

#include <typedefs.h>

/* 0 = found (chspec written), -1 = not configured for this interface */
extern int dhd17_ap_bw_lookup(const char *ifname, unsigned int *chspec);
/* "20MHz"/"40MHz"/"80MHz"/"160MHz"/"?" for logging */
extern const char *dhd17_ap_bw_name(unsigned int chspec);
/* 1 when dhd_ap_chanspec is non-empty (so callers can skip the lookup) */
extern int dhd17_ap_bw_enabled(void);
/* 0 = off, 1 = drop Operation IEs, 2 = also Capabilities IEs */
extern int dhd17_ap_bw_strip_ie_level(void);
/* In-place IE filter, returns new length and *dropped */
extern int dhd17_ap_bw_ie_strip(u8 *ies, int len, int level, int *dropped);

#endif /* _DHD17_PORT_APBW_H_ */
