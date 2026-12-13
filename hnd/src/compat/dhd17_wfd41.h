/*
 * dhd17_wfd41.h - 4.1 wfd.ko ABI adapter used by the 17.10 WFD glue.
 *
 * Include this *after* <wfd_dev.h> (it needs enumWFD_WlFwdHookType and the
 * HOOK* typedefs from <pktHdr.h>).
 *
 * 4.19: wfd_bind(net, pktlist_context, hooktype, chain, fwd, complete, mcast, radio)
 * 4.1 : wfd_bind(net,                hooktype, chain, fwd, complete, mcast, radio)
 *
 * Our wfd.ko is the SDK impl1 build, i.e. the 4.1 prototype
 * (bcmdrivers/opensource/include/bcm963xx/wfd_dev.h:41-47).
 */
#ifndef _dhd17_wfd41_h_
#define _dhd17_wfd41_h_

extern int bgw_wfd_bind41(struct net_device *net, enumWFD_WlFwdHookType hook_type,
                          bool is_tx_chaining, HOOK4PARM wfd_fwd_hook,
                          HOOK32 wfd_complete_hook, HOOK3PARM wfd_mcast_hook,
                          int wl_radio_idx);

#endif /* _dhd17_wfd41_h_ */
