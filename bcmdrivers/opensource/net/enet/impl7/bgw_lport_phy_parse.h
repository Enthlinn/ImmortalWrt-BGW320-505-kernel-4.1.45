/*
 * bgw_lport_phy_parse.h - hand written parser for the bcm_enet module
 * parameter "bgw_lport_phy" (BGW320-505 2.5G LAN port / port4).
 *
 * Why not sscanf(): the 4.1 kernel's vsscanf handles a *length limited
 * character set* ("%7[^:]") differently from glibc (it fails on this input),
 * so the parameter was rejected on the board with
 *   bgw_lport_phy: bad value '4:30:xfi'
 * while the very same format worked in a host unit test.  This file therefore
 * uses only plain C (no sscanf, no kernel helpers) so the exact same code runs
 * in the driver and in the host test tools/test_bgw_lport_phy.c.
 *
 * Grammar:  port:addr:intf[:max]      (spaces/tabs/newline tolerated anywhere
 *            between tokens; intf = xfi | hsgmii | sgmii)
 */
#ifndef _BGW_LPORT_PHY_PARSE_H_
#define _BGW_LPORT_PHY_PARSE_H_

#ifdef __KERNEL__
#include <linux/string.h>
#include <linux/types.h>
#else
#include <string.h>
#include <stddef.h>
#endif

/* interface ids (mapped to MAC_IF_* by the caller) */
#define BGW_LPORT_INTF_XFI      0
#define BGW_LPORT_INTF_HSGMII   1
#define BGW_LPORT_INTF_SGMII    2
#define BGW_LPORT_INTF_NONE     (-1)

#define BGW_LPORT_PORT_MAX      63      /* caller narrows to BP_MAX_SWITCH_PORTS */
#define BGW_LPORT_ADDR_MAX      31      /* 5 bit MDIO address */
#define BGW_LPORT_RATE_MAX      1000000

typedef struct {
    int port;
    int addr;
    int intf;       /* BGW_LPORT_INTF_* */
    int max_mbps;   /* 0 = not specified */
    int c45;        /* 1 = 4th field was the literal "c45": force clause-45 probe */
} bgw_lport_phy_cfg_t;

static inline int
bgw_lport_phy_isdigit(int c)
{
    return (c >= '0' && c <= '9');
}

static inline int
bgw_lport_phy_isspace(int c)
{
    return (c == ' ' || c == '\t' || c == '\n' || c == '\r');
}

static inline const char *
bgw_lport_phy_skip_space(const char *p)
{
    while (*p && bgw_lport_phy_isspace((unsigned char)*p))
        p++;
    return p;
}

/* decimal number of 1..6 digits, must be <= maxval; NULL on error */
static inline const char *
bgw_lport_phy_num(const char *p, int *out, int maxval)
{
    int v = 0, n = 0;

    while (bgw_lport_phy_isdigit((unsigned char)*p)) {
        v = v * 10 + (*p - '0');
        if (++n > 6 || v > maxval)
            return NULL;
        p++;
    }
    if (!n)
        return NULL;
    *out = v;
    return p;
}

/* "xfi" | "hsgmii" | "sgmii"; NULL on error */
static inline const char *
bgw_lport_phy_word(const char *p, int *intf)
{
    if (p[0] == 'x' && p[1] == 'f' && p[2] == 'i') {
        *intf = BGW_LPORT_INTF_XFI;
        return p + 3;
    }
    if (!strncmp(p, "hsgmii", 6)) {
        *intf = BGW_LPORT_INTF_HSGMII;
        return p + 6;
    }
    if (!strncmp(p, "sgmii", 5)) {
        *intf = BGW_LPORT_INTF_SGMII;
        return p + 5;
    }
    return NULL;
}

/*
 * Returns 0 on success and fills cfg.  On failure returns -1 and (when err is
 * not NULL) stores a pointer to the leftover/unparsable part of the string so
 * the caller can print "parse failed at '%s'".
 */
static inline int
bgw_lport_phy_parse(const char *s, bgw_lport_phy_cfg_t *cfg, const char **err)
{
    const char *p, *q;
    int port, addr, intf = BGW_LPORT_INTF_NONE, max_mbps = 0, c45 = 0;

    if (err)
        *err = s;
    if (!s || !cfg)
        return -1;

    p = bgw_lport_phy_skip_space(s);
    if (!*p) {
        if (err)
            *err = p;
        return -1;
    }

    /* port */
    q = bgw_lport_phy_num(p, &port, BGW_LPORT_PORT_MAX);
    if (!q) {
        if (err)
            *err = p;
        return -1;
    }
    p = bgw_lport_phy_skip_space(q);
    if (*p != ':') {
        if (err)
            *err = p;
        return -1;
    }
    p = bgw_lport_phy_skip_space(p + 1);

    /* mdio address */
    q = bgw_lport_phy_num(p, &addr, BGW_LPORT_ADDR_MAX);
    if (!q) {
        if (err)
            *err = p;
        return -1;
    }
    p = bgw_lport_phy_skip_space(q);
    if (*p != ':') {
        if (err)
            *err = p;
        return -1;
    }
    p = bgw_lport_phy_skip_space(p + 1);

    /* interface */
    q = bgw_lport_phy_word(p, &intf);
    if (!q) {
        if (err)
            *err = p;
        return -1;
    }
    p = bgw_lport_phy_skip_space(q);

    /* optional 4th field: :max_mbps or :c45 (clause-45 probe keyword) */
    if (*p == ':') {
        p = bgw_lport_phy_skip_space(p + 1);
        if (!strncmp(p, "c45", 3) && (p[3] == '\0' || p[3] == ' ' ||
                                      p[3] == '\t' || p[3] == '\r' || p[3] == '\n')) {
            c45 = 1;
            p = bgw_lport_phy_skip_space(p + 3);
        } else {
            q = bgw_lport_phy_num(p, &max_mbps, BGW_LPORT_RATE_MAX);
            if (!q) {
                if (err)
                    *err = p;
                return -1;
            }
            p = bgw_lport_phy_skip_space(q);
        }
    }

    if (*p != '\0') {
        if (err)
            *err = p;
        return -1;
    }

    cfg->port = port;
    cfg->addr = addr;
    cfg->intf = intf;
    cfg->max_mbps = max_mbps;
    cfg->c45 = c45;
    return 0;
}

#endif /* _BGW_LPORT_PHY_PARSE_H_ */
