// SPDX-License-Identifier: GPL-2.0-only
/*
 * nftables transparent proxy expression for Linux 4.1.45 BGW320-505.
 * Backported from v4.19, reusing the static socket lookup helpers from
 * this tree's xt_TPROXY.c (the 4.1 tree does not export nf_tproxy_*).
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/skbuff.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/udp.h>
#include <linux/tcp.h>
#include <linux/inetdevice.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_tables.h>
#include <net/checksum.h>
#include <net/udp.h>
#include <net/inet_sock.h>
#include <net/tcp.h>
#include <net/inet_hashtables.h>
#include <net/netfilter/nf_tables_core.h>
#include <net/netfilter/nf_tables.h>
#include <net/netfilter/ipv4/nf_defrag_ipv4.h>
#include <net/netfilter/ipv6/nf_defrag_ipv6.h>

#if IS_ENABLED(CONFIG_IPV6)
#include <net/if_inet6.h>
#include <net/addrconf.h>
#include <net/inet6_hashtables.h>
#endif

/* Attributes sent by nft 1.1.6; same numbering as upstream UAPI. */
enum nft_tproxy_attributes {
	NFTA_TPROXY_UNSPEC,
	NFTA_TPROXY_FAMILY,
	NFTA_TPROXY_REG_ADDR,
	NFTA_TPROXY_REG_PORT,
	__NFTA_TPROXY_MAX
};
#define NFTA_TPROXY_MAX		(__NFTA_TPROXY_MAX - 1)

enum nft_tproxy_lookup_t {
	NFT_TPROXY_LOOKUP_LISTENER,
	NFT_TPROXY_LOOKUP_ESTABLISHED,
};

struct nft_tproxy {
	u8	sreg_addr;
	u8	sreg_port;
	u8	family;
};

static inline struct net *nft_tproxy_net(const struct nft_pktinfo *pkt)
{
	const struct net_device *dev = pkt->in ? pkt->in : pkt->out;

	if (dev == NULL)
		dev = pkt->skb->dev;

	return dev_net(dev);
}

static inline const struct net_device *
nft_tproxy_in(const struct nft_pktinfo *pkt)
{
	return pkt->in ? pkt->in : pkt->skb->dev;
}

static bool tproxy_sk_is_transparent(struct sock *sk)
{
	switch (sk->sk_state) {
	case TCP_TIME_WAIT:
		if (inet_twsk(sk)->tw_transparent)
			return true;
		break;
	case TCP_NEW_SYN_RECV:
		if (inet_rsk(inet_reqsk(sk))->no_srccheck)
			return true;
		break;
	default:
		if (inet_sk(sk)->transparent)
			return true;
	}

	sock_gen_put(sk);
	return false;
}

static inline __be32
tproxy_laddr4(struct sk_buff *skb, __be32 user_laddr, __be32 daddr)
{
	struct in_device *indev;
	__be32 laddr = 0;

	if (user_laddr)
		return user_laddr;

	rcu_read_lock();
	indev = __in_dev_get_rcu(skb->dev);
	if (indev) {
		for_primary_ifa(indev) {
			laddr = ifa->ifa_local;
			break;
		} endfor_ifa(indev);
	}
	rcu_read_unlock();

	return laddr ? laddr : daddr;
}

static inline struct sock *
nft_tproxy_get_sock_v4(struct net *net, const u8 protocol,
		       const __be32 saddr, const __be32 daddr,
		       const __be16 sport, const __be16 dport,
		       const struct net_device *in,
		       const enum nft_tproxy_lookup_t lookup_type)
{
	struct sock *sk;

	switch (protocol) {
	case IPPROTO_TCP:
		switch (lookup_type) {
		case NFT_TPROXY_LOOKUP_LISTENER:
			sk = inet_lookup_listener(net, &tcp_hashinfo,
						  saddr, sport,
						  daddr, dport,
						  in->ifindex);
			break;
		case NFT_TPROXY_LOOKUP_ESTABLISHED:
			sk = inet_lookup_established(net, &tcp_hashinfo,
						     saddr, sport, daddr, dport,
						     in->ifindex);
			break;
		default:
			BUG();
		}
		break;
	case IPPROTO_UDP:
		sk = udp4_lib_lookup(net, saddr, sport, daddr, dport,
				     in->ifindex);
		if (sk) {
			int connected = (sk->sk_state == TCP_ESTABLISHED);
			int wildcard = (inet_sk(sk)->inet_rcv_saddr == 0);

			if ((lookup_type == NFT_TPROXY_LOOKUP_ESTABLISHED &&
			     (!connected || wildcard)) ||
			    (lookup_type == NFT_TPROXY_LOOKUP_LISTENER &&
			     connected)) {
				sock_put(sk);
				sk = NULL;
			}
		}
		break;
	default:
		WARN_ON(1);
		sk = NULL;
	}

	return sk;
}

static struct sock *
tproxy_handle_time_wait4(struct net *net, struct sk_buff *skb,
			 __be32 laddr, __be16 lport, struct sock *sk)
{
	const struct iphdr *iph = ip_hdr(skb);
	struct tcphdr _hdr, *hp;

	hp = skb_header_pointer(skb, ip_hdrlen(skb), sizeof(_hdr), &_hdr);
	if (hp == NULL) {
		inet_twsk_put(inet_twsk(sk));
		return NULL;
	}

	if (hp->syn && !hp->rst && !hp->ack && !hp->fin) {
		/* SYN to a TIME_WAIT socket, we'd rather redirect it
		 * to a listener socket if there's one */
		struct sock *sk2;

		sk2 = nft_tproxy_get_sock_v4(net, iph->protocol,
					     iph->saddr,
					     laddr ? laddr : iph->daddr,
					     hp->source,
					     lport ? lport : hp->dest,
					     skb->dev,
					     NFT_TPROXY_LOOKUP_LISTENER);
		if (sk2) {
			inet_twsk_deschedule(inet_twsk(sk));
			inet_twsk_put(inet_twsk(sk));
			sk = sk2;
		}
	}

	return sk;
}

/* assign a socket to the skb -- consumes sk */
static void nft_tproxy_assign_sock(struct sk_buff *skb, struct sock *sk)
{
	skb_orphan(skb);
	skb->sk = sk;
	skb->destructor = sock_edemux;
}

#if IS_ENABLED(CONFIG_IPV6)
static inline struct sock *
nft_tproxy_get_sock_v6(struct net *net, const u8 protocol,
		       const struct in6_addr *saddr,
		       const struct in6_addr *daddr,
		       const __be16 sport, const __be16 dport,
		       const struct net_device *in,
		       const enum nft_tproxy_lookup_t lookup_type)
{
	struct sock *sk;

	switch (protocol) {
	case IPPROTO_TCP:
		switch (lookup_type) {
		case NFT_TPROXY_LOOKUP_LISTENER:
			sk = inet6_lookup_listener(net, &tcp_hashinfo,
						   saddr, sport,
						   daddr, ntohs(dport),
						   in->ifindex);
			break;
		case NFT_TPROXY_LOOKUP_ESTABLISHED:
			sk = __inet6_lookup_established(net, &tcp_hashinfo,
							saddr, sport,
							daddr, ntohs(dport),
							in->ifindex);
			break;
		default:
			BUG();
		}
		break;
	case IPPROTO_UDP:
		sk = udp6_lib_lookup(net, saddr, sport, daddr, dport,
				     in->ifindex);
		if (sk) {
			int connected = (sk->sk_state == TCP_ESTABLISHED);
			int wildcard = ipv6_addr_any(&sk->sk_v6_rcv_saddr);

			if ((lookup_type == NFT_TPROXY_LOOKUP_ESTABLISHED &&
			     (!connected || wildcard)) ||
			    (lookup_type == NFT_TPROXY_LOOKUP_LISTENER &&
			     connected)) {
				sock_put(sk);
				sk = NULL;
			}
		}
		break;
	default:
		WARN_ON(1);
		sk = NULL;
	}

	return sk;
}

static inline const struct in6_addr *
tproxy_laddr6(struct sk_buff *skb, const struct in6_addr *user_laddr,
	      const struct in6_addr *daddr)
{
	struct inet6_dev *indev;
	struct inet6_ifaddr *ifa;
	const struct in6_addr *laddr = NULL;

	if (!ipv6_addr_any(user_laddr))
		return user_laddr;

	rcu_read_lock();
	indev = __in6_dev_get(skb->dev);
	if (indev) {
		list_for_each_entry(ifa, &indev->addr_list, if_list) {
			if (ifa->flags & (IFA_F_TENTATIVE | IFA_F_DEPRECATED))
				continue;

			laddr = &ifa->addr;
			break;
		}
	}
	rcu_read_unlock();

	return laddr ? laddr : daddr;
}

static struct sock *
tproxy_handle_time_wait6(struct net *net, struct sk_buff *skb,
			 int tproto, int thoff,
			 const struct in6_addr *laddr,
			 const __be16 lport, struct sock *sk)
{
	const struct ipv6hdr *iph = ipv6_hdr(skb);
	struct tcphdr _hdr, *hp;

	hp = skb_header_pointer(skb, thoff, sizeof(_hdr), &_hdr);
	if (hp == NULL) {
		inet_twsk_put(inet_twsk(sk));
		return NULL;
	}

	if (hp->syn && !hp->rst && !hp->ack && !hp->fin) {
		struct sock *sk2;

		sk2 = nft_tproxy_get_sock_v6(net, tproto,
					     &iph->saddr, laddr,
					     hp->source,
					     lport ? lport : hp->dest,
					     skb->dev,
					     NFT_TPROXY_LOOKUP_LISTENER);
		if (sk2) {
			inet_twsk_deschedule(inet_twsk(sk));
			inet_twsk_put(inet_twsk(sk));
			sk = sk2;
		}
	}

	return sk;
}
#endif /* CONFIG_IPV6 */

static void nft_tproxy_eval_v4(const struct nft_expr *expr,
			       struct nft_regs *regs,
			       const struct nft_pktinfo *pkt)
{
	const struct nft_tproxy *priv = nft_expr_priv(expr);
	struct sk_buff *skb = pkt->skb;
	const struct iphdr *iph = ip_hdr(skb);
	struct net *net = nft_tproxy_net(pkt);
	const struct net_device *in = nft_tproxy_in(pkt);
	struct udphdr _hdr, *hp;
	__be32 taddr = 0;
	__be16 tport = 0;
	struct sock *sk;

	if (iph->protocol != IPPROTO_TCP && iph->protocol != IPPROTO_UDP) {
		regs->verdict.code = NFT_BREAK;
		return;
	}

	hp = skb_header_pointer(skb, ip_hdrlen(skb), sizeof(_hdr), &_hdr);
	if (!hp) {
		regs->verdict.code = NFT_BREAK;
		return;
	}

	/* Check if there's an ongoing connection on the packet addresses. */
	sk = nft_tproxy_get_sock_v4(net, iph->protocol,
				    iph->saddr, iph->daddr,
				    hp->source, hp->dest,
				    in, NFT_TPROXY_LOOKUP_ESTABLISHED);

	if (priv->sreg_addr)
		taddr = *(__be32 *)&regs->data[priv->sreg_addr];
	taddr = tproxy_laddr4(skb, taddr, iph->daddr);

	if (priv->sreg_port)
		tport = *(__be16 *)&regs->data[priv->sreg_port];
	if (!tport)
		tport = hp->dest;

	if (sk && sk->sk_state == TCP_TIME_WAIT) {
		sk = tproxy_handle_time_wait4(net, skb, taddr, tport, sk);
	} else if (!sk) {
		sk = nft_tproxy_get_sock_v4(net, iph->protocol,
					    iph->saddr, taddr,
					    hp->source, tport,
					    in, NFT_TPROXY_LOOKUP_LISTENER);
	}

	if (sk && tproxy_sk_is_transparent(sk))
		nft_tproxy_assign_sock(skb, sk);
	else
		regs->verdict.code = NFT_BREAK;
}

#if IS_ENABLED(CONFIG_IPV6)
static void nft_tproxy_eval_v6(const struct nft_expr *expr,
			       struct nft_regs *regs,
			       const struct nft_pktinfo *pkt)
{
	const struct nft_tproxy *priv = nft_expr_priv(expr);
	struct sk_buff *skb = pkt->skb;
	const struct ipv6hdr *iph = ipv6_hdr(skb);
	struct net *net = nft_tproxy_net(pkt);
	const struct net_device *in = nft_tproxy_in(pkt);
	struct in6_addr taddr;
	const struct in6_addr *laddr;
	struct udphdr _hdr, *hp;
	__be16 tport = 0;
	struct sock *sk;
	int thoff = 0;
	int l4proto;

	memset(&taddr, 0, sizeof(taddr));

	l4proto = ipv6_find_hdr(skb, &thoff, -1, NULL, NULL);
	if (l4proto < 0) {
		regs->verdict.code = NFT_BREAK;
		return;
	}
	if (l4proto != IPPROTO_TCP && l4proto != IPPROTO_UDP) {
		regs->verdict.code = NFT_BREAK;
		return;
	}

	hp = skb_header_pointer(skb, thoff, sizeof(_hdr), &_hdr);
	if (hp == NULL) {
		regs->verdict.code = NFT_BREAK;
		return;
	}

	sk = nft_tproxy_get_sock_v6(net, l4proto,
				    &iph->saddr, &iph->daddr,
				    hp->source, hp->dest,
				    in, NFT_TPROXY_LOOKUP_ESTABLISHED);

	if (priv->sreg_addr)
		memcpy(&taddr, &regs->data[priv->sreg_addr], sizeof(taddr));
	laddr = tproxy_laddr6(skb, &taddr, &iph->daddr);
	taddr = *laddr;

	if (priv->sreg_port)
		tport = *(__be16 *)&regs->data[priv->sreg_port];
	if (!tport)
		tport = hp->dest;

	if (sk && sk->sk_state == TCP_TIME_WAIT) {
		sk = tproxy_handle_time_wait6(net, skb, l4proto, thoff,
					      &taddr, tport, sk);
	} else if (!sk) {
		sk = nft_tproxy_get_sock_v6(net, l4proto,
					    &iph->saddr, &taddr,
					    hp->source, tport,
					    in, NFT_TPROXY_LOOKUP_LISTENER);
	}

	if (sk && tproxy_sk_is_transparent(sk))
		nft_tproxy_assign_sock(skb, sk);
	else
		regs->verdict.code = NFT_BREAK;
}
#endif /* CONFIG_IPV6 */

static void nft_tproxy_eval(const struct nft_expr *expr,
			    struct nft_regs *regs,
			    const struct nft_pktinfo *pkt)
{
	const struct nft_tproxy *priv = nft_expr_priv(expr);

	switch (pkt->ops->pf) {
	case NFPROTO_IPV4:
		switch (priv->family) {
		case NFPROTO_IPV4:
		case NFPROTO_UNSPEC:
			nft_tproxy_eval_v4(expr, regs, pkt);
			return;
		}
		break;
#if IS_ENABLED(CONFIG_IPV6)
	case NFPROTO_IPV6:
		switch (priv->family) {
		case NFPROTO_IPV6:
		case NFPROTO_UNSPEC:
			nft_tproxy_eval_v6(expr, regs, pkt);
			return;
		}
		break;
#endif
	}
	regs->verdict.code = NFT_BREAK;
}

static const struct nla_policy nft_tproxy_policy[NFTA_TPROXY_MAX + 1] = {
	[NFTA_TPROXY_FAMILY]   = { .type = NLA_U32 },
	[NFTA_TPROXY_REG_ADDR] = { .type = NLA_U32 },
	[NFTA_TPROXY_REG_PORT] = { .type = NLA_U32 },
};

static int nft_tproxy_init(const struct nft_ctx *ctx,
			   const struct nft_expr *expr,
			   const struct nlattr * const tb[])
{
	struct nft_tproxy *priv = nft_expr_priv(expr);
	unsigned int alen = 0;
	int err;

	if (!tb[NFTA_TPROXY_FAMILY] ||
	    (!tb[NFTA_TPROXY_REG_ADDR] && !tb[NFTA_TPROXY_REG_PORT]))
		return -EINVAL;

	priv->sreg_addr = 0;
	priv->sreg_port = 0;
	priv->family = ntohl(nla_get_be32(tb[NFTA_TPROXY_FAMILY]));

	switch (ctx->afi->family) {
	case NFPROTO_IPV4:
		if (priv->family != NFPROTO_IPV4)
			return -EINVAL;
		break;
#if IS_ENABLED(CONFIG_IPV6)
	case NFPROTO_IPV6:
		if (priv->family != NFPROTO_IPV6)
			return -EINVAL;
		break;
#endif
	case NFPROTO_INET:
		break;
	default:
		return -EOPNOTSUPP;
	}

	/* Address is specified but the rule family is not set accordingly */
	if (priv->family == NFPROTO_UNSPEC && tb[NFTA_TPROXY_REG_ADDR])
		return -EINVAL;

	switch (priv->family) {
	case NFPROTO_IPV4:
		alen = sizeof(__be32);
		nf_defrag_ipv4_enable();
		break;
#if IS_ENABLED(CONFIG_IPV6)
	case NFPROTO_IPV6:
		alen = sizeof(struct in6_addr);
		nf_defrag_ipv6_enable();
		break;
#endif
	case NFPROTO_UNSPEC:
		/* No address is specified here */
		nf_defrag_ipv4_enable();
#if IS_ENABLED(CONFIG_IPV6)
		nf_defrag_ipv6_enable();
#endif
		break;
	default:
		return -EOPNOTSUPP;
	}

	if (tb[NFTA_TPROXY_REG_ADDR]) {
		priv->sreg_addr = nft_parse_register(tb[NFTA_TPROXY_REG_ADDR]);
		err = nft_validate_register_load(priv->sreg_addr, alen);
		if (err < 0)
			return err;
	}

	if (tb[NFTA_TPROXY_REG_PORT]) {
		priv->sreg_port = nft_parse_register(tb[NFTA_TPROXY_REG_PORT]);
		err = nft_validate_register_load(priv->sreg_port, sizeof(u16));
		if (err < 0)
			return err;
	}

	return 0;
}

static int nft_tproxy_dump(struct sk_buff *skb,
			   const struct nft_expr *expr)
{
	const struct nft_tproxy *priv = nft_expr_priv(expr);

	if (nla_put_be32(skb, NFTA_TPROXY_FAMILY, htonl(priv->family)))
		return -1;

	if (priv->sreg_addr &&
	    nft_dump_register(skb, NFTA_TPROXY_REG_ADDR, priv->sreg_addr))
		return -1;

	if (priv->sreg_port &&
	    nft_dump_register(skb, NFTA_TPROXY_REG_PORT, priv->sreg_port))
		return -1;

	return 0;
}

static struct nft_expr_type nft_tproxy_type;
static const struct nft_expr_ops nft_tproxy_ops = {
	.type		= &nft_tproxy_type,
	.size		= NFT_EXPR_SIZE(sizeof(struct nft_tproxy)),
	.eval		= nft_tproxy_eval,
	.init		= nft_tproxy_init,
	.dump		= nft_tproxy_dump,
};

static struct nft_expr_type nft_tproxy_type __read_mostly = {
	.name		= "tproxy",
	.ops		= &nft_tproxy_ops,
	.policy		= nft_tproxy_policy,
	.maxattr	= NFTA_TPROXY_MAX,
	.owner		= THIS_MODULE,
};

static int __init nft_tproxy_module_init(void)
{
	return nft_register_expr(&nft_tproxy_type);
}

static void __exit nft_tproxy_module_exit(void)
{
	nft_unregister_expr(&nft_tproxy_type);
}

module_init(nft_tproxy_module_init);
module_exit(nft_tproxy_module_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Máté Eckl");
MODULE_DESCRIPTION("nf_tables tproxy support module");
MODULE_ALIAS_NFT_EXPR("tproxy");
