/* SPDX-License-Identifier: GPL-2.0 */
/*
 * rtl8196e_hwnat.h - RTL8197D/RTL865xC ASIC L3/L4 NAPT hardware offload
 *                    via Linux netfilter flowtable (TC_SETUP_FT).
 */
#ifndef RTL8196E_HWNAT_H
#define RTL8196E_HWNAT_H

#include <linux/netdevice.h>
#include "rtl8196e_hw.h"
#include "rtl8196e_dsa_api.h"

struct rtl8196e_hwnat;

struct rtl8196e_hwnat_ctx {
	struct rtl8196e_hw *hw;
	struct net_device *lan_ndev;
	struct net_device *wan_ndev;
	u16 lan_ports;
	u16 wan_ports;
	u16 lan_vid;
	u16 wan_vid;
};

struct rtl8196e_hwnat *rtl8196e_hwnat_init(const struct rtl8196e_hwnat_ctx *ctx);
void rtl8196e_hwnat_exit(struct rtl8196e_hwnat *hwnat);
void rtl8196e_hwnat_reprogram(struct rtl8196e_hwnat *hwnat);
int rtl8196e_hwnat_setup_tc(struct rtl8196e_hwnat *hwnat,
			    struct net_device *dev,
			    enum tc_setup_type type,
			    void *type_data);
void rtl8196e_hwnat_l2_lock(struct rtl8196e_hwnat *hwnat, u32 ports,
			    const u8 *mac);
void rtl8196e_hwnat_l2_unlock(struct rtl8196e_hwnat *hwnat);

void rtl8196e_hwnat_set_dsa(struct rtl8196e_hwnat *hwnat,
			    const struct rtl8196e_dsa_callbacks *cbs,
			    void *dsa_priv);

#endif /* RTL8196E_HWNAT_H */
