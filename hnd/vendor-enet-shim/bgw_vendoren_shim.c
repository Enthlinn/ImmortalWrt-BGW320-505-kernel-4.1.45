/*
 * bgw-vendoren-shim: minimal 4.1.51 -> 4.1.45 symbol shims so the vendor
 * bcm_enet.ko from the 4.1.51 image can be loaded on our 4.1.45 kernel.
 *
 * The vendor module has 6 undefined symbols that do not exist anywhere in the
 * 4.1.45 tree (all are R_AARCH64_CALL26, i.e. plain function calls):
 *
 *   blog_finit_args(dev, args)      -> call the 4.1.45 blog_finit(dev)
 *   phy_dev_get_by_uid(uid)         -> 4.1.51 only (uid based PHY lookup); NULL
 *   crossbar_group_phy_get(phy)     -> 4.1.51 crossbar/MTPA helper; NULL
 *   mtpa_port_event(dev, event)     -> 4.1.51 MTPA notification; success
 *   phy_devices_internal_index(...) -> 4.1.51 bookkeeping helper; 0
 *   mac_devices_internal_index(...) -> 4.1.51 bookkeeping helper; 0
 *
 * Everything else the vendor module needs (166 undefined symbols, incl. 128
 * bdmf_* and 98 rdpa_* API entry points) is already exported by our 4.1.45
 * kernel/modules.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("4.1.51 -> 4.1.45 symbol shims for the vendor bcm_enet.ko");

/* 4.1.45's blog_finit() is a packet hook (struct fkbuff *, void *, ...), i.e. a
 * completely different API from 4.1.51's blog_finit_args().  There is nothing
 * to forward to, so this stays a no-op: the 4.1.51 caller only uses it on the
 * DSL/Runner blog teardown path, which this board's LAN port does not use.
 */
int blog_finit_args(struct net_device *dev, void *args)
{
    (void)dev;
    (void)args;
    return 0;
}
EXPORT_SYMBOL(blog_finit_args);

void *phy_dev_get_by_uid(unsigned int uid)
{
    pr_info("bgw-enet-shim: phy_dev_get_by_uid(%u) -> NULL (4.1.51 only)\n", uid);
    return NULL;
}
EXPORT_SYMBOL(phy_dev_get_by_uid);

void *crossbar_group_phy_get(void *phy)
{
    (void)phy;
    return NULL;
}
EXPORT_SYMBOL(crossbar_group_phy_get);

int mtpa_port_event(void *arg, int event)
{
    (void)arg;
    (void)event;
    return 0;
}
EXPORT_SYMBOL(mtpa_port_event);

int phy_devices_internal_index(void)
{
    return 0;
}
EXPORT_SYMBOL(phy_devices_internal_index);

int mac_devices_internal_index(void)
{
    return 0;
}
EXPORT_SYMBOL(mac_devices_internal_index);
