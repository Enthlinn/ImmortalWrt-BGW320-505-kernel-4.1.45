/*
 * dhd17_port_boardmac.c - board-provided MAC / boardtype for the 17.10 dhd port.
 * See dhd17_port_boardmac.h for the design and the precedence rules.
 *
 * Everything here reads *board* data at runtime.  Nothing is a compile-time
 * MAC constant; the only operator-supplied value is the dhd_mac_base module
 * parameter, which exists so a board without a readable nvram can still be
 * provisioned from its label.
 *
 * Source order (fixed in -mac-fix2, after the board log showed that a loaded
 * but MAC-less nvram file used to shadow the module parameter):
 *   1. dhd_mac_base   - explicit operator parameter, highest priority
 *   2. board nvram    - wl<unit>_hwaddr, then et0macaddr / macaddr (+2+4*unit)
 *   3. device tree    - mac-address / local-mac-address / et0macaddr
 * Every step is logged as "tried X -> hit/miss" so a board log is auditable.
 */

#include <typedefs.h>
#include <osl.h>
#include <bcmutils.h>
#include <linuxver.h>
#include <linux/fs.h>
#include <linux/string.h>
#include <linux/module.h>
#include <linux/device.h>
#ifdef CONFIG_OF
#include <linux/of.h>
#endif /* CONFIG_OF */

#include <dhd.h>
#include <dhd_dbg.h>
#include <dhd17_port_boardmac.h>
#include <dhd17_boardmac_pure.h>

#define DHD17_BOARD_NVRAM_MAX	(32 * 1024)

/* operator overrides (module parameters of the dhd module) */
static char *dhd_nvram_path = NULL;
module_param(dhd_nvram_path, charp, 0644);
MODULE_PARM_DESC(dhd_nvram_path, "board nvram file to read MAC/boardtype from");

static char *dhd_mac_base = NULL;
module_param(dhd_mac_base, charp, 0644);
MODULE_PARM_DESC(dhd_mac_base, "base MAC (e.g. 20:78:52:c9:7d:37); wl<unit> = base+2+4*unit");

static int dhd_nvram_fwd = 1;
module_param(dhd_nvram_fwd, int, 0644);
MODULE_PARM_DESC(dhd_nvram_fwd, "forward board nvram MAC/boardtype to the dongle (1=yes)");

static char *dhd17_nvram;
static int dhd17_nvram_used;
static char dhd17_src[80] = "none";

/* set by dhd_pcie.c right before dbushost_initvars_flash() */
static uint32 dhd17_unit;
static int dhd17_unit_known;
static int dhd17_synth;

void
dhd17_boardmac_set_unit(uint32 unit)
{
	dhd17_unit = unit;
	dhd17_unit_known = 1;
}

int
dhd17_boardmac_synth_count(void)
{
	return dhd17_synth;
}

/* ------------------------------------------------------------------ */
/* nvram file handling                                                */
/* ------------------------------------------------------------------ */

static const char *dhd17_nvram_paths[] = {
	"/data/.kernel_nvram.setting",
	"/etc/wlan/kernel_nvram.setting",
	"/etc/wlan/nvram.txt",
	NULL
};

static int
dhd17_read_file(const char *path, char *buf, int buflen, int *outlen)
{
	struct file *fp;
	loff_t pos = 0;
	int n;

	fp = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(fp))
		return -1;

	n = kernel_read(fp, buf, buflen - 1, &pos);
	filp_close(fp, NULL);
	if (n <= 0)
		return -1;

	buf[n] = '\0';
	*outlen = n;
	return 0;
}

/* nvram files are newline separated; the kernel/dongle format is NUL
 * separated.  Normalise to NULs in place and remember the used length.
 */
static void
dhd17_nvram_normalize(char *buf, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		if (buf[i] == '\n' || buf[i] == '\r')
			buf[i] = '\0';
	}
	/* keep one trailing NUL slot */
	buf[len] = '\0';
}

int
dhd17_boardmac_load(void)
{
	int i, len = 0;
	char *buf;

	if (dhd17_nvram)
		return 0;

	buf = kmalloc(DHD17_BOARD_NVRAM_MAX, GFP_KERNEL);
	if (!buf)
		return -1;

	if (dhd_nvram_path && dhd_nvram_path[0] &&
	    dhd17_read_file(dhd_nvram_path, buf, DHD17_BOARD_NVRAM_MAX, &len) == 0) {
		snprintf(dhd17_src, sizeof(dhd17_src), "nvram:%s", dhd_nvram_path);
	} else {
		for (i = 0; dhd17_nvram_paths[i]; i++) {
			if (dhd17_read_file(dhd17_nvram_paths[i], buf,
				DHD17_BOARD_NVRAM_MAX, &len) == 0) {
				snprintf(dhd17_src, sizeof(dhd17_src), "nvram:%s",
					dhd17_nvram_paths[i]);
				break;
			}
		}
	}

	if (len <= 0) {
		kfree(buf);
		return -1;
	}

	dhd17_nvram_normalize(buf, len);
	dhd17_nvram = buf;
	dhd17_nvram_used = len;

	DHD_ERROR(("dhd17_boardmac: loaded %d bytes of board nvram from %s\n",
		len, dhd17_src));
	return 0;
}

const char *
dhd17_boardmac_source(void)
{
	return dhd17_src;
}

const char *
dhd17_boardmac_getvar(const char *name)
{
	int i = 0, nlen;

	if (!dhd17_nvram || !name)
		return NULL;

	nlen = strlen(name);
	while (i < dhd17_nvram_used) {
		if (!strncmp(&dhd17_nvram[i], name, nlen) &&
		    dhd17_nvram[i + nlen] == '=')
			return &dhd17_nvram[i + nlen + 1];
		i += strlen(&dhd17_nvram[i]) + 1;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* device tree (last resort before the parameter)                     */
/* ------------------------------------------------------------------ */

static int
dhd17_dt_mac_base(unsigned char *mac)
{
#ifdef CONFIG_OF
	struct device_node *dn;
	const char *props[] = { "mac-address", "local-mac-address", "et0macaddr" };
	const void *p;
	int i, len;

	for (i = 0; i < ARRAY_SIZE(props); i++) {
		dn = of_find_node_with_property(NULL, props[i]);
		if (dn) {
			p = of_get_property(dn, props[i], &len);
			if (p && len >= 6) {
				memcpy(mac, p, 6);
				of_node_put(dn);
				return 0;
			}
			of_node_put(dn);
		}
	}
#else
	(void)mac;
#endif /* CONFIG_OF */
	return -1;
}

/* ------------------------------------------------------------------ */
/* MAC resolution                                                     */
/* ------------------------------------------------------------------ */

static void
dhd17_mac_hit(uint32 unit, const unsigned char *mac, const char *src, const char *detail)
{
	DHD_ERROR(("dhd17_boardmac: hit %s: unit %u MAC %02x:%02x:%02x:%02x:%02x:%02x %s\n",
		src, unit, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], detail));
}

int
dhd17_boardmac_get(uint32 unit, unsigned char *mac)
{
	char key[40];
	const char *v;
	unsigned char base[6];

	dhd17_boardmac_load();

	/* --- 1. explicit module parameter: always wins (mac-fix2) --------- */
	if (dhd_mac_base && dhd_mac_base[0]) {
		if (dhd17_mac_parse(dhd_mac_base, base) == 0 && dhd17_mac_valid(base)) {
			dhd17_mac_derive(base, unit, mac);
			dhd17_mac_hit(unit, mac, "dhd_mac_base", "(+2+4*unit)");
			return 0;
		}
		DHD_ERROR(("dhd17_boardmac: tried dhd_mac_base=\"%s\" -> miss "
			"(unparsable or invalid)\n", dhd_mac_base));
	} else {
		DHD_ERROR(("dhd17_boardmac: tried dhd_mac_base -> unset\n"));
	}

	/* --- 2. board nvram: per radio address --------------------------- */
	snprintf(key, sizeof(key), "wl%u_hwaddr", unit);
	if ((v = dhd17_boardmac_getvar(key))) {
		if (dhd17_mac_parse(v, mac) == 0 && dhd17_mac_valid(mac)) {
			dhd17_mac_hit(unit, mac, "nvram", key);
			return 0;
		}
		DHD_ERROR(("dhd17_boardmac: tried nvram %s=\"%s\" -> miss "
			"(unparsable or invalid)\n", key, v));
	} else {
		DHD_ERROR(("dhd17_boardmac: tried nvram %s -> absent\n", key));
	}

	/* --- 3. board nvram: et0macaddr / macaddr base ------------------- */
	if ((v = dhd17_boardmac_getvar("et0macaddr"))) {
		if (dhd17_mac_parse(v, base) == 0 && dhd17_mac_valid(base)) {
			dhd17_mac_derive(base, unit, mac);
			dhd17_mac_hit(unit, mac, "nvram", "et0macaddr(+2+4*unit)");
			return 0;
		}
		DHD_ERROR(("dhd17_boardmac: tried nvram et0macaddr=\"%s\" -> miss\n", v));
	} else {
		DHD_ERROR(("dhd17_boardmac: tried nvram et0macaddr -> absent\n"));
	}
	if ((v = dhd17_boardmac_getvar("macaddr"))) {
		if (dhd17_mac_parse(v, base) == 0 && dhd17_mac_valid(base)) {
			dhd17_mac_derive(base, unit, mac);
			dhd17_mac_hit(unit, mac, "nvram", "macaddr(+2+4*unit)");
			return 0;
		}
		DHD_ERROR(("dhd17_boardmac: tried nvram macaddr=\"%s\" -> miss\n", v));
	} else {
		DHD_ERROR(("dhd17_boardmac: tried nvram macaddr -> absent\n"));
	}

	/* --- 4. device tree --------------------------------------------- */
	if (dhd17_dt_mac_base(base) == 0 && dhd17_mac_valid(base)) {
		dhd17_mac_derive(base, unit, mac);
		dhd17_mac_hit(unit, mac, "device-tree", "(+2+4*unit)");
		return 0;
	}
	DHD_ERROR(("dhd17_boardmac: tried device-tree -> miss\n"));

	DHD_ERROR(("dhd17_boardmac: unit %u: no board MAC source hit "
		"(nvram=%s) - keeping the dongle default\n", unit, dhd17_src));
	return -1;
}

/* ------------------------------------------------------------------ */
/* integration points                                                 */
/* ------------------------------------------------------------------ */

/* Variables the dongle needs to provision MACs/board identity.  Only these
 * are forwarded - pa calibration and the rest stay with the dongle's own
 * nvram, so this cannot change RF behaviour.
 */
static const char *dhd17_fwd_prefixes[] = {
	"wl0_hwaddr", "wl1_hwaddr", "wl2_hwaddr", "wl3_hwaddr",
	"et0macaddr", "macaddr", "il0macaddr",
	"boardtype", "boardrev", "boardnum", "devid",
	NULL
};

/* append one NUL terminated "key=value" if it fits; returns bytes or 0 */
static int
dhd17_put_kv(char *buf, int buflen, int total, const char *key, const char *val)
{
	int n;

	n = snprintf(buf + total, buflen - total, "%s=%s", key, val);
	if (n <= 0 || (total + n + 1) >= buflen)
		return 0;
	return n + 1;
}

int
dhd17_boardmac_append_params(char *buf, int buflen)
{
	int i = 0, total = 0, n, fwd = 0, mac_fwd = 0;
	const char *name, *val;
	char key[64], macstr[20];
	unsigned char mac[ETHER_ADDR_LEN];

	if (!dhd_nvram_fwd)
		return 0;
	if (!buf || buflen <= 0)
		return 0;

	dhd17_synth = 0;

	/* 1. forward the MAC/board keys the board nvram does have (may be none) */
	if (dhd17_boardmac_load() == 0) {
		for (i = 0; dhd17_fwd_prefixes[i]; i++) {
			name = dhd17_fwd_prefixes[i];
			val = dhd17_boardmac_getvar(name);
			if (!val)
				continue;
			n = dhd17_put_kv(buf, buflen, total, name, val);
			if (!n)
				break;
			total += n;
			fwd++;
			if (!strcmp(name, "macaddr"))
				mac_fwd = 1;
		}
	}

	/*
	 * 2. The board nvram of this platform carries no MAC keys at all (the
	 * 188 B /etc/wlan/kernel_nvram.setting only has hapd/cevent settings), so
	 * the dongle used to come up unprovisioned while the netdev got the board
	 * address.  Make sure the nvram we download into *this* radio's dongle
	 * (dhd_pcie.c tells us the unit) carries the address that
	 * dhd17_boardmac_get() resolved: "macaddr" is the classic dongle-wide
	 * variable, "wl<unit>_hwaddr" is what the per-radio path reads.
	 * This runs even when no nvram file exists, because the address may come
	 * from the module parameter or the device tree.
	 */
	if (dhd17_unit_known && dhd17_boardmac_get(dhd17_unit, mac) == 0) {
		snprintf(macstr, sizeof(macstr), "%02x:%02x:%02x:%02x:%02x:%02x",
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
		snprintf(key, sizeof(key), "wl%u_hwaddr", dhd17_unit);

		if (!mac_fwd) {
			n = dhd17_put_kv(buf, buflen, total, "macaddr", macstr);
			if (n) {
				total += n;
				dhd17_synth++;
			}
		}
		if (!dhd17_boardmac_getvar(key)) {
			n = dhd17_put_kv(buf, buflen, total, key, macstr);
			if (n) {
				total += n;
				dhd17_synth++;
			}
		}
		DHD_ERROR(("dhd17_boardmac: dongle(unit %u) nvram: synthesised "
			"macaddr=%s / %s=%s\n", dhd17_unit, macstr, key, macstr));
	} else if (!dhd17_unit_known) {
		DHD_ERROR(("dhd17_boardmac: dongle unit unknown, not synthesising nvram MAC\n"));
	}

	DHD_ERROR(("dhd17_boardmac: forwarded %d nvram entries to the dongle, "
		"%d synthesised\n", fwd, dhd17_synth));
	return total;
}

int
dhd17_boardmac_apply(uint32 unit, unsigned char *mac)
{
	unsigned char board[6];

	if (dhd17_boardmac_get(unit, board) != 0) {
		DHD_ERROR(("dhd17_boardmac: apply(unit %u) -> no board MAC, netdev keeps "
			"the dongle default\n", unit));
		return -1;
	}

	memcpy(mac, board, 6);
	DHD_ERROR(("dhd17_boardmac: apply(unit %u) -> %02x:%02x:%02x:%02x:%02x:%02x\n",
		unit, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]));
	return 0;
}
