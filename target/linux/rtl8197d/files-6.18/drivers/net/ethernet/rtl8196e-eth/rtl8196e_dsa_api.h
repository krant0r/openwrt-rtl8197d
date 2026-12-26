/* SPDX-License-Identifier: GPL-2.0 */
/*
 * rtl8196e_dsa_api.h - Shared conduit <-> DSA switch module interface.
 *
 * Keeps rtl8196e_eth built-in (=y) while rtl8196e_dsa.ko + tag_rtl8196e.ko
 * load as out-of-tree modules without changing the kernel .config or vermagic.
 */
#ifndef RTL8196E_DSA_API_H
#define RTL8196E_DSA_API_H

#include <linux/types.h>
#include <linux/netdevice.h>

struct device;
struct rtl8196e_hw;

/*
 * Out-of-tree DSA tag protocol ID (matched by dsa_tag_driver_get_by_id).
 * Uses a value outside upstream enum dsa_tag_protocol to avoid collisions.
 */
#define DSA_TAG_PROTO_RTL8196E_VALUE	64

/*
 * Zero-copy 4-byte software TX trailer appended by tag_rtl8196e.ko and
 * stripped in rtl8196e_start_xmit() right before DMA cache flush.
 *
 * Layout (big-endian u32):
 *   [31:24] magic = 0x96
 *   [23:20] flags (reserved, 0)
 *   [19:16] dst_port (0..4)
 *   [15:12] reserved (0)
 *   [11:0]  vid (0..4095)
 */
#define RTL8196E_TAG_LEN		4
#define RTL8196E_TAG_MAGIC		0x96U
#define RTL8196E_TAG_MAGIC_SHIFT	24
#define RTL8196E_TAG_PORT_SHIFT		16
#define RTL8196E_TAG_PORT_MASK		0x0fU
#define RTL8196E_TAG_VID_MASK		0x0fffU

/*
 * VIDs from here on are private to the DSA driver: 4086..4088 VLAN-unaware
 * bridges, 4090..4094 standalone ports. They never appear in a frame.
 */
#define RTL8196E_DSA_RSVD_VID_BASE	4086

struct rtl8196e_dsa_callbacks {
	/* Re-apply all DSA switch state (VLANs, PVIDs, VCR0, STP, FDB) after reset/open. */
	void (*reprogram)(void *dsa_priv);
	/* Resolve a DSA user netdev ifindex to physical port (0..4) and its PVID. */
	int (*resolve_port)(void *dsa_priv, int ifindex, u8 *port_out, u16 *pvid_out);
	/* Resolve an active VID to its ASIC FID (0..3). */
	int (*resolve_vlan_fid)(void *dsa_priv, u16 vid, u8 *fid_out);
	/* Get router MAC and MTU for a (port, vid) L3 interface (for HW NAT NETIF). */
	int (*get_router_mac)(void *dsa_priv, u8 port, u16 vid, u8 *mac_out, u16 *mtu_out);
	/* Return true if RX frames on @port need __vlan_hwaccel_put_tag(ph_vlanId). */
	bool (*port_needs_rx_vlan_tag)(void *dsa_priv, u8 port);
};

/* Conduit attach/detach exported by rtl8196e_main.c */
struct net_device *rtl8196e_dsa_attach(struct device *eth_dev,
				      const struct rtl8196e_dsa_callbacks *cbs,
				      void *dsa_priv,
				      struct rtl8196e_hw **hw_out);
void rtl8196e_dsa_detach(struct net_device *conduit);

/*
 * Every change of an L2 entry goes between these two: offloaded NAT flows name
 * L2 entries by their position. The first drops the flows to hosts on @ports,
 * and those in the row of @mac if it is not NULL. Take it before any lock that
 * the callbacks above take.
 */
void rtl8196e_dsa_l2_lock(struct net_device *conduit, u32 ports, const u8 *mac);
void rtl8196e_dsa_l2_unlock(struct net_device *conduit);

/* Hardware helpers exported by rtl8196e_hw.c for rtl8196e_dsa.ko */
int rtl8196e_hw_mdio_read(int phy, int reg, u16 *val);
int rtl8196e_hw_mdio_write(int phy, int reg, u16 val);
int rtl8196e_hw_vlan_write(u32 index, u16 vid, u8 fid,
			   u32 member_ports, u32 untag_ports);
int rtl8196e_hw_vlan_clear(u32 index);
int rtl8196e_hw_vlan_clear_all(void);
int rtl8196e_hw_set_pvid(u32 port, u16 pvid);
void rtl8196e_hw_set_ingress_filter(u32 port, bool enable);
void rtl8196e_hw_set_port_stp(u32 port, u8 stp_state);
void rtl8196e_hw_set_port_enable(u32 port, bool enable);
int rtl8196e_hw_netif_write(u32 index, const u8 *mac, u16 vid,
			    u16 mtu, bool hw_route);
int rtl8196e_hw_netif_clear(u32 index);
int rtl8196e_hw_netif_clear_all(void);
int rtl8196e_hw_set_port_netif(u32 port, u32 netif);
int rtl8196e_hw_l2_read_entry(u32 index, u32 *word0, u32 *word1);
int rtl8196e_hw_l2_write_entry(u32 index, u32 word0, u32 word1);
int rtl8196e_hw_l2_add_entry(const u8 *mac, u8 fid, u32 portmask,
			     bool is_static, bool to_cpu,
			     u32 *row_out, u32 *col_out);
int rtl8196e_hw_l2_del_entry(const u8 *mac, u8 fid);
void rtl8196e_hw_l2_fast_age_port(u32 port);
u32 rtl8196e_hw_read_reg(u32 reg);
void rtl8196e_hw_write_reg(u32 reg, u32 val);

#endif /* RTL8196E_DSA_API_H */
