// SPDX-License-Identifier: GPL-2.0
/*
 * rtl8196e_hwnat.c - Hardware L3/L4 NAPT offload for Realtek RTL8197D
 *                    (RTL865xC switch core) via Linux 6.18 TC_SETUP_FT.
 *
 * Maps netfilter flowtable offload rules (FLOW_CLS_REPLACE / DESTROY / STATS)
 * directly to the RTL8197D ASIC tables:
 *   - NETINTERFACE (enHWRoute = 1 on LAN/WAN)
 *   - EXT_INT_IP   (WAN external NAT IPs)
 *   - NEXT_HOP     (WAN next-hop L2 MAC + egress NetIf + ExtIP index; one only)
 *   - L3_ROUTING   (LAN /24 ARP routes + default 0.0.0.0/0 NAPT route)
 *   - ARP          (LAN peer IP -> L2 table row/col)
 *   - PPPOE        (session ID of the WAN; one only)
 *   - L4_TCP_UDP   (1024-entry 4-way Enhanced Hash1 unidirectional NAPT entries)
 *
 * Only NAPT flows between one internal and one external VLAN are offloaded.
 * The NAPT table matches a whole connection, but the route and ARP tables
 * match the destination address only: any packet sent to the router MAC from
 * any VLAN with a NETIF entry is routed to a host that has an ARP entry, and
 * nftables never sees it. A plain routed flow, or a second internal VLAN
 * (guest, IoT), would therefore open a way around the firewall. Such flows
 * are refused and stay in the software flowtable.
 */

#include <linux/bitmap.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/if_pppox.h>
#include <linux/in.h>
#include <linux/inetdevice.h>
#include <linux/ip.h>
#include <linux/jiffies.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <linux/notifier.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <net/flow_offload.h>
#include <net/pkt_cls.h>

#include "rtl8196e_hwnat.h"
#include "rtl8196e_regs.h"

#define RTL_EXTIP_TABLE_SIZE	16
#define RTL_NEXTHOP_TABLE_SIZE	32
#define RTL_ROUTE_TABLE_SIZE	8
#define RTL_ARP_TABLE_SIZE	512
#define RTL_NAPT_TABLE_SIZE	1024
#define RTL_PPPOE_TABLE_SIZE	8
#define RTL_HASH_FOR_VERI	2

/* L3 Routing table process codes (RTL865xC) */
#define RTL_RT_PROC_ARP		2
#define RTL_RT_PROC_NAPT_NH	5

/*
 * ARP routes use the first route slots. The switch finds a host at ARPStart +
 * its last address byte, so each /24 needs 256 ARP entries of its own, and the
 * table has room for two.
 */
#define RTL_ARP_ROUTE_MASK	0xffffff00U
#define RTL_ARP_PER_ROUTE	256
#define RTL_ARP_ROUTE_NUM	(RTL_ARP_TABLE_SIZE / RTL_ARP_PER_ROUTE)

/* Next hop entries used, and the last route slot, which is the default route */
#define RTL_NEXTHOP_NUM		2
#define RTL_DEFAULT_ROUTE	(RTL_ROUTE_TABLE_SIZE - 1)

/* Unidirectional NAPT TCPFlag encodings for Enhanced Hash1 */
#define RTL_NAPT_FLAG_INBOUND	0x2
#define RTL_NAPT_FLAG_OUTBOUND	0x3

#define RTL_ARP_AGING_MAX	31

enum rtl_flow_kind {
	RTL_FLOW_SNAT,
	RTL_FLOW_DNAT,
};

/* NETIF table index of the only internal and the only external VLAN */
enum rtl_netif_role {
	RTL_NETIF_INT,
	RTL_NETIF_EXT,
	RTL_NETIF_NUM,
};

struct rtl_netif_slot {
	u32 refcnt;	/* 0: free */
	u16 vid;
	u16 mtu;
	u8 mac[ETH_ALEN];
	bool pppoe;
};

struct rtl_extip_slot {
	bool used;
	bool wan_ip;	/* one reference is held by rtl_wan_ips_get() */
	u32 refcnt;
	u32 ext_ip;	/* host byte order (same as BE on MIPS) */
};

/*
 * The next hop of all outbound NAPT flows. The NAPT entry has no next hop
 * field: the switch takes it from the route that matches the destination,
 * and that is always the default route. So there can be only one at a time.
 * Its PPPoE session, if any, is entry 0 of the PPPoE table.
 */
struct rtl_nexthop {
	u32 refcnt;	/* 0: free */
	u8 mac[ETH_ALEN];
	u8 ext_ip_idx;
	bool pppoe;
	u16 pppoe_sid;
	u32 l2_row;
	u32 l2_col;
};

/* Route of an internal /24; the hosts in it are found through the ARP table. */
struct rtl_arp_route {
	u32 refcnt;	/* 0: free */
	u32 net;
};

struct rtl_arp_slot {
	u32 refcnt;	/* 0: free */
	u32 l2_row;
	u32 l2_col;
};

struct rtl_hwnat_flow {
	struct list_head list;
	unsigned long cookie;
	enum rtl_flow_kind kind;
	bool is_tcp;
	u32 src_ip;
	u32 dst_ip;
	u16 src_port;
	u16 dst_port;
	u32 nat_ip;
	u16 nat_port;
	u8 dst_mac[ETH_ALEN];
	u8 l2_fid;	/* FID of dst_mac */
	u8 in_netif;
	u8 out_netif;
	int napt_idx;	/* -1 if unused */
	int extip_idx;	/* -1 if unused */
	bool has_netifs;	/* DSA mode only */
	bool has_nh;
	int route_idx;	/* -1 if unused */
	int arp_idx;	/* -1 if unused */
	u8 last_aging;
	unsigned long last_used;	/* last hardware hit, in jiffies */
};

struct rtl8196e_hwnat {
	struct rtl8196e_hwnat_ctx ctx;
	struct mutex lock;
	bool hw_enabled;
	int bind_count;
	struct notifier_block inetaddr_nb;

	struct list_head flows;
	struct list_head block_cb_list;

	bool dsa_active;
	struct rtl8196e_dsa_callbacks dsa_cbs;
	void *dsa_priv;
	struct rtl_netif_slot netifs[RTL_NETIF_NUM];

	struct rtl_extip_slot extips[RTL_EXTIP_TABLE_SIZE];
	struct rtl_nexthop nh;
	struct rtl_arp_route arp_routes[RTL_ARP_ROUTE_NUM];
	struct rtl_arp_slot arps[RTL_ARP_TABLE_SIZE];
	DECLARE_BITMAP(napt_used, RTL_NAPT_TABLE_SIZE);

	/* Diagnostics */
	struct proc_dir_entry *proc_entry;
	u32 stat_add_ok;
	u32 stat_add_kept;	/* offered again, already in hardware */
	u32 stat_add_fail;	/* table full or hardware error */
	u32 stat_add_unsup;
	u32 stat_del_ok;
	u32 stat_stats_calls;
	u32 stat_hw_hits;
	u32 stat_resets;
	u32 stat_l2_drop;	/* flows dropped because of their L2 entry */
};

/*
 * RTL865xC / RTL8197D Enhanced Hash1 (and Hash2 / Verification hash)
 * Exact port of Realtek SDK rtl8651_naptTcpUdpTableIndex().
 */
static u32 rtl_napt_hash(u8 is_tcp, u32 src_ip, u16 src_port,
			 u32 dst_ip, u16 dst_port)
{
	if (dst_ip == 0 && dst_port == 0 && ((is_tcp & RTL_HASH_FOR_VERI) == 0)) {
		return (src_ip & 0x3ff) ^ ((src_ip >> 10) & 0x3ff) ^
		       ((src_ip >> 20) & 0x3ff) ^ (src_port & 0x3ff) ^
		       (((u32)(is_tcp & 1) << 8) |
			((src_ip & 0xc0000000U) >> 24) |
			((src_port >> 10) & 0x3f));
	}

	return (src_port & 0x3ff) ^
	       (((src_port & 0xfc00) >> 10) | ((src_ip & 0xf) << 6)) ^
	       ((src_ip >> 4) & 0x3ff) ^
	       ((src_ip >> 14) & 0x3ff) ^
	       (((src_ip & 0xff000000U) >> 24) |
		((u32)(is_tcp & 1) << 8) | ((dst_port & 1) << 9)) ^
	       ((dst_port >> 1) & 0x3ff) ^
	       (((dst_port >> 11) & 0x1f) | ((dst_ip & 0x1f) << 5)) ^
	       ((dst_ip >> 5) & 0x3ff) ^
	       ((dst_ip >> 15) & 0x3ff) ^
	       ((dst_ip >> 25) & 0x7f);
}

/*
 * Seconds until an entry with ageing value @age expires. The low three bits
 * count steps, the high three bits scale the step by 4; one unit is 5/3 s.
 * Same scale as the vendor's _rtl8651_NaptAgingToSec().
 */
static u32 rtl_napt_age_to_sec(u32 age)
{
	u32 step = 1, units = 0, i;

	for (i = 0; i < age >> 3; i++) {
		units += 8 * step;
		step *= 4;
	}
	units += step * ((age & 7) + 1);

	return (units - 1) * 5 / 3 - (step > 1 ? step : 0);
}

/* ---- Low-level ASIC table writers (big-endian RTL865xC layout) ---- */

static int rtl_asic_write_extip(u32 idx, bool valid, u32 ext_ip)
{
	u32 words[3] = { 0, 0, 0 };

	if (idx >= RTL_EXTIP_TABLE_SIZE)
		return -EINVAL;

	if (valid) {
		words[1] = ext_ip;
		/*
		 * BE word2: reserv0[31:8], nextHop[7:3], isLocalPublic[2],
		 * isOne2One[1], valid[0]. nextHop is unused: EnNAP8651B is off.
		 */
		words[2] = 0x1;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_EXT_IP, idx, words, 3);
}

static int rtl_asic_write_nexthop(u32 idx, bool valid, u32 l2_row, u32 l2_col,
				  u8 dst_netif, u8 ext_ip_idx, bool pppoe)
{
	u32 words[1] = { 0 };
	u32 nh;

	if (idx >= RTL_NEXTHOP_TABLE_SIZE)
		return -EINVAL;

	if (valid) {
		nh = ((l2_row & 0xff) << 2) | (l2_col & 0x3);
		/* BE word0: reserv0[31:21], nextHop[20:11], PPPoEIdx[10:8], dstVid[7:5], IPIdx[4:1], type[0] */
		words[0] = (nh << 11) |
			   (((u32)dst_netif & 0x7) << 5) |
			   (((u32)ext_ip_idx & 0xf) << 1) |
			   pppoe;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_NEXTHOP, idx, words, 1);
}

static int rtl_asic_write_pppoe(u32 idx, u16 sid)
{
	/* BE word0: reserv0[31:19], ageTime[18:16], sessionID[15:0] */
	u32 words[1] = { sid ? (7U << 16) | sid : 0 };

	return rtl8196e_hw_table_write(RTL8196E_TBL_PPPOE, idx, words, 1);
}

static int rtl_asic_write_arp(u32 idx, bool valid, u32 l2_row, u32 l2_col, u8 aging)
{
	u32 words[1] = { 0 };
	u32 nh;

	if (idx >= RTL_ARP_TABLE_SIZE)
		return -EINVAL;

	if (valid) {
		nh = ((l2_row & 0xff) << 2) | (l2_col & 0x3);
		/* BE word0: reserv0[31:16], aging[15:11], nextHop[10:1], valid[0] */
		words[0] = (((u32)aging & 0x1f) << 11) | (nh << 1) | 0x1;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_ARP, idx, words, 1);
}

static int rtl_asic_write_arp_route(u32 idx, bool valid, u32 net, u32 arp_start)
{
	u32 words[2] = { 0, 0 };

	if (valid) {
		words[0] = net;
		/*
		 * BE word1 (ARPEntry):
		 *   reserv0[31:29], ARPIpIdx[28:26], ARPEnd[25:20], ARPStart[19:14],
		 *   netif[13:11], isDMZ[10], internal[9], process[8:6], valid[5],
		 *   IPMask[4:0] (prefix length - 1); ARP range in units of 8
		 */
		words[1] = (((arp_start + RTL_ARP_PER_ROUTE - 1) >> 3) << 20) |
			   ((arp_start >> 3) << 14) |
			   (RTL_NETIF_INT << 11) |
			   (1U << 9) |
			   (RTL_RT_PROC_ARP << 6) |
			   (1U << 5) |
			   23;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, idx, words, 2);
}

/* 0.0.0.0/0 to next hop entries 0 and 1 */
static int rtl_asic_write_default_route(bool valid)
{
	/*
	 * BE word1 (NxtHopEntry):
	 *   reserv0[31:28], IPDomain[27:25], nhAlgo[24:23], nhNxt[22:18],
	 *   nhStart[17:14], nhNum[13:11] (0: two entries), isDMZ[10],
	 *   internal[9], process[8:6], valid[5], IPMask[4:0]
	 */
	u32 words[2] = { 0, valid ? (RTL_RT_PROC_NAPT_NH << 6) | (1U << 5) : 0 };

	return rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, RTL_DEFAULT_ROUTE,
				       words, 2);
}

static int rtl_asic_write_napt(u32 idx, bool valid, bool is_tcp,
			       u32 int_ip, u16 int_port,
			       u8 sel_ip_idx, u16 sel_eidx, u8 offset,
			       u8 tcp_flag, u8 aging)
{
	u32 words[3] = { 0, 0, 0 };

	if (idx >= RTL_NAPT_TABLE_SIZE)
		return -EINVAL;

	if (valid) {
		words[0] = int_ip;
		/*
		 * BE word1:
		 *   reserv0[31], selEIdx[30:21], selIPIdx[20:17], isStatic[16],
		 *   dedicate[15], collision2[14], offset[13:8], agingTime[7:2],
		 *   collision[1], valid[0]
		 */
		words[1] = (((u32)sel_eidx & 0x3ff) << 21) |
			   (((u32)sel_ip_idx & 0xf) << 17) |
			   (1U << 16) | /* isStatic */
			   (1U << 14) | /* collision2 = 1 per SDK */
			   (((u32)offset & 0x3f) << 8) |
			   (((u32)aging & 0x3f) << 2) |
			   (1U << 1) |  /* collision = 1 per SDK */
			   0x1;         /* valid */
		/*
		 * BE word2:
		 *   reserv2[31:24], priority[23:21], priValid[20],
		 *   isTCP[19], TCPFlag[18:16], intPort[15:0]
		 */
		words[2] = ((is_tcp ? 1U : 0U) << 19) |
			   (((u32)tcp_flag & 0x7) << 16) |
			   ((u32)int_port & 0xffff);
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_L4_NAPT, idx, words, 3);
}

static void rtl_asic_clear_all_tables(void)
{
	u32 zero[3] = { 0, 0, 0 };
	u32 i;

	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_EXT_IP, i, zero, 3);
	for (i = 0; i < RTL_NEXTHOP_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_NEXTHOP, i, zero, 1);
	for (i = 0; i < RTL_PPPOE_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_PPPOE, i, zero, 1);
	for (i = 0; i < RTL_ROUTE_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, i, zero, 2);
	for (i = 0; i < RTL_ARP_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_ARP, i, zero, 1);
	for (i = 0; i < RTL_NAPT_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_L4_NAPT, i, zero, 3);
}

/*
 * ---- Resource managers (caller holds hwnat->lock) ----
 *
 * A write that reports an error may still have reached the table, so a new
 * entry is cleared again when its write fails.
 */

static int rtl_resolve_l2(struct rtl8196e_hwnat *hwnat, const u8 *mac,
			  u8 fid, u32 *row_out, u32 *col_out)
{
	u16 ports;
	int ret;

	ret = rtl8196e_hw_l2_lookup(mac, fid, row_out, col_out);
	if (!ret)
		return 0;

	/*
	 * Fallback for single-port interface (e.g. WAN port 4): if peer MAC
	 * hasn't been hardware-learned yet, install a forwarding L2 entry.
	 */
	ports = (fid == 1) ? hwnat->ctx.wan_ports : hwnat->ctx.lan_ports;
	if (ports && !(ports & (ports - 1)))
		return rtl8196e_hw_l2_add_fwd_entry(hwnat->ctx.hw, mac, fid,
						    ports, row_out, col_out);

	return -ENOENT;
}

/* Returns -EOPNOTSUPP while another VLAN has the role, see the top comment. */
static int rtl_netif_get(struct rtl8196e_hwnat *hwnat, enum rtl_netif_role role,
			 u16 vid, const u8 *mac, u16 mtu, bool pppoe)
{
	struct rtl_netif_slot *slot = &hwnat->netifs[role];
	int ret;

	if (slot->refcnt) {
		if (slot->vid != vid || !ether_addr_equal(slot->mac, mac))
			return -EOPNOTSUPP;
		slot->refcnt++;
		return 0;
	}

	ret = rtl8196e_hw_netif_write(role, mac, vid, mtu < 576 ? 1500 : mtu, true);
	if (ret) {
		rtl8196e_hw_netif_clear(role);
		return ret;
	}

	slot->refcnt = 1;
	slot->vid = vid;
	slot->mtu = mtu;
	slot->pppoe = pppoe;
	ether_addr_copy(slot->mac, mac);
	return 0;
}

/* The address or the MTU of the router changed since the entry was written. */
static bool rtl_netif_outdated(const struct rtl_netif_slot *slot, u16 vid,
			       const u8 *mac, u16 mtu)
{
	return slot->refcnt && slot->vid == vid &&
	       (slot->mtu != mtu || !ether_addr_equal(slot->mac, mac));
}

static void rtl_netif_put(struct rtl8196e_hwnat *hwnat, enum rtl_netif_role role)
{
	if (--hwnat->netifs[role].refcnt == 0)
		rtl8196e_hw_netif_clear(role);
}

static int rtl_resolve_l2_port(struct rtl8196e_hwnat *hwnat, const u8 *mac,
			       u8 fid, u32 portmask, u32 *l2_row, u32 *l2_col)
{
	int ret;

	ret = rtl8196e_hw_l2_lookup(mac, fid, l2_row, l2_col);
	if (ret == 0)
		return 0;

	return rtl8196e_hw_l2_add_fwd_entry(hwnat->ctx.hw, mac, fid, portmask,
					    l2_row, l2_col);
}

static int rtl_extip_get(struct rtl8196e_hwnat *hwnat, u32 ext_ip)
{
	int i, ret, free_idx = -1;

	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (hwnat->extips[i].used && hwnat->extips[i].ext_ip == ext_ip) {
			hwnat->extips[i].refcnt++;
			return i;
		}
		if (!hwnat->extips[i].used && free_idx < 0)
			free_idx = i;
	}

	if (free_idx < 0)
		return -ENOSPC;

	ret = rtl_asic_write_extip(free_idx, true, ext_ip);
	if (ret) {
		rtl_asic_write_extip(free_idx, false, 0);
		return ret;
	}

	hwnat->extips[free_idx].used = true;
	hwnat->extips[free_idx].refcnt = 1;
	hwnat->extips[free_idx].ext_ip = ext_ip;
	return free_idx;
}

static void rtl_extip_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (idx < 0 || idx >= RTL_EXTIP_TABLE_SIZE || !hwnat->extips[idx].used)
		return;
	if (--hwnat->extips[idx].refcnt == 0) {
		hwnat->extips[idx].used = false;
		rtl_asic_write_extip(idx, false, 0);
	}
}

/*
 * A packet from the WAN goes to the CPU only if its destination is in the
 * EXT_INT_IP table. Any other one matches the default route and is lost. So
 * while flows are offloaded, the table must hold all addresses of the WAN, not
 * only the one the flows use: with PPPoE they are on different interfaces.
 */
static int rtl_wan_ips_get(struct rtl8196e_hwnat *hwnat, struct net *net,
			   int wan_ifindex)
{
	u32 ips[RTL_EXTIP_TABLE_SIZE];
	const struct in_ifaddr *ifa;
	struct in_device *in_dev;
	struct net_device *wan_dev, *dev;
	int i, idx, n = 0;

	rcu_read_lock();
	wan_dev = dev_get_by_index_rcu(net, wan_ifindex);
	for_each_netdev_rcu(net, dev) {
		if (!wan_dev)
			break;
		if (dev != wan_dev && !netdev_has_upper_dev_all_rcu(wan_dev, dev))
			continue;
		in_dev = __in_dev_get_rcu(dev);
		if (!in_dev)
			continue;
		in_dev_for_each_ifa_rcu(ifa, in_dev) {
			if (n == RTL_EXTIP_TABLE_SIZE) {
				rcu_read_unlock();
				return -ENOSPC;
			}
			ips[n++] = ntohl(ifa->ifa_local);
		}
	}
	rcu_read_unlock();
	if (!wan_dev)
		return -ENODEV;

	for (i = 0; i < n; i++) {
		idx = rtl_extip_get(hwnat, ips[i]);
		if (idx < 0)
			return idx;
		if (hwnat->extips[idx].wan_ip)
			hwnat->extips[idx].refcnt--;	/* same address twice */
		hwnat->extips[idx].wan_ip = true;
	}
	return 0;
}

static void rtl_wan_ips_put(struct rtl8196e_hwnat *hwnat)
{
	int i;

	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (!hwnat->extips[i].wan_ip)
			continue;
		hwnat->extips[i].wan_ip = false;
		rtl_extip_put(hwnat, i);
	}
}

/* The default route needs at least two next hops, so write the same one twice. */
static int rtl_nh_write(const struct rtl_nexthop *nh)
{
	int i, ret;

	ret = rtl_asic_write_pppoe(0, nh->pppoe_sid);
	for (i = 0; i < RTL_NEXTHOP_NUM && !ret; i++)
		ret = rtl_asic_write_nexthop(i, true, nh->l2_row, nh->l2_col,
					     RTL_NETIF_EXT, nh->ext_ip_idx,
					     nh->pppoe);
	return ret;
}

static void rtl_nh_clear(void)
{
	int i;

	/* The route goes first, it must never point to a cleared next hop. */
	rtl_asic_write_default_route(false);
	for (i = 0; i < RTL_NEXTHOP_NUM; i++)
		rtl_asic_write_nexthop(i, false, 0, 0, 0, 0, false);
	rtl_asic_write_pppoe(0, 0);
}

/*
 * Returns -EOPNOTSUPP while flows to another next hop are active, for example
 * to a host in the WAN subnet. That flow stays in software.
 */
static int rtl_nh_get(struct rtl8196e_hwnat *hwnat, const u8 *mac,
		      u8 ext_ip_idx, bool pppoe, u16 pppoe_sid,
		      u32 l2_row, u32 l2_col)
{
	struct rtl_nexthop *nh = &hwnat->nh, new = {
		.refcnt = nh->refcnt + 1,
		.ext_ip_idx = ext_ip_idx,
		.pppoe = pppoe,
		.pppoe_sid = pppoe_sid,
		.l2_row = l2_row,
		.l2_col = l2_col,
	};
	int ret;

	if (nh->refcnt && (nh->ext_ip_idx != ext_ip_idx ||
			   nh->pppoe != pppoe || nh->pppoe_sid != pppoe_sid ||
			   !ether_addr_equal(nh->mac, mac)))
		return -EOPNOTSUPP;

	if (!nh->refcnt || nh->l2_row != l2_row || nh->l2_col != l2_col) {
		ret = rtl_nh_write(&new);
		if (!ret && !nh->refcnt)
			ret = rtl_asic_write_default_route(true);
		if (ret) {
			if (nh->refcnt)
				rtl_nh_write(nh);
			else
				rtl_nh_clear();
			return ret;
		}
	}

	ether_addr_copy(new.mac, mac);
	*nh = new;
	return 0;
}

static void rtl_nh_put(struct rtl8196e_hwnat *hwnat)
{
	if (--hwnat->nh.refcnt == 0)
		rtl_nh_clear();
}

static u32 rtl_arp_start(int route_idx)
{
	return route_idx * RTL_ARP_PER_ROUTE;
}

static int rtl_arp_route_get(struct rtl8196e_hwnat *hwnat, u32 ip)
{
	u32 net = ip & RTL_ARP_ROUTE_MASK;
	int i, ret, free_idx = -1;

	for (i = 0; i < RTL_ARP_ROUTE_NUM; i++) {
		if (!hwnat->arp_routes[i].refcnt) {
			if (free_idx < 0)
				free_idx = i;
		} else if (hwnat->arp_routes[i].net == net) {
			hwnat->arp_routes[i].refcnt++;
			return i;
		}
	}
	if (free_idx < 0)
		return -ENOSPC;

	ret = rtl_asic_write_arp_route(free_idx, true, net,
				       rtl_arp_start(free_idx));
	if (ret) {
		rtl_asic_write_arp_route(free_idx, false, 0, 0);
		return ret;
	}

	hwnat->arp_routes[free_idx].refcnt = 1;
	hwnat->arp_routes[free_idx].net = net;
	return free_idx;
}

static void rtl_arp_route_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (--hwnat->arp_routes[idx].refcnt == 0)
		rtl_asic_write_arp_route(idx, false, 0, 0);
}

/*
 * The slot belongs to @ip alone, because @route_idx has its own ARP range. A
 * new L2 position is the same host with a new MAC or L2 entry: take it over.
 */
static int rtl_arp_get(struct rtl8196e_hwnat *hwnat, u32 ip, int route_idx,
		       u32 l2_row, u32 l2_col)
{
	u32 idx = rtl_arp_start(route_idx) + (ip & ~RTL_ARP_ROUTE_MASK);
	struct rtl_arp_slot *slot = &hwnat->arps[idx];
	int ret;

	if (!slot->refcnt || slot->l2_row != l2_row || slot->l2_col != l2_col) {
		ret = rtl_asic_write_arp(idx, true, l2_row, l2_col, RTL_ARP_AGING_MAX);
		if (ret) {
			if (!slot->refcnt)
				rtl_asic_write_arp(idx, false, 0, 0, 0);
			return ret;
		}
	}

	slot->refcnt++;
	slot->l2_row = l2_row;
	slot->l2_col = l2_col;
	return idx;
}

static void rtl_arp_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (--hwnat->arps[idx].refcnt == 0)
		rtl_asic_write_arp(idx, false, 0, 0, 0);
}

/*
 * Next hop and ARP entries name an L2 entry by its position. The switch ages
 * that entry out and then learns another host into the slot on its own, and
 * packets routed through it would go to that host. So check who is in there.
 * A toCPU entry is a router address or, set by the bridge, a Wi-Fi station.
 *
 * The ports are not compared: a host that moves to another port of its VLAN is
 * learned again in the same slot, and the flow follows it.
 */
static bool rtl_l2_entry_ok(const u8 *mac, u8 fid, u32 row, u32 col,
			    u32 *ports)
{
	u32 w0, w1;

	if (rtl8196e_hw_l2_read_entry((row << 2) | col, &w0, &w1))
		return false;
	*ports = (w1 >> 8) & 0x3f;

	/* mac[5] follows from the row and the FID */
	return w0 == (((u32)mac[1] << 24) | ((u32)mac[2] << 16) |
		      ((u32)mac[3] << 8) | mac[4]) &&
	       (w1 & 0xff) == mac[0] &&
	       ((w1 >> 23) & 0x3) == fid &&
	       (w1 & ((0x3U << 19) | BIT(18))) &&	/* not aged out, or static */
	       !(w1 & BIT(17));				/* toCPU */
}

/* L2 position the switch uses for @flow; flows to the same host share it. */
static void rtl_flow_l2_pos(const struct rtl8196e_hwnat *hwnat,
			    const struct rtl_hwnat_flow *flow,
			    u32 *row, u32 *col)
{
	if (flow->has_nh) {
		*row = hwnat->nh.l2_row;
		*col = hwnat->nh.l2_col;
	} else {
		*row = hwnat->arps[flow->arp_idx].l2_row;
		*col = hwnat->arps[flow->arp_idx].l2_col;
	}
}

static bool rtl_flow_l2_ok(const struct rtl8196e_hwnat *hwnat,
			   const struct rtl_hwnat_flow *flow, u32 *ports)
{
	u32 row, col;

	rtl_flow_l2_pos(hwnat, flow, &row, &col);
	return rtl_l2_entry_ok(flow->dst_mac, flow->l2_fid, row, col, ports);
}

/* ---- Flow offload command handlers ---- */

static int rtl_dev_to_netif(struct rtl8196e_hwnat *hwnat, struct net_device *dev)
{
	if (!dev)
		return -1;
	if (dev == hwnat->ctx.lan_ndev)
		return 0;
	if (hwnat->ctx.wan_ndev && dev == hwnat->ctx.wan_ndev)
		return 1;
	return -1;
}

static struct rtl_hwnat_flow *rtl_find_flow(struct rtl8196e_hwnat *hwnat,
					    unsigned long cookie)
{
	struct rtl_hwnat_flow *flow;

	list_for_each_entry(flow, &hwnat->flows, list) {
		if (flow->cookie == cookie)
			return flow;
	}
	return NULL;
}

/* An aged-out entry reads back as invalid. */
static bool rtl_flow_read_age(const struct rtl_hwnat_flow *flow, u8 *age)
{
	u32 words[3];

	if (rtl8196e_hw_table_read(RTL8196E_TBL_L4_NAPT, flow->napt_idx, words, 3))
		return false;

	*age = (words[1] >> 2) & 0x3f;
	return (words[1] & 0x1) && *age;
}

/*
 * The ASIC counts the age of an entry down and reloads it on a hit, so the
 * flow was used if the age is at the reload value or went up since the last
 * look. An age that stays the same or drops is not a hit.
 * Error: at most one step, 7 s.
 */
static void rtl_flow_update_used(struct rtl8196e_hwnat *hwnat,
				 struct rtl_hwnat_flow *flow)
{
	u32 idle;
	u8 age;

	if (!rtl_flow_read_age(flow, &age)) {
		flow->last_aging = 0;
		return;
	}

	if (age >= NAPT_AGE_RELOAD || age > flow->last_aging) {
		idle = age >= NAPT_AGE_RELOAD ? 0 :
		       rtl_napt_age_to_sec(NAPT_AGE_RELOAD) -
		       rtl_napt_age_to_sec(age);
		flow->last_used = jiffies - idle * HZ;
		hwnat->stat_hw_hits++;
	}
	flow->last_aging = age;
}

/* Undo whatever the flow holds, also for a flow that is only half set up. */
static void rtl_flow_release(struct rtl8196e_hwnat *hwnat,
			     struct rtl_hwnat_flow *flow)
{
	if (flow->napt_idx >= 0) {
		rtl_asic_write_napt(flow->napt_idx, false, false,
				    0, 0, 0, 0, 0, 0, 0);
		clear_bit(flow->napt_idx, hwnat->napt_used);
	}
	if (flow->arp_idx >= 0)
		rtl_arp_put(hwnat, flow->arp_idx);
	if (flow->has_nh)
		rtl_nh_put(hwnat);
	if (flow->extip_idx >= 0)
		rtl_extip_put(hwnat, flow->extip_idx);
	if (flow->route_idx >= 0)
		rtl_arp_route_put(hwnat, flow->route_idx);
	if (flow->has_netifs) {
		rtl_netif_put(hwnat, flow->in_netif);
		rtl_netif_put(hwnat, flow->out_netif);
		if (!hwnat->netifs[RTL_NETIF_EXT].refcnt)
			rtl_wan_ips_put(hwnat);
	}
	kfree(flow);
}

static void rtl_remove_flow_locked(struct rtl8196e_hwnat *hwnat,
				   struct rtl_hwnat_flow *flow)
{
	list_del(&flow->list);
	rtl_flow_release(hwnat, flow);
}

static void rtl_flush_flows_locked(struct rtl8196e_hwnat *hwnat)
{
	struct rtl_hwnat_flow *flow, *tmp;

	list_for_each_entry_safe(flow, tmp, &hwnat->flows, list)
		rtl_remove_flow_locked(hwnat, flow);
}

/*
 * Bring the ASIC to the state in hwnat->hw_enabled with empty NAT tables.
 *
 * Offloaded flows are dropped, not replayed: after a switch reset their L2
 * table positions are stale. nf_flow_table offers each live flow again when
 * its next packet passes the software path (flow_offload_refresh()).
 */
static void rtl_hwnat_hw_apply(struct rtl8196e_hwnat *hwnat)
{
	bool enable = hwnat->hw_enabled;

	rtl_flush_flows_locked(hwnat);

	if (enable)
		rtl_asic_clear_all_tables();
	else
		rtl8196e_hw_hwnat_enable(hwnat->ctx.hw, false);

	/* With DSA the NETIF entries come and go with the flows. */
	if (!hwnat->dsa_active) {
		rtl8196e_hw_netif_set_route(0, enable);
		if (hwnat->ctx.wan_ndev)
			rtl8196e_hw_netif_set_route(1, enable);
	}

	if (enable)
		rtl8196e_hw_hwnat_enable(hwnat->ctx.hw, true);
}

static bool rtl_mangle_eth_mac(u8 *mac, u32 offset, u32 val, u32 mask)
{
	/*
	 * In Linux nf_flow_table_offload.c, flow_offload_eth_dst() writes:
	 *   offset=0, mask=~0xffffffff, val = ha[0..3] (BE bytes)
	 *   offset=4, mask=~0x0000ffff, val = (u16)ha[4..5] in low 16 bits
	 * while flow_offload_eth_src() writes:
	 *   offset=4, mask=~0xffff0000, val = (u16)sa[0..1] << 16 in high 16 bits.
	 * On big-endian MIPS, only mask=~0x0000ffff at offset=4 belongs to dst MAC.
	 */
	u32 m = ~mask;

	if (offset == 0 && m == 0xffffffffU) {
		mac[0] = (val >> 24) & 0xff;
		mac[1] = (val >> 16) & 0xff;
		mac[2] = (val >> 8) & 0xff;
		mac[3] = val & 0xff;
		return true;
	}
	if (offset == 4 && m == 0x0000ffffU) {
		mac[4] = (val >> 8) & 0xff;
		mac[5] = val & 0xff;
		return true;
	}
	return false;
}

/*
 * The external address belongs to an Ethernet interface or, on a PPPoE WAN, to
 * a PPP one. The rule for inbound packets does not mention PPPoE, so the type
 * of the interface tells. Other PPP links do not get here: their packets have
 * no switch port as the ingress interface.
 *
 * The switch adds the PPPoE header to the length before it compares it with the
 * MTU of the NETIF entry, so @wan_mtu includes the header.
 */
static int rtl_ext_ip_type(struct net_device *in_dev, u32 ext_ip, bool *pppoe,
			   u16 *wan_mtu)
{
	struct net_device *dev = ip_dev_find(dev_net(in_dev), htonl(ext_ip));
	int ret = 0;

	*pppoe = dev && dev->type == ARPHRD_PPP;
	if (*pppoe)
		*wan_mtu = min(dev->mtu + PPPOE_SES_HLEN, ETH_DATA_LEN);
	else if (!dev || dev->type != ARPHRD_ETHER)
		ret = -EOPNOTSUPP;

	dev_put(dev);
	return ret;
}

/* Returns 0 if the flow was added, 1 if it already is in hardware. */
static int rtl_flow_add(struct rtl8196e_hwnat *hwnat,
			struct net_device *in_dev,
			struct flow_cls_offload *cls)
{
	struct flow_rule *rule = flow_cls_offload_flow_rule(cls);
	struct flow_dissector *dissector = rule->match.dissector;
	struct flow_match_basic basic;
	struct flow_match_ipv4_addrs addrs;
	struct flow_match_ports ports;
	const struct flow_action_entry *act;
	struct net_device *out_dev = NULL;
	struct rtl_hwnat_flow *flow, *existing;
	u32 src_ip, dst_ip, nat_src_ip = 0, nat_dst_ip = 0;
	u16 src_port, dst_port, nat_src_port = 0, nat_dst_port = 0;
	u8 dst_mac[ETH_ALEN] = { 0 };
	bool has_snat = false, has_dnat = false, has_dmac = false, is_tcp;
	bool has_vlan_push = false;
	bool pppoe, has_pppoe_push = false;
	u16 push_vid = 0, pppoe_sid = 0, wan_mtu = 0;
	u16 in_vid = 0, out_vid = 0;
	u8 in_port = 0, out_port = 0, out_fid = 0;
	u16 in_pvid = 0, out_pvid = 0;
	u8 in_mac[ETH_ALEN] = { 0 }, out_mac[ETH_ALEN] = { 0 };
	u16 in_mtu = 1500, out_mtu = 1500;
	enum rtl_netif_role in_netif, out_netif;
	bool dsa_mode = hwnat->dsa_active;
	u64 allowed_keys;
	u32 l2_row = 0, l2_col = 0, l2_ports;
	int in_ifindex = 0;
	int i, ret;

	if (!tc_can_offload(in_dev))
		return -EOPNOTSUPP;

	if (dsa_mode) {
		struct flow_match_meta meta;

		if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META))
			return -EOPNOTSUPP;
		flow_rule_match_meta(rule, &meta);
		if (!meta.mask->ingress_ifindex)
			return -EOPNOTSUPP;
		in_ifindex = meta.key->ingress_ifindex;
		if (!hwnat->dsa_cbs.resolve_port ||
		    hwnat->dsa_cbs.resolve_port(hwnat->dsa_priv,
						meta.key->ingress_ifindex,
						&in_port, &in_pvid))
			return -EOPNOTSUPP;
	} else {
		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META)) {
			struct flow_match_meta meta;

			flow_rule_match_meta(rule, &meta);
			if (meta.mask->ingress_ifindex &&
			    meta.key->ingress_ifindex != in_dev->ifindex)
				return -ENODEV; /* for the other port's callback */
		}
	}

	allowed_keys = BIT_ULL(FLOW_DISSECTOR_KEY_CONTROL) |
		       BIT_ULL(FLOW_DISSECTOR_KEY_BASIC) |
		       BIT_ULL(FLOW_DISSECTOR_KEY_IPV4_ADDRS) |
		       BIT_ULL(FLOW_DISSECTOR_KEY_PORTS) |
		       BIT_ULL(FLOW_DISSECTOR_KEY_TCP) |
		       BIT_ULL(FLOW_DISSECTOR_KEY_META);
	if (dsa_mode)
		allowed_keys |= BIT_ULL(FLOW_DISSECTOR_KEY_VLAN);

	if (dissector->used_keys & ~allowed_keys)
		return -EOPNOTSUPP;

	if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_IPV4_ADDRS) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS))
		return -EOPNOTSUPP;

	flow_rule_match_basic(rule, &basic);
	if (basic.key->n_proto != htons(ETH_P_IP) ||
	    (basic.key->ip_proto != IPPROTO_TCP &&
	     basic.key->ip_proto != IPPROTO_UDP))
		return -EOPNOTSUPP;
	is_tcp = (basic.key->ip_proto == IPPROTO_TCP);

	if (dsa_mode) {
		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_VLAN)) {
			struct flow_match_vlan vlan;

			flow_rule_match_vlan(rule, &vlan);
			in_vid = vlan.key->vlan_id;
		} else {
			in_vid = in_pvid;
		}
	}

	flow_rule_match_ipv4_addrs(rule, &addrs);
	flow_rule_match_ports(rule, &ports);
	src_ip = ntohl(addrs.key->src);
	dst_ip = ntohl(addrs.key->dst);
	src_port = ntohs(ports.key->src);
	dst_port = ntohs(ports.key->dst);

	flow_action_for_each(i, act, &rule->action) {
		switch (act->id) {
		case FLOW_ACTION_MANGLE:
			if (act->mangle.htype == FLOW_ACT_MANGLE_HDR_TYPE_ETH) {
				if (act->mangle.offset < ETH_ALEN &&
				    rtl_mangle_eth_mac(dst_mac,
						       act->mangle.offset,
						       act->mangle.val,
						       act->mangle.mask))
					has_dmac = true;
			} else if (act->mangle.htype == FLOW_ACT_MANGLE_HDR_TYPE_IP4) {
				if (act->mangle.offset == offsetof(struct iphdr, saddr)) {
					nat_src_ip = ntohl((__force __be32)act->mangle.val);
					has_snat = true;
				} else if (act->mangle.offset == offsetof(struct iphdr, daddr)) {
					nat_dst_ip = ntohl((__force __be32)act->mangle.val);
					has_dnat = true;
				}
			} else if (act->mangle.htype == FLOW_ACT_MANGLE_HDR_TYPE_TCP ||
				   act->mangle.htype == FLOW_ACT_MANGLE_HDR_TYPE_UDP) {
				u32 val = ntohl((__force __be32)act->mangle.val);
				u32 msk = ntohl((__force __be32)act->mangle.mask);

				if (act->mangle.offset == 0) {
					if ((msk & 0xffff0000U) != 0xffff0000U) {
						nat_src_port = (val >> 16) & 0xffff;
						has_snat = true;
					}
					if ((msk & 0x0000ffffU) != 0x0000ffffU) {
						nat_dst_port = val & 0xffff;
						has_dnat = true;
					}
				} else if (act->mangle.offset == 2) {
					nat_dst_port = (val >> 16) & 0xffff;
					has_dnat = true;
				}
			}
			break;
		case FLOW_ACTION_REDIRECT:
			out_dev = act->dev;
			break;
		case FLOW_ACTION_CSUM:
			break;
		case FLOW_ACTION_VLAN_POP:
			if (!dsa_mode)
				return -EOPNOTSUPP;
			break;
		case FLOW_ACTION_VLAN_PUSH:
			if (!dsa_mode)
				return -EOPNOTSUPP;
			has_vlan_push = true;
			push_vid = act->vlan.vid;
			break;
		case FLOW_ACTION_PPPOE_PUSH:
			if (!dsa_mode || !act->pppoe.sid)
				return -EOPNOTSUPP;
			has_pppoe_push = true;
			pppoe_sid = act->pppoe.sid;
			break;
		default:	/* tunnels */
			return -EOPNOTSUPP;
		}
	}

	/* NAPT in exactly one direction: no plain routing, no hairpin NAT */
	if (!out_dev || !has_dmac || has_snat == has_dnat)
		return -EOPNOTSUPP;
	in_netif = has_snat ? RTL_NETIF_INT : RTL_NETIF_EXT;
	out_netif = has_snat ? RTL_NETIF_EXT : RTL_NETIF_INT;

	if (has_snat) {
		if (!nat_src_ip)
			nat_src_ip = src_ip;
		if (!nat_src_port)
			nat_src_port = src_port;
	}
	if (has_dnat) {
		if (!nat_dst_ip)
			nat_dst_ip = dst_ip;
		if (!nat_dst_port)
			nat_dst_port = dst_port;
	}

	ret = rtl_ext_ip_type(in_dev, has_snat ? nat_src_ip : dst_ip, &pppoe,
			      &wan_mtu);
	if (ret)
		return ret;
	if (has_pppoe_push != (pppoe && has_snat) || (pppoe && !dsa_mode))
		return -EOPNOTSUPP;

	if (dsa_mode) {
		if (hwnat->dsa_cbs.resolve_port(hwnat->dsa_priv,
						out_dev->ifindex,
						&out_port, &out_pvid))
			return -EOPNOTSUPP;
		out_vid = has_vlan_push ? push_vid : out_pvid;
		if (!in_vid || !out_vid || in_vid == out_vid)
			return -EOPNOTSUPP;
		if (!hwnat->dsa_cbs.resolve_vlan_fid ||
		    hwnat->dsa_cbs.resolve_vlan_fid(hwnat->dsa_priv, out_vid, &out_fid))
			return -EOPNOTSUPP;
		if (!hwnat->dsa_cbs.get_router_mac ||
		    hwnat->dsa_cbs.get_router_mac(hwnat->dsa_priv, in_port, in_vid,
						  in_mac, &in_mtu) ||
		    hwnat->dsa_cbs.get_router_mac(hwnat->dsa_priv, out_port, out_vid,
						  out_mac, &out_mtu))
			return -EOPNOTSUPP;
		if (pppoe) {
			if (has_snat)
				out_mtu = min(out_mtu, wan_mtu);
			else
				in_mtu = min(in_mtu, wan_mtu);
		}
		/* The WAN has one MTU: that of PPPoE or that of Ethernet. */
		if (hwnat->netifs[RTL_NETIF_EXT].refcnt &&
		    hwnat->netifs[RTL_NETIF_EXT].pppoe != pppoe)
			return -EOPNOTSUPP;
		/*
		 * All flows share the two entries and the PPPoE session, so
		 * start over. A new session ID means that the old one is gone.
		 */
		if ((has_pppoe_push && hwnat->nh.refcnt &&
		     hwnat->nh.pppoe_sid != pppoe_sid) ||
		    rtl_netif_outdated(&hwnat->netifs[in_netif], in_vid,
				       in_mac, in_mtu) ||
		    rtl_netif_outdated(&hwnat->netifs[out_netif], out_vid,
				       out_mac, out_mtu))
			rtl_flush_flows_locked(hwnat);
	} else {
		if (rtl_dev_to_netif(hwnat, in_dev) != in_netif ||
		    rtl_dev_to_netif(hwnat, out_dev) != out_netif)
			return -EOPNOTSUPP;
	}

	if (dsa_mode) {
		ret = rtl_resolve_l2_port(hwnat, dst_mac, out_fid,
					  BIT(out_port), &l2_row, &l2_col);
	} else {
		out_fid = out_netif;
		ret = rtl_resolve_l2(hwnat, dst_mac, out_fid, &l2_row, &l2_col);
	}
	if (!ret && !rtl_l2_entry_ok(dst_mac, out_fid, l2_row, l2_col, &l2_ports))
		ret = -EOPNOTSUPP;

	/*
	 * nf_flow_table offers a flow again, up to once a second, while any of
	 * its packets take the software path. Leave a working entry alone:
	 * rewriting it would reset its age and look like a hit.
	 */
	existing = rtl_find_flow(hwnat, cls->cookie);
	if (existing) {
		u32 row, col;
		u8 age;

		rtl_flow_l2_pos(hwnat, existing, &row, &col);
		if (!ret && row == l2_row && col == l2_col &&
		    existing->l2_fid == out_fid &&
		    ether_addr_equal(existing->dst_mac, dst_mac) &&
		    rtl_flow_read_age(existing, &age))
			return 1;
		rtl_remove_flow_locked(hwnat, existing);
	}
	if (ret)
		return ret;

	flow = kzalloc(sizeof(*flow), GFP_KERNEL);
	if (!flow)
		return -ENOMEM;

	flow->cookie = cls->cookie;
	flow->is_tcp = is_tcp;
	flow->src_ip = src_ip;
	flow->dst_ip = dst_ip;
	flow->src_port = src_port;
	flow->dst_port = dst_port;
	ether_addr_copy(flow->dst_mac, dst_mac);
	flow->l2_fid = out_fid;
	flow->in_netif = in_netif;
	flow->out_netif = out_netif;
	flow->napt_idx = -1;
	flow->extip_idx = -1;
	flow->arp_idx = -1;
	flow->route_idx = -1;
	flow->last_aging = NAPT_AGE_RELOAD;
	flow->last_used = jiffies;

	if (dsa_mode) {
		ret = rtl_netif_get(hwnat, in_netif, in_vid, in_mac, in_mtu,
				    in_netif == RTL_NETIF_EXT && pppoe);
		if (ret)
			goto err_flow;
		ret = rtl_netif_get(hwnat, out_netif, out_vid, out_mac, out_mtu,
				    out_netif == RTL_NETIF_EXT && pppoe);
		if (ret) {
			rtl_netif_put(hwnat, in_netif);
			goto err_flow;
		}
		flow->has_netifs = true;
		if (hwnat->netifs[RTL_NETIF_EXT].refcnt == 1) {
			ret = rtl_wan_ips_get(hwnat, dev_net(in_dev), has_snat ?
					      out_dev->ifindex : in_ifindex);
			if (ret)
				goto err_flow;
		}
	}

	if (has_snat) {
		u32 hash, slot = 0;
		int k, ipidx;

		flow->kind = RTL_FLOW_SNAT;
		flow->nat_ip = nat_src_ip;
		flow->nat_port = nat_src_port;

		/* The switch must know the source as internal. */
		ret = rtl_arp_route_get(hwnat, src_ip);
		if (ret < 0)
			goto err_flow;
		flow->route_idx = ret;

		ipidx = rtl_extip_get(hwnat, nat_src_ip);
		if (ipidx < 0) {
			ret = ipidx;
			goto err_flow;
		}
		flow->extip_idx = ipidx;

		ret = rtl_nh_get(hwnat, dst_mac, ipidx, pppoe, pppoe_sid,
				 l2_row, l2_col);
		if (ret)
			goto err_flow;
		flow->has_nh = true;

		hash = rtl_napt_hash(is_tcp ? 1 : 0, src_ip, src_port, dst_ip, dst_port);
		ret = -ENOSPC;
		for (k = 0; k < 4; k++) {
			slot = (hash & ~3U) + ((hash + k) & 3U);
			if (!test_bit(slot, hwnat->napt_used)) {
				ret = 0;
				break;
			}
		}
		if (ret)
			goto err_flow;
		set_bit(slot, hwnat->napt_used);
		flow->napt_idx = slot;

		ret = rtl_asic_write_napt(slot, true, is_tcp,
					  src_ip, src_port,
					  ipidx,
					  nat_src_port & 0x3ff,
					  (nat_src_port >> 10) & 0x3f,
					  RTL_NAPT_FLAG_OUTBOUND,
					  NAPT_AGE_RELOAD);
		if (ret)
			goto err_flow;
	} else {
		u32 in_idx, very;
		int ipidx, arp_idx;

		flow->kind = RTL_FLOW_DNAT;
		flow->nat_ip = nat_dst_ip;
		flow->nat_port = nat_dst_port;

		ret = rtl_arp_route_get(hwnat, nat_dst_ip);
		if (ret < 0)
			goto err_flow;
		flow->route_idx = ret;

		arp_idx = rtl_arp_get(hwnat, nat_dst_ip, flow->route_idx,
				      l2_row, l2_col);
		if (arp_idx < 0) {
			ret = arp_idx;
			goto err_flow;
		}
		flow->arp_idx = arp_idx;

		ipidx = rtl_extip_get(hwnat, dst_ip);
		if (ipidx < 0) {
			ret = ipidx;
			goto err_flow;
		}
		flow->extip_idx = ipidx;

		in_idx = rtl_napt_hash(is_tcp ? 1 : 0, src_ip, src_port, dst_ip, dst_port);
		if (test_bit(in_idx, hwnat->napt_used)) {
			ret = -ENOSPC;
			goto err_flow;
		}
		set_bit(in_idx, hwnat->napt_used);
		flow->napt_idx = in_idx;

		very = rtl_napt_hash((is_tcp ? 1 : 0) | RTL_HASH_FOR_VERI,
				     src_ip, src_port, 0, 0);
		ret = rtl_asic_write_napt(in_idx, true, is_tcp,
					  nat_dst_ip, nat_dst_port,
					  (dst_port >> 6) & 0xf,
					  very & 0x3ff,
					  dst_port & 0x3f,
					  RTL_NAPT_FLAG_INBOUND,
					  NAPT_AGE_RELOAD);
		if (ret)
			goto err_flow;
	}

	if (dsa_mode && in_vid == in_pvid)
		rtl8196e_hw_set_port_netif(in_port, in_netif);
	if (dsa_mode && out_vid == out_pvid)
		rtl8196e_hw_set_port_netif(out_port, out_netif);

	list_add_tail(&flow->list, &hwnat->flows);
	return 0;

err_flow:
	rtl_flow_release(hwnat, flow);
	return ret;
}

/*
 * The counters count requests, not connections: the kernel repeats the request
 * about once a second for every flow that has packets in the software path.
 */
static int rtl_flow_replace(struct rtl8196e_hwnat *hwnat,
			    struct net_device *in_dev,
			    struct flow_cls_offload *cls)
{
	int ret;

	mutex_lock(&hwnat->lock);
	ret = rtl_flow_add(hwnat, in_dev, cls);
	if (!ret)
		hwnat->stat_add_ok++;
	else if (ret == 1)
		hwnat->stat_add_kept++;
	else if (ret == -EOPNOTSUPP)
		hwnat->stat_add_unsup++;
	else if (ret != -ENODEV)
		hwnat->stat_add_fail++;
	mutex_unlock(&hwnat->lock);

	return min(ret, 0);
}

static int rtl_flow_destroy(struct rtl8196e_hwnat *hwnat,
			    struct net_device *in_dev,
			    struct flow_cls_offload *cls)
{
	struct rtl_hwnat_flow *flow;
	int in_netif = rtl_dev_to_netif(hwnat, in_dev);

	mutex_lock(&hwnat->lock);
	flow = rtl_find_flow(hwnat, cls->cookie);
	if (flow && (hwnat->dsa_active || flow->in_netif == in_netif)) {
		rtl_remove_flow_locked(hwnat, flow);
		hwnat->stat_del_ok++;
	}
	mutex_unlock(&hwnat->lock);
	return 0;
}

static int rtl_flow_stats(struct rtl8196e_hwnat *hwnat,
			  struct net_device *in_dev,
			  struct flow_cls_offload *cls)
{
	struct rtl_hwnat_flow *flow;
	int in_netif = rtl_dev_to_netif(hwnat, in_dev);
	u32 ports;

	mutex_lock(&hwnat->lock);
	flow = rtl_find_flow(hwnat, cls->cookie);
	if (!flow || (!hwnat->dsa_active && flow->in_netif != in_netif)) {
		mutex_unlock(&hwnat->lock);
		return -ENOENT;
	}
	hwnat->stat_stats_calls++;

	rtl_flow_update_used(hwnat, flow);
	/* The switch has no per-connection packet or byte counters. */
	flow_stats_update(&cls->stats, 0, 0, 0, flow->last_used,
			  FLOW_ACTION_HW_STATS_DELAYED);

	/* The next packet goes to the CPU, and the flow is offered again. */
	if (!rtl_flow_l2_ok(hwnat, flow, &ports)) {
		rtl_remove_flow_locked(hwnat, flow);
		hwnat->stat_l2_drop++;
	}

	mutex_unlock(&hwnat->lock);
	return 0;
}

/* ---- TC_SETUP_FT block callback ---- */

struct rtl_block_cb_priv {
	struct rtl8196e_hwnat *hwnat;
	struct net_device *dev;
};

static int rtl_hwnat_block_cb(enum tc_setup_type type, void *type_data,
			      void *cb_priv)
{
	struct rtl_block_cb_priv *bp = cb_priv;
	struct flow_cls_offload *cls = type_data;

	if (type != TC_SETUP_CLSFLOWER)
		return -EOPNOTSUPP;

	switch (cls->command) {
	case FLOW_CLS_REPLACE:
		return rtl_flow_replace(bp->hwnat, bp->dev, cls);
	case FLOW_CLS_DESTROY:
		return rtl_flow_destroy(bp->hwnat, bp->dev, cls);
	case FLOW_CLS_STATS:
		return rtl_flow_stats(bp->hwnat, bp->dev, cls);
	default:
		return -EOPNOTSUPP;
	}
}

static void rtl_block_cb_release(void *cb_priv)
{
	kfree(cb_priv);
}

int rtl8196e_hwnat_setup_tc(struct rtl8196e_hwnat *hwnat,
			    struct net_device *dev,
			    enum tc_setup_type type,
			    void *type_data)
{
	struct flow_block_offload *f = type_data;
	struct flow_block_cb *block_cb;
	struct rtl_block_cb_priv *bp;

	if (!hwnat || type != TC_SETUP_FT)
		return -EOPNOTSUPP;

	if (f->binder_type != FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		return -EOPNOTSUPP;

	f->driver_block_list = &hwnat->block_cb_list;

	switch (f->command) {
	case FLOW_BLOCK_BIND:
		block_cb = flow_block_cb_lookup(f->block, rtl_hwnat_block_cb, dev);
		if (block_cb) {
			flow_block_cb_incref(block_cb);
			return 0;
		}
		bp = kzalloc(sizeof(*bp), GFP_KERNEL);
		if (!bp)
			return -ENOMEM;
		bp->hwnat = hwnat;
		bp->dev = dev;

		block_cb = flow_block_cb_alloc(rtl_hwnat_block_cb, dev, bp,
					       rtl_block_cb_release);
		if (IS_ERR(block_cb)) {
			kfree(bp);
			return PTR_ERR(block_cb);
		}
		flow_block_cb_incref(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &hwnat->block_cb_list);

		mutex_lock(&hwnat->lock);
		hwnat->bind_count++;
		if (!hwnat->hw_enabled) {
			hwnat->hw_enabled = true;
			rtl_hwnat_hw_apply(hwnat);
			netdev_dbg(dev, "RTL8197D ASIC HW NAT enabled (TC_SETUP_FT bound)\n");
		}
		mutex_unlock(&hwnat->lock);
		return 0;

	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, rtl_hwnat_block_cb, dev);
		if (!block_cb)
			return -ENOENT;

		if (!flow_block_cb_decref(block_cb)) {
			flow_block_cb_remove(block_cb, f);
			list_del(&block_cb->driver_list);

			mutex_lock(&hwnat->lock);
			if (hwnat->bind_count > 0)
				hwnat->bind_count--;
			if (hwnat->bind_count == 0 && hwnat->hw_enabled) {
				hwnat->hw_enabled = false;
				rtl_hwnat_hw_apply(hwnat);
				netdev_dbg(dev, "RTL8197D ASIC HW NAT disabled (TC_SETUP_FT unbound)\n");
			}
			mutex_unlock(&hwnat->lock);
		}
		return 0;

	default:
		return -EOPNOTSUPP;
	}
}

/* ---- /proc/rtl8196e_hwnat diagnostics ---- */

static int rtl_hwnat_proc_show(struct seq_file *m, void *v)
{
	struct rtl8196e_hwnat *hwnat = m->private;
	struct rtl_hwnat_flow *flow;
	u32 words[4];
	int i, flow_cnt = 0;

	mutex_lock(&hwnat->lock);

	seq_printf(m, "RTL8197D ASIC HW NAT status\n");
	seq_printf(m, "  hw_enabled: %d  bind_count: %d\n",
		   hwnat->hw_enabled, hwnat->bind_count);
	seq_printf(m, "  MSCR=0x%08x CSCR=0x%08x SWTCR0=0x%08x SWTCR1=0x%08x TEACR=0x%08x ALECR=0x%08x\n",
		   rtl8196e_readl(MSCR), rtl8196e_readl(CSCR),
		   rtl8196e_readl(SWTCR0), rtl8196e_readl(SWTCR1),
		   rtl8196e_readl(TEACR), rtl8196e_readl(ALECR));
	seq_printf(m, "  add_ok=%u add_kept=%u add_fail=%u add_unsup=%u del_ok=%u stats=%u hw_hits=%u resets=%u l2_drop=%u\n",
		   hwnat->stat_add_ok, hwnat->stat_add_kept,
		   hwnat->stat_add_fail,
		   hwnat->stat_add_unsup, hwnat->stat_del_ok,
		   hwnat->stat_stats_calls, hwnat->stat_hw_hits,
		   hwnat->stat_resets, hwnat->stat_l2_drop);

	seq_puts(m, "\nNETIF table:\n");
	for (i = 0; i < 2; i++) {
		if (!rtl8196e_hw_table_read(RTL8196E_TBL_NETIF, i, words, 4))
			seq_printf(m, "  [%d] w0=0x%08x w1=0x%08x (enHWRoute=%u) w2=0x%08x w3=0x%08x\n",
				   i, words[0], words[1], !!(words[1] & NETIF_EN_HW_ROUTE),
				   words[2], words[3]);
	}

	seq_puts(m, "\nActive L3 routes:\n");
	for (i = 0; i < RTL_ARP_ROUTE_NUM; i++) {
		if (!hwnat->arp_routes[i].refcnt)
			continue;
		rtl8196e_hw_table_read(RTL8196E_TBL_L3_ROUTE, i, words, 2);
		seq_printf(m, "  [%d] %pI4h/24 ref=%u asic=(0x%08x,0x%08x)\n",
			   i, &hwnat->arp_routes[i].net,
			   hwnat->arp_routes[i].refcnt, words[0], words[1]);
	}
	if (hwnat->nh.refcnt) {
		rtl8196e_hw_table_read(RTL8196E_TBL_L3_ROUTE, RTL_DEFAULT_ROUTE,
				       words, 2);
		seq_printf(m, "  [%d] default via %pM ref=%u asic=(0x%08x,0x%08x)\n",
			   RTL_DEFAULT_ROUTE, hwnat->nh.mac, hwnat->nh.refcnt,
			   words[0], words[1]);
		if (hwnat->nh.pppoe) {
			rtl8196e_hw_table_read(RTL8196E_TBL_PPPOE, 0, words, 1);
			seq_printf(m, "  PPPoE session %u asic=0x%08x\n",
				   hwnat->nh.pppoe_sid, words[0]);
		}
	}

	seq_puts(m, "\nActive ExtIP entries:\n");
	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (!hwnat->extips[i].used)
			continue;
		rtl8196e_hw_table_read(RTL8196E_TBL_EXT_IP, i, words, 3);
		seq_printf(m, "  [%d] ext=%pI4h ref=%u asic=(0x%08x,0x%08x,0x%08x)\n",
			   i, &hwnat->extips[i].ext_ip,
			   hwnat->extips[i].refcnt, words[0], words[1], words[2]);
	}

	seq_puts(m, "\nActive offloaded flows:\n");
	list_for_each_entry(flow, &hwnat->flows, list) {
		const char *kstr = flow->kind == RTL_FLOW_SNAT ? "SNAT" : "DNAT";
		u32 w[3] = { 0, 0, 0 };

		if (flow->napt_idx >= 0)
			rtl8196e_hw_table_read(RTL8196E_TBL_L4_NAPT, flow->napt_idx, w, 3);
		seq_printf(m, "  [%d] %s %s %pI4h:%u -> %pI4h:%u nat=%pI4h:%u dmac=%pM napt=%d valid=%u age=%u idle=%lus\n",
			   flow_cnt++, kstr, flow->is_tcp ? "TCP" : "UDP",
			   &flow->src_ip, flow->src_port,
			   &flow->dst_ip, flow->dst_port,
			   &flow->nat_ip, flow->nat_port,
			   flow->dst_mac, flow->napt_idx,
			   flow->napt_idx >= 0 ? !!(w[1] & 1) : 1,
			   flow->napt_idx >= 0 ? ((w[1] >> 2) & 0x3f) : 0,
			   (jiffies - flow->last_used) / HZ);
	}
	if (flow_cnt == 0)
		seq_puts(m, "  (none)\n");

	mutex_unlock(&hwnat->lock);
	return 0;
}

void rtl8196e_hwnat_reprogram(struct rtl8196e_hwnat *hwnat)
{
	if (!hwnat)
		return;

	mutex_lock(&hwnat->lock);
	hwnat->stat_resets++;
	if (hwnat->hw_enabled)
		rtl_hwnat_hw_apply(hwnat);
	mutex_unlock(&hwnat->lock);
}

/* Can an L2 entry for @mac, in any FID, land in the row @flow uses? */
static bool rtl_flow_in_row_of(const struct rtl8196e_hwnat *hwnat,
			       const struct rtl_hwnat_flow *flow, const u8 *mac)
{
	u32 row, col;

	rtl_flow_l2_pos(hwnat, flow, &row, &col);
	row ^= mac[0] ^ mac[1] ^ mac[2] ^ mac[3] ^ mac[4] ^ mac[5];
	return row == 0x00 || row == 0x0f || row == 0xf0 || row == 0xff;
}

/*
 * The caller is about to change L2 entries: those of the hosts on @ports, or
 * the one of @mac, which may push another host out of a full row. Drop the
 * flows that use such an entry first, and keep new ones out until the unlock.
 * They stay in software until nf_flow_table offers them again.
 */
void rtl8196e_hwnat_l2_lock(struct rtl8196e_hwnat *hwnat, u32 ports,
			    const u8 *mac)
{
	struct rtl_hwnat_flow *flow, *tmp;
	u32 flow_ports;

	if (!hwnat)
		return;
	mutex_lock(&hwnat->lock);
	list_for_each_entry_safe(flow, tmp, &hwnat->flows, list) {
		if (rtl_flow_l2_ok(hwnat, flow, &flow_ports) &&
		    !(flow_ports & ports) &&
		    !(mac && rtl_flow_in_row_of(hwnat, flow, mac)))
			continue;
		rtl_remove_flow_locked(hwnat, flow);
		hwnat->stat_l2_drop++;
	}
}

void rtl8196e_hwnat_l2_unlock(struct rtl8196e_hwnat *hwnat)
{
	if (hwnat)
		mutex_unlock(&hwnat->lock);
}

/* The addresses of the WAN may have changed, see rtl_wan_ips_get(). */
static int rtl_inetaddr_event(struct notifier_block *nb, unsigned long event,
			      void *ptr)
{
	struct rtl8196e_hwnat *hwnat = container_of(nb, struct rtl8196e_hwnat,
						    inetaddr_nb);

	mutex_lock(&hwnat->lock);
	if (hwnat->netifs[RTL_NETIF_EXT].refcnt)
		rtl_flush_flows_locked(hwnat);
	mutex_unlock(&hwnat->lock);
	return NOTIFY_DONE;
}

struct rtl8196e_hwnat *rtl8196e_hwnat_init(const struct rtl8196e_hwnat_ctx *ctx)
{
	struct rtl8196e_hwnat *hwnat;

	hwnat = kzalloc(sizeof(*hwnat), GFP_KERNEL);
	if (!hwnat)
		return NULL;

	hwnat->ctx = *ctx;
	mutex_init(&hwnat->lock);
	INIT_LIST_HEAD(&hwnat->flows);
	INIT_LIST_HEAD(&hwnat->block_cb_list);
	hwnat->proc_entry = proc_create_single_data("rtl8196e_hwnat", 0444, NULL,
						    rtl_hwnat_proc_show, hwnat);
	hwnat->inetaddr_nb.notifier_call = rtl_inetaddr_event;
	register_inetaddr_notifier(&hwnat->inetaddr_nb);
	return hwnat;
}

void rtl8196e_hwnat_exit(struct rtl8196e_hwnat *hwnat)
{
	if (!hwnat)
		return;

	unregister_inetaddr_notifier(&hwnat->inetaddr_nb);
	if (hwnat->proc_entry)
		proc_remove(hwnat->proc_entry);

	mutex_lock(&hwnat->lock);
	hwnat->hw_enabled = false;
	rtl_hwnat_hw_apply(hwnat);
	mutex_unlock(&hwnat->lock);

	kfree(hwnat);
}

void rtl8196e_hwnat_set_dsa(struct rtl8196e_hwnat *hwnat,
			    const struct rtl8196e_dsa_callbacks *cbs,
			    void *dsa_priv)
{
	if (!hwnat)
		return;
	mutex_lock(&hwnat->lock);
	/* The NETIF references of a flow depend on the mode it was added in. */
	rtl_flush_flows_locked(hwnat);
	if (cbs) {
		hwnat->dsa_cbs = *cbs;
		hwnat->dsa_priv = dsa_priv;
		hwnat->dsa_active = true;
	} else {
		hwnat->dsa_active = false;
		memset(&hwnat->dsa_cbs, 0, sizeof(hwnat->dsa_cbs));
		hwnat->dsa_priv = NULL;
	}
	mutex_unlock(&hwnat->lock);
}
