/*
 * dhd17_port_boardmac.h - board-provided identity (MAC / boardtype) for the
 *                         17.10 dhd port.
 *
 * The 17.10 host driver expects the per-radio MAC to arrive from the board's
 * nvram: on HND/BCA boards the host appends the board nvram variables to the
 * dongle nvram at firmware download ("nvram_params") and the dongle picks
 * wl<wlunit>_hwaddr.  The port used to stub dbushost_initvars_flash() out
 * (BCME_UNSUPPORTED), so every radio came up with the unprovisioned default
 * 00:90:4c:1b:00:01.
 *
 * This module reads real board data, in this order of preference:
 *   1. module param dhd_nvram_path=<file>
 *   2. /data/.kernel_nvram.setting     (BCA HND: userspace copy of board nvram)
 *   3. /etc/wlan/kernel_nvram.setting  (image-burned board nvram)
 *   4. /etc/wlan/nvram.txt
 *   5. device tree properties mac-address / local-mac-address / et0macaddr
 *   6. module param dhd_mac_base=20:78:52:c9:7d:37  (last resort, still board
 *      data supplied by the operator, never a compile-time constant)
 *
 * Per-radio address: wl<unit>_hwaddr if present, else et0macaddr + 2 + 4*unit
 * (the layout these boards use: radio r keeps base+2+4r).
 */
#ifndef _DHD17_PORT_BOARDMAC_H_
#define _DHD17_PORT_BOARDMAC_H_

#include <typedefs.h>

/* Load the board nvram (idempotent). Returns 0 if a source was loaded. */
extern int dhd17_boardmac_load(void);
/* Human readable description of where the identity comes from. */
extern const char *dhd17_boardmac_source(void);
/* Look up one nvram variable from the loaded board data. NULL if absent. */
extern const char *dhd17_boardmac_getvar(const char *name);
/* Resolve the MAC for radio `unit`. Returns 0 and fills mac[6] on success. */
extern int dhd17_boardmac_get(uint32 unit, unsigned char *mac);
/* Append the MAC/board identity variables to a dongle nvram_params buffer.
 * Returns the number of bytes appended (0 = nothing known, old behaviour). */
extern int dhd17_boardmac_append_params(char *buf, int buflen);
/* Called from dhd_register_if(): override the netdev address when board data
 * is available. Returns 0 when it did. */
extern int dhd17_boardmac_apply(uint32 unit, unsigned char *mac);

/* Remember which radio's dongle nvram is being built, so append_params() can
 * synthesise "macaddr"/"wl<unit>_hwaddr" for exactly that dongle (the caller
 * in dhd_pcie.c knows the unit, dbushost_initvars_flash() does not). */
extern void dhd17_boardmac_set_unit(uint32 unit);
/* Synthesised entries of the last append_params() call (for the log/stats). */
extern int dhd17_boardmac_synth_count(void);

#endif /* _DHD17_PORT_BOARDMAC_H_ */
