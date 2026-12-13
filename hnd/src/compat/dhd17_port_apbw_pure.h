/*
 * dhd17_port_apbw_pure.h - host-testable core of the AP bandwidth override.
 *
 * Same idea as dhd17_boardmac_pure.h: the parsing/matching logic lives in a
 * plain header with no kernel or dhd dependencies, so the driver and the build
 * host unit test (tools/test_apbw.c) compile the *same* code.
 *
 * Parameter grammar (dhd_ap_chanspec):
 *   "wl0:0xe832,wl1:0xe872,wl2:0x1006"   per interface
 *   "0xe832"                             every AP interface
 *   keys may be "wlN", "unitN" or "N"    (matched after the exact netdev name)
 *   values are 16-bit chanspecs, "0x"-prefix optional, hex only
 */
#ifndef _DHD17_PORT_APBW_PURE_H_
#define _DHD17_PORT_APBW_PURE_H_

#if defined(DHD17_APBW_HOST_TEST)
#include <string.h>
typedef unsigned char u8;
#define WL_CHANSPEC_BW_MASK	0x3800u
#define WL_CHANSPEC_BW_20	0x1000u
#define WL_CHANSPEC_BW_40	0x1800u
#define WL_CHANSPEC_BW_80	0x2000u
#define WL_CHANSPEC_BW_160	0x2800u
#define CHSPEC_IS20(c)		(((c) & WL_CHANSPEC_BW_MASK) == WL_CHANSPEC_BW_20)
#define CHSPEC_IS40(c)		(((c) & WL_CHANSPEC_BW_MASK) == WL_CHANSPEC_BW_40)
#define CHSPEC_IS80(c)		(((c) & WL_CHANSPEC_BW_MASK) == WL_CHANSPEC_BW_80)
#define CHSPEC_IS160(c)		(((c) & WL_CHANSPEC_BW_MASK) == WL_CHANSPEC_BW_160)
#else
#include <typedefs.h>
#include <bcmutils.h>
#include <linux/string.h>
#include <bcmwifi_channels.h>
#endif

/* "wl0" -> 0, "wl12" -> 12, "unit3" -> 3, "3" -> 3, else -1 */
static inline int
dhd17_apbw_key_unit(const char *key, int len)
{
	int i, unit = 0, digits = 0;

	if (len <= 0)
		return -1;
	i = 0;
	if (len > 2 && key[0] == 'w' && key[1] == 'l')
		i = 2;
	else if (len > 4 && !strncmp(key, "unit", 4))
		i = 4;
	for (; i < len; i++) {
		if (key[i] < '0' || key[i] > '9')
			return -1;
		unit = unit * 10 + (key[i] - '0');
		digits++;
	}
	return digits ? unit : -1;
}

/* unit embedded in a netdev name: "wl7" -> 7, else -1 */
static inline int
dhd17_apbw_ifname_unit(const char *ifname)
{
	int len, i;

	if (!ifname)
		return -1;
	len = (int)strlen(ifname);
	for (i = len - 1; i >= 0 && ifname[i] >= '0' && ifname[i] <= '9'; i--)
		;
	if (i == len - 1)
		return -1;		/* no digits */
	if (i >= 0 && !(ifname[i] == 'l' || ifname[i] == 'L'))
		return -1;		/* not the "wl<N>" form */
	return dhd17_apbw_key_unit(ifname, len);
}

static inline int
dhd17_apbw_parse_hex(const char *s, int len, unsigned int *out)
{
	unsigned int v = 0;
	int i, seen = 0;

	if (len > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		s += 2;
		len -= 2;
	}
	for (i = 0; i < len; i++) {
		int d;
		char c = s[i];

		if (c >= '0' && c <= '9')
			d = c - '0';
		else if (c >= 'a' && c <= 'f')
			d = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F')
			d = c - 'A' + 10;
		else
			return -1;
		v = (v << 4) | (unsigned int)d;
		seen++;
	}
	if (!seen)
		return -1;
	*out = v & 0xffff;
	return 0;
}

/*
 * Match one interface against a parameter string.  Preference order:
 *   1. exact netdev name            (wl0:0xe832)
 *   2. unit number from the name    (1:0xe832 / unit1:0xe832)
 *   3. bare value                   (0xe832 - only if no keyed entry matched)
 * Returns 0 and *chspec on a hit, -1 otherwise.
 */
static inline int
dhd17_apbw_match(const char *spec, const char *ifname, unsigned int *chspec)
{
	const char *p, *end;
	unsigned int bare = 0;
	int have_bare = 0, ifunit;

	if (!spec || !spec[0])
		return -1;

	ifunit = dhd17_apbw_ifname_unit(ifname);

	for (p = spec; *p; ) {
		const char *colon;

		/* end = delimiter (comma) or one past the last entry */
		end = strchr(p, ',');
		if (!end)
			end = p + strlen(p);

		colon = strchr(p, ':');
		if (!colon || colon > end) {
			/* bare value */
			if (!have_bare &&
			    dhd17_apbw_parse_hex(p, (int)(end - p), &bare) == 0)
				have_bare = 1;
		} else {
			int klen = (int)(colon - p);
			unsigned int v;

			if (dhd17_apbw_parse_hex(colon + 1, (int)(end - colon - 1), &v) != 0)
				goto skip;
			if (ifname && klen == (int)strlen(ifname) &&
			    !strncmp(p, ifname, (size_t)klen)) {
				*chspec = v;
				return 0;
			}
			if (ifunit >= 0 && dhd17_apbw_key_unit(p, klen) == ifunit) {
				*chspec = v;
				return 0;
			}
		}
skip:
		p = end;
		if (*p == ',')
			p++;
	}

	if (have_bare) {
		*chspec = bare;
		return 0;
	}
	return -1;
}

static inline const char *
dhd17_apbw_name(unsigned int chspec)
{
	if (!(chspec & WL_CHANSPEC_BW_MASK))
		return "?";
	if (CHSPEC_IS160(chspec))
		return "160MHz";
	if (CHSPEC_IS80(chspec))
		return "80MHz";
	if (CHSPEC_IS40(chspec))
		return "40MHz";
	if (CHSPEC_IS20(chspec))
		return "20MHz";
	return "?";
}

/*
 * In-place IE filter used by the optional dhd_ap_bw_strip_ie guard.
 * Level 1 drops HT/VHT/HE Operation IEs (61, 192, 255/ext36), level 2 also
 * drops HT/VHT/HE Capabilities (45, 191, 255/ext35) so the dongle's own
 * chanspec-derived IEs are the only ones a client sees.
 * Returns the new buffer length; *dropped receives the IE count removed.
 */
static inline int
dhd17_apbw_ie_strip(u8 *ies, int len, int level, int *dropped)
{
	int i = 0, out = 0;

	if (dropped)
		*dropped = 0;
	if (!ies || len <= 0 || level <= 0)
		return len;

	while (i + 2 <= len) {
		int id = ies[i];
		int elen = ies[i + 1];
		int total = elen + 2;
		int drop = 0;

		if (i + total > len)
			break;		/* malformed tail: keep as is */

		if (level >= 1 && (id == 61 /* HT Operation */ ||
		    id == 192 /* VHT Operation */))
			drop = 1;
		if (level >= 1 && id == 255 && elen >= 1 &&
		    ies[i + 2] == 36 /* HE Operation */)
			drop = 1;
		if (level >= 2 && (id == 45 /* HT Capabilities */ ||
		    id == 191 /* VHT Capabilities */))
			drop = 1;
		if (level >= 2 && id == 255 && elen >= 1 &&
		    ies[i + 2] == 35 /* HE Capabilities */)
			drop = 1;

		if (drop) {
			if (dropped)
				(*dropped)++;
		} else {
			if (out != i)
				memmove(ies + out, ies + i, (size_t)total);
			out += total;
		}
		i += total;
	}
	if (out != i && i < len)
		memmove(ies + out, ies + i, (size_t)(len - i));
	return out + (len - i);
}

#endif /* _DHD17_PORT_APBW_PURE_H_ */
