// SPDX-License-Identifier: GPL-2.0-only
/*
 * nf_tables "redir" expression for the inet family on Linux 4.1.45.
 * Reuses the 4.1 nft_redir core init/dump/validate and dispatches eval
 * to the IPv4 or IPv6 redirect implementation based on pkt->ops->pf.
 */

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_tables.h>
#include <net/netfilter/nf_tables.h>
#include <net/netfilter/nf_nat.h>
#include <net/netfilter/nf_nat_redirect.h>
#include <net/netfilter/nft_redir.h>

static void nft_redir_inet_eval(const struct nft_expr *expr,
				struct nft_regs *regs,
				const struct nft_pktinfo *pkt)
{
	struct nft_redir *priv = nft_expr_priv(expr);

	switch (pkt->ops->pf) {
	case NFPROTO_IPV4: {
		struct nf_nat_ipv4_multi_range_compat mr;

		memset(&mr, 0, sizeof(mr));
		if (priv->sreg_proto_min) {
			mr.range[0].min.all =
				*(__be16 *)&regs->data[priv->sreg_proto_min];
			mr.range[0].max.all =
				*(__be16 *)&regs->data[priv->sreg_proto_max];
			mr.range[0].flags |= NF_NAT_RANGE_PROTO_SPECIFIED;
		}

		mr.range[0].flags |= priv->flags;

		regs->verdict.code = nf_nat_redirect_ipv4(pkt->skb, &mr,
							  pkt->ops->hooknum);
		break;
	}
	case NFPROTO_IPV6: {
		struct nf_nat_range range;

		memset(&range, 0, sizeof(range));
		if (priv->sreg_proto_min) {
			range.min_proto.all =
				*(__be16 *)&regs->data[priv->sreg_proto_min];
			range.max_proto.all =
				*(__be16 *)&regs->data[priv->sreg_proto_max];
			range.flags |= NF_NAT_RANGE_PROTO_SPECIFIED;
		}

		range.flags |= priv->flags;

		regs->verdict.code = nf_nat_redirect_ipv6(pkt->skb, &range,
							  pkt->ops->hooknum);
		break;
	}
	default:
		WARN_ON_ONCE(1);
		regs->verdict.code = NF_DROP;
		break;
	}
}

static struct nft_expr_type nft_redir_inet_type;
static const struct nft_expr_ops nft_redir_inet_ops = {
	.type		= &nft_redir_inet_type,
	.size		= NFT_EXPR_SIZE(sizeof(struct nft_redir)),
	.eval		= nft_redir_inet_eval,
	.init		= nft_redir_init,
	.dump		= nft_redir_dump,
	.validate	= nft_redir_validate,
};

static struct nft_expr_type nft_redir_inet_type __read_mostly = {
	.family		= NFPROTO_INET,
	.name		= "redir",
	.ops		= &nft_redir_inet_ops,
	.policy		= nft_redir_policy,
	.maxattr	= NFTA_REDIR_MAX,
	.owner		= THIS_MODULE,
};

static int __init nft_redir_inet_module_init(void)
{
	return nft_register_expr(&nft_redir_inet_type);
}

static void __exit nft_redir_inet_module_exit(void)
{
	nft_unregister_expr(&nft_redir_inet_type);
}

module_init(nft_redir_inet_module_init);
module_exit(nft_redir_inet_module_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Backport for BGW320-505 Linux 4.1.45");
MODULE_DESCRIPTION("nf_tables redir expression for inet family");
MODULE_ALIAS_NFT_AF_EXPR(1, "redir");
