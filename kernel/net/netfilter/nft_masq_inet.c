// SPDX-License-Identifier: GPL-2.0-only
/*
 * nf_tables "masq" expression for the inet family on Linux 4.1.45.
 * Reuses the 4.1 nft_masq core init/dump/validate and dispatches eval
 * to the IPv4 or IPv6 masquerade implementation based on pkt->ops->pf.
 */

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_tables.h>
#include <net/netfilter/nf_tables.h>
#include <net/netfilter/nf_nat.h>
#include <net/netfilter/nft_masq.h>
#include <net/netfilter/ipv4/nf_nat_masquerade.h>
#include <net/netfilter/ipv6/nf_nat_masquerade.h>

static void nft_masq_inet_eval(const struct nft_expr *expr,
			       struct nft_regs *regs,
			       const struct nft_pktinfo *pkt)
{
	struct nft_masq *priv = nft_expr_priv(expr);
	struct nf_nat_range range;

	memset(&range, 0, sizeof(range));
	range.flags = priv->flags;

	switch (pkt->ops->pf) {
	case NFPROTO_IPV4:
		regs->verdict.code = nf_nat_masquerade_ipv4(pkt->skb,
							    pkt->ops->hooknum,
							    &range, pkt->out);
		break;
	case NFPROTO_IPV6:
		regs->verdict.code = nf_nat_masquerade_ipv6(pkt->skb, &range,
							    pkt->out);
		break;
	default:
		WARN_ON_ONCE(1);
		regs->verdict.code = NF_DROP;
		break;
	}
}

static struct nft_expr_type nft_masq_inet_type;
static const struct nft_expr_ops nft_masq_inet_ops = {
	.type		= &nft_masq_inet_type,
	.size		= NFT_EXPR_SIZE(sizeof(struct nft_masq)),
	.eval		= nft_masq_inet_eval,
	.init		= nft_masq_init,
	.dump		= nft_masq_dump,
	.validate	= nft_masq_validate,
};

static struct nft_expr_type nft_masq_inet_type __read_mostly = {
	.family		= NFPROTO_INET,
	.name		= "masq",
	.ops		= &nft_masq_inet_ops,
	.policy		= nft_masq_policy,
	.maxattr	= NFTA_MASQ_MAX,
	.owner		= THIS_MODULE,
};

static int __init nft_masq_inet_module_init(void)
{
	int ret;

	ret = nft_register_expr(&nft_masq_inet_type);
	if (ret < 0)
		return ret;

	/* Both notifier registration helpers are refcounted. */
	nf_nat_masquerade_ipv4_register_notifier();
	nf_nat_masquerade_ipv6_register_notifier();

	return 0;
}

static void __exit nft_masq_inet_module_exit(void)
{
	nft_unregister_expr(&nft_masq_inet_type);
	nf_nat_masquerade_ipv4_unregister_notifier();
	nf_nat_masquerade_ipv6_unregister_notifier();
}

module_init(nft_masq_inet_module_init);
module_exit(nft_masq_inet_module_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Backport for BGW320-505 Linux 4.1.45");
MODULE_DESCRIPTION("nf_tables masq expression for inet family");
MODULE_ALIAS_NFT_AF_EXPR(1, "masq");
