/*
 * dhd17_runner_abi.c - compile-time ABI assertions for the runner port.
 *
 * The runner host code (src/glue/dhd_runner.c, HND 17.10.188.6401) and the
 * running rdpa.ko/gpl module exchange a handful of structs across the bdmf
 * boundary.  They are *both* compiled from the headers in
 * work/sdk-build-41/rdp/drivers/rdpa_gpl/include, so the layout is consistent
 * by construction - these assertions make that construction explicit and fail
 * the build if somebody later re-points the runner include path at a 4.19 (or
 * 4.1.51) header drop, which is exactly the mistake that produced the first
 * failed DHD_B_RUNNER=1 attempt.
 *
 * The numbers are the ones documented in work/dhd-runner-port-report.md
 * ("init_cfg 布局") and work/wifi-rdpa-abi-diff.md SS3.
 *
 * Nothing here runs; BUILD_BUG_ON is a compile-time diagnostic.
 */

#include <typedefs.h>
#include <osl.h>
#include <linux/kernel.h>
#include <linux/stddef.h>

#include <rdpa_api.h>
#include <rdpa_dhd_helper.h>

void
dhd17_runner_abi_assertions(void)
{
	/* rdpa_dhd_init_cfg_t: 8 ring base pointers, 4 x u32 phys base,
	 * tx_post_mgmt_arr_base_addr @0x50, its u32 phys @0x58, 4-byte hole
	 * @0x5c (4.19 "entry_count" lives there), doorbell_isr @0x60,
	 * doorbell_ctx @0x68, dongle_wakeup_register @0x70,
	 * add_llcsnap_header @0x74, flow_ring_format @0x75, size 120.
	 * Everything the 4.19 source wants to put at >=0x78 is truncated away
	 * by bdmf (attr->size = 118) before rdpa sees it. */
	/* A-16b: built against the real vendor 4.1.51 rdp/rdpa_gpl headers
	 * (work/rnr-port/build/a16b/ref), which is what vendor rdpa.ko/bdmf.ko
	 * expect.  init_cfg is 144 B with the 4.19-era HWA wakeup tail; the
	 * offsets below are the measured 4.1.51 layout. */
	BUILD_BUG_ON(sizeof(rdpa_dhd_init_cfg_t) != 144);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, tx_post_mgmt_arr_base_addr) != 0x50);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, tx_post_mgmt_arr_base_phys_addr) != 0x58);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, doorbell_isr) != 0x60);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, dongle_wakeup_register) != 0x70);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, add_llcsnap_header) != 0x74);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, flow_ring_format) != 0x75);
	/* B7b: appended field must not move anything that already existed */
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, dongle_wakeup_register_2) != 0x78);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, dongle_wakeup_hwa) != 0x7c);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, dongle_wakeup_register_virt) != 0x80);
	BUILD_BUG_ON(offsetof(rdpa_dhd_init_cfg_t, dongle_wakeup_register_2_virt) != 0x88);

	/* One entry of the runner's TX-post flow-ring management array. The
	 * dhd side allocates max_h2d_rings of these and rdpa/the runner index
	 * it by flow_ring_id, so the entry size is the ABI. */
	/* A-16b: the driver builds with -DXRDP (Kbuild RNR_RDP_DEFS), which
	 * defines RDPA_DHD_HELPER_FEATURE_BACKUP_QUEUE_SUPPORT, so the flow-ring
	 * cache carries the 4 backup-queue u16s (20 B) - same as vendor rdpa.ko. */
	BUILD_BUG_ON(sizeof(rdpa_dhd_flring_cache_t) != 20);
	BUILD_BUG_ON(offsetof(rdpa_dhd_flring_cache_t, items) != 8);
	BUILD_BUG_ON(offsetof(rdpa_dhd_flring_cache_t, flags) != 10);
	BUILD_BUG_ON(offsetof(rdpa_dhd_flring_cache_t, backup_first_index) != 12);
	BUILD_BUG_ON(offsetof(rdpa_dhd_flring_cache_t, phy_ring_size) != 18);

	/* 4.19 appends spdt_so_mark/seqnum (28 B); impl87 only writes them in
	 * SPDSVC builds, so the 20-byte 4.1 struct is what crosses the boundary
	 * and both sides must agree on the prefix. */
	BUILD_BUG_ON(sizeof(rdpa_dhd_tx_post_info_t) != 20);
	BUILD_BUG_ON(offsetof(rdpa_dhd_tx_post_info_t, radio_idx) != 0);
	BUILD_BUG_ON(offsetof(rdpa_dhd_tx_post_info_t, flow_ring_id) != 4);
	BUILD_BUG_ON(offsetof(rdpa_dhd_tx_post_info_t, ssid_if_idx) != 8);

	/* TX completion ring entry handed back by rdpa (32 B, same offsets as
	 * the vendor 4.1.51 build - see work/wifi-rdpa-abi-diff.md SS4). */
	BUILD_BUG_ON(sizeof(rdpa_dhd_complete_data_t) != 32);
	BUILD_BUG_ON(offsetof(rdpa_dhd_complete_data_t, request_id) != 0x04);
	BUILD_BUG_ON(offsetof(rdpa_dhd_complete_data_t, buf_type) != 0x08);
	BUILD_BUG_ON(offsetof(rdpa_dhd_complete_data_t, txp) != 0x10);
	BUILD_BUG_ON(offsetof(rdpa_dhd_complete_data_t, status) != 0x18);
	BUILD_BUG_ON(offsetof(rdpa_dhd_complete_data_t, flow_ring_id) != 0x1a);

	/* attr id namespace: if these ever move, dhd and the running rdpa.ko
	 * disagree about what e.g. "rx_post_uninit" means. */
	BUILD_BUG_ON(rdpa_dhd_helper_attr_init_cfg != 1);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_flush != 2);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_rx_post_init != 4);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_aggregation_timer != 11);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_int_connect != 12);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_rx_post_uninit != 13);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_tx_complete_send2host != 14);
	BUILD_BUG_ON(rdpa_dhd_helper_attr_cpu_data != 15);
}
