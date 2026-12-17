// SPDX-License-Identifier: GPL-2.0-only
/*
 * nf_tables "nat" chain type for the inet family on Linux 4.1.45.
 * Dispatches to the existing IPv4/IPv6 NAT core depending on the
 * per-hook packet family selected by nf_tables_inet's hook_ops_init.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/list.h>
#include <linux/skbuff.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/netfilter/nf_tables.h>
#include <net/netfilter/nf_conntrack.h>
#include <net/netfilter/nf_nat.h>
#include <net/netfilter/nf_nat_core.h>
#include <net/netfilter/nf_tables.h>
#include <net/netfilter/nf_tables_ipv4.h>
#include <net/netfilter/nf_tables_ipv6.h>
#include <net/netfilter/nf_nat_l3proto.h>
#include <net/ip.h>
#include <net/ipv6.h>

static unsigned int nft_nat_inet_do_chain(const struct nf_hook_ops *ops,
					  struct sk_buff *skb,
					  const struct nf_hook_state *state,
					  struct nf_conn *ct)
{
	struct nft_pktinfo pkt;

	switch (state->pf) {
	case NFPROTO_IPV4:
		nft_set_pktinfo_ipv4(&pkt, ops, skb, state);
		break;
	case NFPROTO_IPV6:
		if (nft_set_pktinfo_ipv6(&pkt, ops, skb, state) < 0)
			return NF_DROP;
		break;
	default:
		WARN_ON_ONCE(1);
		return NF_DROP;
	}

	return nft_do_chain(&pkt, ops);
}

static unsigned int nft_nat_inet_fn(const struct nf_hook_ops *ops,
				    struct sk_buff *skb,
				    const struct nf_hook_state *state)
{
	switch (state->pf) {
	case NFPROTO_IPV4:
		return nf_nat_ipv4_fn(ops, skb, state, nft_nat_inet_do_chain);
	case NFPROTO_IPV6:
		return nf_nat_ipv6_fn(ops, skb, state, nft_nat_inet_do_chain);
	default:
		WARN_ON_ONCE(1);
		return NF_DROP;
	}
}

static unsigned int nft_nat_inet_in(const struct nf_hook_ops *ops,
				    struct sk_buff *skb,
				    const struct nf_hook_state *state)
{
	switch (state->pf) {
	case NFPROTO_IPV4:
		return nf_nat_ipv4_in(ops, skb, state, nft_nat_inet_do_chain);
	case NFPROTO_IPV6:
		return nf_nat_ipv6_in(ops, skb, state, nft_nat_inet_do_chain);
	default:
		WARN_ON_ONCE(1);
		return NF_DROP;
	}
}

static unsigned int nft_nat_inet_out(const struct nf_hook_ops *ops,
				     struct sk_buff *skb,
				     const struct nf_hook_state *state)
{
	switch (state->pf) {
	case NFPROTO_IPV4:
		return nf_nat_ipv4_out(ops, skb, state, nft_nat_inet_do_chain);
	case NFPROTO_IPV6:
		return nf_nat_ipv6_out(ops, skb, state, nft_nat_inet_do_chain);
	default:
		WARN_ON_ONCE(1);
		return NF_DROP;
	}
}

static unsigned int nft_nat_inet_local_fn(const struct nf_hook_ops *ops,
					  struct sk_buff *skb,
					  const struct nf_hook_state *state)
{
	switch (state->pf) {
	case NFPROTO_IPV4:
		return nf_nat_ipv4_local_fn(ops, skb, state,
					    nft_nat_inet_do_chain);
	case NFPROTO_IPV6:
		return nf_nat_ipv6_local_fn(ops, skb, state,
					    nft_nat_inet_do_chain);
	default:
		WARN_ON_ONCE(1);
		return NF_DROP;
	}
}

static const struct nf_chain_type nft_chain_nat_inet = {
	.name		= "nat",
	.type		= NFT_CHAIN_T_NAT,
	.family		= NFPROTO_INET,
	.owner		= THIS_MODULE,
	.hook_mask	= (1 << NF_INET_PRE_ROUTING) |
			  (1 << NF_INET_POST_ROUTING) |
			  (1 << NF_INET_LOCAL_OUT) |
			  (1 << NF_INET_LOCAL_IN),
	.hooks		= {
		[NF_INET_PRE_ROUTING]	= nft_nat_inet_in,
		[NF_INET_POST_ROUTING]	= nft_nat_inet_out,
		[NF_INET_LOCAL_OUT]	= nft_nat_inet_local_fn,
		[NF_INET_LOCAL_IN]	= nft_nat_inet_fn,
	},
};

static int __init nft_chain_nat_inet_init(void)
{
	return nft_register_chain_type(&nft_chain_nat_inet);
}

static void __exit nft_chain_nat_inet_exit(void)
{
	nft_unregister_chain_type(&nft_chain_nat_inet);
}

module_init(nft_chain_nat_inet_init);
module_exit(nft_chain_nat_inet_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Backport for BGW320-505 Linux 4.1.45");
MODULE_DESCRIPTION("nf_tables nat chain type for inet family");
MODULE_ALIAS_NFT_CHAIN(1, "nat");
