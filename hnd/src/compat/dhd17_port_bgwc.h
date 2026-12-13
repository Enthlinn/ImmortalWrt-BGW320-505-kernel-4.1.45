/*
 * dhd17_port_bgwc.h - country downlink for the 17.10 dhd port.
 *
 * The vendor hostapd is a 2.7 build with this stack:
 *
 *   hostapd (country_code=XX) -> nl80211 NL80211_CMD_REQ_SET_REG
 *     -> cfg80211 regulatory core
 *     -> (*wiphy->reg_notifier)()          <-- was compiled out:
 *                                           #ifdef CONFIG_CFG80211_INTERNAL_REGDB
 *     -> wldev_set_country() -> dongle iovar "country"
 *
 * This kernel is built with CONFIG_CFG80211_INTERNAL_REGDB unset and without
 * CRDA/regdb, so the core never applies a usable country to the wiphy (this is
 * also why "iw reg get"/LuCI shows 00).  The reg_notifier was therefore never
 * registered, and the dongle kept whatever country its firmware started with.
 *
 * This file owns the module parameter used to carry the uci country from
 * netifd (/lib/netifd/wireless.uc) into the driver:
 *
 *   bgw_country=wl0:CN,wl1:CN,wl2:CN     (per interface)
 *   bgw_country=CN                       (same for every interface)
 *   bgw_country=""                       (default: disabled, old behaviour)
 *
 * wl_cfg80211_start_ap() applies the value with wldev_set_country() before the
 * beacon is brought up (the dongle rejects a country change after the BSS is
 * up), and always logs the result:
 *
 *   bgw-country: wl0 code=US rc=0 readback=US/0
 */
#ifndef _DHD17_PORT_BGWC_H_
#define _DHD17_PORT_BGWC_H_

#include <typedefs.h>

/* output buffer size, matches WLC_CNTRY_BUF_SZ (4) without pulling wlioctl.h */
#define BGW_COUNTRY_BUF		4

/* 0 = found (code written to out), -1 = not configured for this interface */
extern int dhd17_bgw_country_lookup(const char *ifname, char *out);

/* raw module parameter (may be NULL/empty); for logging only */
extern const char *dhd17_bgw_country_param(void);

#endif /* _DHD17_PORT_BGWC_H_ */
