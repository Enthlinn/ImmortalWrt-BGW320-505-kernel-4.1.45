/*
 * dhd17_boardmac_pure.h - dependency-free helpers for the board MAC logic.
 *
 * Kept separate from dhd17_port_boardmac.c so the exact same code can be
 * compiled on the build host and unit tested without a board or a kernel:
 *
 *     cc -Wall -o /tmp/test_boardmac src/compat/test_boardmac.c
 *     /tmp/test_boardmac
 *
 * (see hnd17-stageB-report.md SS7.9.1).  Nothing here touches kernel APIs.
 */
#ifndef _DHD17_BOARDMAC_PURE_H_
#define _DHD17_BOARDMAC_PURE_H_

/* No includes on purpose: the kernel build gets memcpy/memcmp from
 * <linux/string.h> (already pulled in by the caller) and the host test from
 * <string.h>, so this header stays buildable in both worlds. */

static int
dhd17_hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/*
 * Parse a MAC from board data.  Accepted forms (this is the bug fixed in
 * -mac-fix2: the first version rejected every ':'/'--' separated address):
 *   "20:78:52:c9:7d:37"   "20-78-52-c9-7d-37"   "207852c97d37"
 * Leading/trailing whitespace and a trailing newline are ignored.
 * Returns 0 on success, -1 otherwise.
 */
static int
dhd17_mac_parse(const char *s, unsigned char *mac)
{
	int i, n = 0, hi = -1, sep = 0;
	unsigned char out[6];

	if (!s)
		return -1;
	while (*s == ' ' || *s == '\t')
		s++;
	for (i = 0; s[i]; i++) {
		char c = s[i];
		int v;

		if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
			break;
		if (c == ':' || c == '-' || c == '.') {
			if (hi >= 0)		/* separator inside a byte */
				return -1;
			if (sep)		/* doubled separator "20::78" */
				return -1;
			sep = 1;
			continue;
		}
		v = dhd17_hexval(c);
		if (v < 0)
			return -1;
		if (hi < 0) {
			hi = v;
			sep = 0;
		} else {
			if (n >= 6)
				return -1;
			out[n++] = (unsigned char)((hi << 4) | v);
			hi = -1;
		}
	}
	if (hi >= 0 || n != 6 || sep)
		return -1;
	memcpy(mac, out, 6);
	return 0;
}

/* reject addresses that must never be programmed on a radio */
static int
dhd17_mac_valid(const unsigned char *mac)
{
	int i, allz = 1;

	for (i = 0; i < 6; i++)
		if (mac[i])
			allz = 0;
	if (allz)
		return 0;
	if (mac[0] & 0x01)		/* multicast / broadcast */
		return 0;
	return 1;
}

/* base + 2 + 4 * unit (the layout the board uses: radio r keeps base+2+4r) */
static void
dhd17_mac_derive(const unsigned char *base, unsigned int unit, unsigned char *mac)
{
	unsigned int v;

	memcpy(mac, base, 6);
	v = ((unsigned int)mac[3] << 16) | ((unsigned int)mac[4] << 8) | mac[5];
	v += 2 + 4 * unit;
	mac[3] = (unsigned char)((v >> 16) & 0xff);
	mac[4] = (unsigned char)((v >> 8) & 0xff);
	mac[5] = (unsigned char)(v & 0xff);
}

#endif /* _DHD17_BOARDMAC_PURE_H_ */
