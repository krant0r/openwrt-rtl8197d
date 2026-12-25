// SPDX-License-Identifier: GPL-2.0
/*
 * rtl8196e_hwnat.c - Hardware L3/L4 NAPT offload for Realtek RTL8197D
 *                    (RTL865xC switch core) via Linux 6.18 TC_SETUP_FT.
 *
 * Maps netfilter flowtable offload rules (FLOW_CLS_REPLACE / DESTROY / STATS)
 * directly to the RTL8197D ASIC tables:
 *   - NETINTERFACE (enHWRoute = 1 on LAN/WAN)
 *   - EXT_INT_IP   (WAN external NAT IPs)
 *   - NEXT_HOP     (WAN next-hop L2 MAC + egress NetIf + ExtIP index)
 *   - L3_ROUTING   (LAN/WAN /24 ARP routes + default 0.0.0.0/0 NAPT route)
 *   - ARP          (LAN/WAN peer IP -> L2 table row/col)
 *   - L4_TCP_UDP   (1024-entry 4-way Enhanced Hash1 unidirectional NAPT entries)
 */

#include <linux/bitmap.h>
#include <linux/etherdevice.h>
#include <linux/if_ether.h>
#include <linux/in.h>
#include <linux/ip.h>
#include <linux/jiffies.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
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
#define RTL_HASH_FOR_VERI	2

/* L3 Routing table process codes (RTL865xC) */
#define RTL_RT_PROC_DIRECT	1
#define RTL_RT_PROC_ARP		2
#define RTL_RT_PROC_CPU		4
#define RTL_RT_PROC_NAPT_NH	5

/* Unidirectional NAPT TCPFlag encodings for Enhanced Hash1 */
#define RTL_NAPT_FLAG_INBOUND	0x2
#define RTL_NAPT_FLAG_OUTBOUND	0x3

/* Default ASIC aging unit (~60s in differentiated units -> 0x20, max 0x3f) */
#define RTL_NAPT_AGING_MAX	0x3f
#define RTL_ARP_AGING_MAX	31

enum rtl_flow_kind {
	RTL_FLOW_ROUTE = 0,
	RTL_FLOW_SNAT,
	RTL_FLOW_DNAT,
};

struct rtl_netif_slot {
	bool used;
	u32 refcnt;
	u16 vid;
	u16 mtu;
	u8 mac[ETH_ALEN];
};

struct rtl_extip_slot {
	bool used;
	u32 refcnt;
	u32 ext_ip;	/* host byte order (same as BE on MIPS) */
	u8 nh_idx;
};

struct rtl_nh_slot {
	bool used;
	u32 refcnt;
	u8 mac[ETH_ALEN];
	u8 dst_netif;
	u8 ext_ip_idx;
	u32 l2_row;
	u32 l2_col;
};

struct rtl_route_slot {
	bool used;
	u32 ip_net;
	u32 ip_mask;
	u8 process;
	u8 netif;
	bool internal;
	u16 arp_start;
	u16 arp_end;
	u8 nh_start;
	u8 nh_num;
};

struct rtl_arp_slot {
	bool used;
	u32 refcnt;
	u32 ip;
	u8 mac[ETH_ALEN];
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
	u8 in_netif;
	u8 out_netif;
	int napt_idx;	/* -1 for pure L3 routed flow */
	int extip_idx;	/* -1 if unused */
	int nh_idx;	/* -1 if unused */
	int arp_idx;	/* -1 if unused */
	u8 last_aging;
	unsigned long last_used;
};

struct rtl8196e_hwnat {
	struct rtl8196e_hwnat_ctx ctx;
	struct mutex lock;
	bool hw_enabled;
	int bind_count;

	struct list_head flows;
	struct list_head block_cb_list;

	bool dsa_active;
	struct rtl8196e_dsa_callbacks dsa_cbs;
	void *dsa_priv;
	struct rtl_netif_slot netifs[RTL8196E_NETIF_TABLE_SIZE];

	struct rtl_extip_slot extips[RTL_EXTIP_TABLE_SIZE];
	struct rtl_nh_slot nhs[RTL_NEXTHOP_TABLE_SIZE];
	struct rtl_route_slot routes[RTL_ROUTE_TABLE_SIZE];
	struct rtl_arp_slot arps[RTL_ARP_TABLE_SIZE];
	DECLARE_BITMAP(napt_used, RTL_NAPT_TABLE_SIZE);

	/* Diagnostics */
	struct proc_dir_entry *proc_entry;
	u32 stat_add_ok;
	u32 stat_add_fail;
	u32 stat_add_unsup;
	u32 stat_del_ok;
	u32 stat_stats_calls;
	u32 stat_hw_hits;
	u32 stat_resets;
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

/* ---- Low-level ASIC table writers (big-endian RTL865xC layout) ---- */

static int rtl_asic_write_extip(u32 idx, bool valid, u32 ext_ip, u32 int_ip, u8 nh_idx)
{
	u32 words[3] = { 0, 0, 0 };

	if (idx >= RTL_EXTIP_TABLE_SIZE)
		return -EINVAL;

	if (valid) {
		words[0] = int_ip;
		words[1] = ext_ip;
		/* BE word2: reserv0[31:8], nextHop[7:3], isLocalPublic[2], isOne2One[1], valid[0] */
		words[2] = (((u32)nh_idx & 0x1f) << 3) | 0x1;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_EXT_IP, idx, words, 3);
}

static int rtl_asic_write_nexthop(u32 idx, bool valid, u32 l2_row, u32 l2_col,
				  u8 dst_netif, u8 ext_ip_idx)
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
			   (((u32)ext_ip_idx & 0xf) << 1);
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_NEXTHOP, idx, words, 1);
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

static u32 rtl_mask_to_asic(u32 mask)
{
	u32 i;

	if (!mask)
		return 0;
	for (i = 0; i < 32; i++) {
		if (mask & (1U << i))
			break;
	}
	return 31 - i;
}

static int rtl_asic_write_route(u32 idx, const struct rtl_route_slot *rt)
{
	u32 words[2] = { 0, 0 };
	u32 asic_mask;

	if (idx >= RTL_ROUTE_TABLE_SIZE)
		return -EINVAL;

	if (!rt || !rt->used)
		return rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, idx, words, 2);

	asic_mask = rtl_mask_to_asic(rt->ip_mask) & 0x1f;
	words[0] = rt->ip_net;

	if (rt->process == RTL_RT_PROC_ARP) {
		/*
		 * BE word1 (ARPEntry):
		 *   reserv0[31:29], ARPIpIdx[28:26], ARPEnd[25:20], ARPStart[19:14],
		 *   netif[13:11], isDMZ[10], internal[9], process[8:6], valid[5], IPMask[4:0]
		 */
		words[1] = (((u32)(rt->arp_end >> 3) & 0x3f) << 20) |
			   (((u32)(rt->arp_start >> 3) & 0x3f) << 14) |
			   (((u32)rt->netif & 0x7) << 11) |
			   ((rt->internal ? 1U : 0U) << 9) |
			   (((u32)rt->process & 0x7) << 6) |
			   (1U << 5) |
			   asic_mask;
	} else if (rt->process == RTL_RT_PROC_NAPT_NH) {
		u32 nh_num_enc = 0; /* 0 -> 2 entries */

		if (rt->nh_num >= 32)
			nh_num_enc = 4;
		else if (rt->nh_num >= 16)
			nh_num_enc = 3;
		else if (rt->nh_num >= 8)
			nh_num_enc = 2;
		else if (rt->nh_num >= 4)
			nh_num_enc = 1;

		/*
		 * BE word1 (NxtHopEntry):
		 *   reserv0[31:28], IPDomain[27:25], nhAlgo[24:23], nhNxt[22:18],
		 *   nhStart[17:14], nhNum[13:11], isDMZ[10], internal[9],
		 *   process[8:6], valid[5], IPMask[4:0]
		 */
		words[1] = (((u32)rt->nh_start & 0x1f) << 18) |
			   (((u32)(rt->nh_start >> 1) & 0xf) << 14) |
			   ((nh_num_enc & 0x7) << 11) |
			   ((rt->internal ? 1U : 0U) << 9) |
			   (((u32)rt->process & 0x7) << 6) |
			   (1U << 5) |
			   asic_mask;
	} else {
		/* CPU / DROP */
		words[1] = (((u32)rt->netif & 0x7) << 11) |
			   ((rt->internal ? 1U : 0U) << 9) |
			   (((u32)rt->process & 0x7) << 6) |
			   (1U << 5) |
			   asic_mask;
	}

	return rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, idx, words, 2);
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
	for (i = 0; i < RTL_ROUTE_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_L3_ROUTE, i, zero, 2);
	for (i = 0; i < RTL_ARP_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_ARP, i, zero, 1);
	for (i = 0; i < RTL_NAPT_TABLE_SIZE; i++)
		rtl8196e_hw_table_write(RTL8196E_TBL_L4_NAPT, i, zero, 3);
}

/* ---- Resource managers (caller holds hwnat->lock) ---- */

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

static int rtl_netif_get(struct rtl8196e_hwnat *hwnat, u16 vid,
			 const u8 *mac, u16 mtu)
{
	int i, free_idx = -1, ret;

	if (vid == 0 || vid >= 4096 || !mac)
		return -EINVAL;
	if (mtu < 576)
		mtu = 1500;

	for (i = 0; i < RTL8196E_NETIF_TABLE_SIZE; i++) {
		if (hwnat->netifs[i].used &&
		    hwnat->netifs[i].vid == vid &&
		    ether_addr_equal(hwnat->netifs[i].mac, mac)) {
			hwnat->netifs[i].refcnt++;
			return i;
		}
		if (!hwnat->netifs[i].used && free_idx < 0)
			free_idx = i;
	}
	if (free_idx < 0)
		return -ENOSPC;

	ret = rtl8196e_hw_netif_write(free_idx, mac, vid, mtu, true);
	if (ret)
		return ret;

	hwnat->netifs[free_idx].used = true;
	hwnat->netifs[free_idx].refcnt = 1;
	hwnat->netifs[free_idx].vid = vid;
	hwnat->netifs[free_idx].mtu = mtu;
	ether_addr_copy(hwnat->netifs[free_idx].mac, mac);
	return free_idx;
}

static void rtl_netif_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (idx < 0 || idx >= RTL8196E_NETIF_TABLE_SIZE || !hwnat->netifs[idx].used)
		return;
	if (--hwnat->netifs[idx].refcnt == 0) {
		hwnat->netifs[idx].used = false;
		rtl8196e_hw_netif_clear(idx);
	}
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

static int rtl_extip_get(struct rtl8196e_hwnat *hwnat, u32 ext_ip, u8 nh_idx)
{
	int i, free_idx = -1;

	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (hwnat->extips[i].used && hwnat->extips[i].ext_ip == ext_ip) {
			hwnat->extips[i].refcnt++;
			if (nh_idx != 0xff && hwnat->extips[i].nh_idx != nh_idx) {
				hwnat->extips[i].nh_idx = nh_idx;
				rtl_asic_write_extip(i, true, ext_ip, 0, nh_idx);
			}
			return i;
		}
		if (!hwnat->extips[i].used && free_idx < 0)
			free_idx = i;
	}

	if (free_idx < 0)
		return -ENOSPC;

	hwnat->extips[free_idx].used = true;
	hwnat->extips[free_idx].refcnt = 1;
	hwnat->extips[free_idx].ext_ip = ext_ip;
	hwnat->extips[free_idx].nh_idx = (nh_idx == 0xff) ? 0 : nh_idx;
	rtl_asic_write_extip(free_idx, true, ext_ip, 0,
			     hwnat->extips[free_idx].nh_idx);
	return free_idx;
}

static void rtl_extip_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (idx < 0 || idx >= RTL_EXTIP_TABLE_SIZE || !hwnat->extips[idx].used)
		return;
	if (--hwnat->extips[idx].refcnt == 0) {
		hwnat->extips[idx].used = false;
		rtl_asic_write_extip(idx, false, 0, 0, 0);
	}
}

/*
 * Allocate a NextHop pair (even index nh_idx and nh_idx+1) because
 * RTL865xC L3 routing NxtHopEntry minimum nhNum is 2.
 */
static int rtl_nh_get(struct rtl8196e_hwnat *hwnat, const u8 *mac,
		      u8 dst_netif, u8 ext_ip_idx, u32 l2_row, u32 l2_col)
{
	int i, free_idx = -1;

	for (i = 0; i < RTL_NEXTHOP_TABLE_SIZE; i += 2) {
		if (hwnat->nhs[i].used &&
		    hwnat->nhs[i].dst_netif == dst_netif &&
		    hwnat->nhs[i].ext_ip_idx == ext_ip_idx &&
		    ether_addr_equal(hwnat->nhs[i].mac, mac)) {
			hwnat->nhs[i].refcnt++;
			hwnat->nhs[i].l2_row = l2_row;
			hwnat->nhs[i].l2_col = l2_col;
			rtl_asic_write_nexthop(i, true, l2_row, l2_col, dst_netif, ext_ip_idx);
			rtl_asic_write_nexthop(i + 1, true, l2_row, l2_col, dst_netif, ext_ip_idx);
			return i;
		}
		if (!hwnat->nhs[i].used && free_idx < 0)
			free_idx = i;
	}

	if (free_idx < 0)
		return -ENOSPC;

	hwnat->nhs[free_idx].used = true;
	hwnat->nhs[free_idx].refcnt = 1;
	ether_addr_copy(hwnat->nhs[free_idx].mac, mac);
	hwnat->nhs[free_idx].dst_netif = dst_netif;
	hwnat->nhs[free_idx].ext_ip_idx = ext_ip_idx;
	hwnat->nhs[free_idx].l2_row = l2_row;
	hwnat->nhs[free_idx].l2_col = l2_col;
	rtl_asic_write_nexthop(free_idx, true, l2_row, l2_col, dst_netif, ext_ip_idx);
	rtl_asic_write_nexthop(free_idx + 1, true, l2_row, l2_col, dst_netif, ext_ip_idx);
	return free_idx;
}

static void rtl_nh_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (idx < 0 || idx >= RTL_NEXTHOP_TABLE_SIZE || !hwnat->nhs[idx].used)
		return;
	if (--hwnat->nhs[idx].refcnt == 0) {
		hwnat->nhs[idx].used = false;
		rtl_asic_write_nexthop(idx, false, 0, 0, 0, 0);
		if (idx + 1 < RTL_NEXTHOP_TABLE_SIZE)
			rtl_asic_write_nexthop(idx + 1, false, 0, 0, 0, 0);
	}
}

static int rtl_ensure_arp_route(struct rtl8196e_hwnat *hwnat, u32 ip,
				u8 netif, bool internal, u16 *arp_base_out)
{
	u32 net = ip & 0xffffff00U;
	u16 base = (netif == 0) ? 0 : 256;
	int i, free_idx = -1;

	/* Slots 0..6 are subnet ARP routes; slot 7 is reserved for default 0.0.0.0/0 */
	for (i = 0; i < RTL_ROUTE_TABLE_SIZE - 1; i++) {
		if (hwnat->routes[i].used &&
		    hwnat->routes[i].process == RTL_RT_PROC_ARP &&
		    hwnat->routes[i].ip_net == net &&
		    hwnat->routes[i].netif == netif) {
			if (arp_base_out)
				*arp_base_out = hwnat->routes[i].arp_start;
			return i;
		}
		if (!hwnat->routes[i].used && free_idx < 0)
			free_idx = i;
	}

	if (free_idx < 0)
		return -ENOSPC;

	hwnat->routes[free_idx].used = true;
	hwnat->routes[free_idx].ip_net = net;
	hwnat->routes[free_idx].ip_mask = 0xffffff00U;
	hwnat->routes[free_idx].process = RTL_RT_PROC_ARP;
	hwnat->routes[free_idx].netif = netif;
	hwnat->routes[free_idx].internal = internal;
	hwnat->routes[free_idx].arp_start = base;
	hwnat->routes[free_idx].arp_end = base + 255;

	rtl_asic_write_route(free_idx, &hwnat->routes[free_idx]);
	if (arp_base_out)
		*arp_base_out = base;
	return free_idx;
}

static void rtl_ensure_default_napt_route(struct rtl8196e_hwnat *hwnat, u8 nh_idx)
{
	struct rtl_route_slot *rt = &hwnat->routes[RTL_ROUTE_TABLE_SIZE - 1];

	rt->used = true;
	rt->ip_net = 0;
	rt->ip_mask = 0;
	rt->process = RTL_RT_PROC_NAPT_NH;
	rt->netif = 1;
	rt->internal = false;
	rt->nh_start = nh_idx & ~1;
	rt->nh_num = 2;

	rtl_asic_write_route(RTL_ROUTE_TABLE_SIZE - 1, rt);
}

static int rtl_arp_get(struct rtl8196e_hwnat *hwnat, u32 ip, u16 arp_base,
		       const u8 *mac, u32 l2_row, u32 l2_col)
{
	u32 idx = arp_base + (ip & 0xff);

	if (idx >= RTL_ARP_TABLE_SIZE)
		return -EINVAL;

	hwnat->arps[idx].used = true;
	hwnat->arps[idx].refcnt++;
	hwnat->arps[idx].ip = ip;
	ether_addr_copy(hwnat->arps[idx].mac, mac);
	hwnat->arps[idx].l2_row = l2_row;
	hwnat->arps[idx].l2_col = l2_col;
	rtl_asic_write_arp(idx, true, l2_row, l2_col, RTL_ARP_AGING_MAX);
	return idx;
}

static void rtl_arp_put(struct rtl8196e_hwnat *hwnat, int idx)
{
	if (idx < 0 || idx >= RTL_ARP_TABLE_SIZE || !hwnat->arps[idx].used)
		return;
	if (--hwnat->arps[idx].refcnt == 0) {
		hwnat->arps[idx].used = false;
		rtl_asic_write_arp(idx, false, 0, 0, 0);
	}
}

/* ---- Enable / Reprogram ASIC HW NAT ---- */

static void rtl_hwnat_hw_apply(struct rtl8196e_hwnat *hwnat)
{
	u32 i;
	struct rtl_hwnat_flow *flow;

	if (!hwnat->hw_enabled) {
		rtl8196e_hw_hwnat_enable(hwnat->ctx.hw, false);
		if (hwnat->dsa_active) {
			for (i = 0; i < RTL8196E_NETIF_TABLE_SIZE; i++) {
				if (hwnat->netifs[i].used)
					rtl8196e_hw_netif_set_route(i, false);
			}
		} else {
			rtl8196e_hw_netif_set_route(0, false);
			if (hwnat->ctx.wan_ndev)
				rtl8196e_hw_netif_set_route(1, false);
		}
		return;
	}

	rtl_asic_clear_all_tables();

	if (hwnat->dsa_active) {
		for (i = 0; i < RTL8196E_NETIF_TABLE_SIZE; i++) {
			if (hwnat->netifs[i].used)
				rtl8196e_hw_netif_write(i, hwnat->netifs[i].mac,
							hwnat->netifs[i].vid,
							hwnat->netifs[i].mtu,
							true);
		}
	} else {
		rtl8196e_hw_netif_set_route(0, true);
		if (hwnat->ctx.wan_ndev)
			rtl8196e_hw_netif_set_route(1, true);
	}
	rtl8196e_hw_hwnat_enable(hwnat->ctx.hw, true);

	/* Replay active software-tracked state into ASIC tables */
	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (hwnat->extips[i].used)
			rtl_asic_write_extip(i, true, hwnat->extips[i].ext_ip,
					     0, hwnat->extips[i].nh_idx);
	}
	for (i = 0; i < RTL_NEXTHOP_TABLE_SIZE; i += 2) {
		if (hwnat->nhs[i].used) {
			rtl_asic_write_nexthop(i, true, hwnat->nhs[i].l2_row,
					       hwnat->nhs[i].l2_col,
					       hwnat->nhs[i].dst_netif,
					       hwnat->nhs[i].ext_ip_idx);
			rtl_asic_write_nexthop(i + 1, true, hwnat->nhs[i].l2_row,
					       hwnat->nhs[i].l2_col,
					       hwnat->nhs[i].dst_netif,
					       hwnat->nhs[i].ext_ip_idx);
		}
	}
	for (i = 0; i < RTL_ROUTE_TABLE_SIZE; i++) {
		if (hwnat->routes[i].used)
			rtl_asic_write_route(i, &hwnat->routes[i]);
	}
	for (i = 0; i < RTL_ARP_TABLE_SIZE; i++) {
		if (hwnat->arps[i].used)
			rtl_asic_write_arp(i, true, hwnat->arps[i].l2_row,
					   hwnat->arps[i].l2_col,
					   RTL_ARP_AGING_MAX);
	}
	list_for_each_entry(flow, &hwnat->flows, list) {
		if (flow->napt_idx < 0)
			continue;
		if (flow->kind == RTL_FLOW_SNAT) {
			rtl_asic_write_napt(flow->napt_idx, true, flow->is_tcp,
					    flow->src_ip, flow->src_port,
					    flow->extip_idx,
					    flow->nat_port & 0x3ff,
					    (flow->nat_port >> 10) & 0x3f,
					    RTL_NAPT_FLAG_OUTBOUND,
					    RTL_NAPT_AGING_MAX);
		} else if (flow->kind == RTL_FLOW_DNAT) {
			u32 very = rtl_napt_hash((flow->is_tcp ? 1 : 0) | RTL_HASH_FOR_VERI,
						 flow->src_ip, flow->src_port, 0, 0);
			rtl_asic_write_napt(flow->napt_idx, true, flow->is_tcp,
					    flow->nat_ip, flow->nat_port,
					    (flow->dst_port >> 6) & 0xf,
					    very & 0x3ff,
					    flow->dst_port & 0x3f,
					    RTL_NAPT_FLAG_INBOUND,
					    RTL_NAPT_AGING_MAX);
		}
	}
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

static void rtl_remove_flow_locked(struct rtl8196e_hwnat *hwnat,
				   struct rtl_hwnat_flow *flow)
{
	if (flow->napt_idx >= 0 && flow->napt_idx < RTL_NAPT_TABLE_SIZE) {
		rtl_asic_write_napt(flow->napt_idx, false, false,
				    0, 0, 0, 0, 0, 0, 0);
		clear_bit(flow->napt_idx, hwnat->napt_used);
	}
	if (flow->arp_idx >= 0)
		rtl_arp_put(hwnat, flow->arp_idx);
	if (flow->nh_idx >= 0)
		rtl_nh_put(hwnat, flow->nh_idx);
	if (flow->extip_idx >= 0)
		rtl_extip_put(hwnat, flow->extip_idx);
	if (hwnat->dsa_active) {
		if (flow->in_netif >= 0)
			rtl_netif_put(hwnat, flow->in_netif);
		if (flow->out_netif >= 0)
			rtl_netif_put(hwnat, flow->out_netif);
	}

	list_del(&flow->list);
	kfree(flow);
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

static int rtl_flow_replace(struct rtl8196e_hwnat *hwnat,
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
	u16 push_vid = 0;
	u16 in_vid = 0, out_vid = 0;
	u8 in_port = 0, out_port = 0, out_fid = 0;
	u16 in_pvid = 0, out_pvid = 0;
	u8 in_mac[ETH_ALEN] = { 0 }, out_mac[ETH_ALEN] = { 0 };
	u16 in_mtu = 1500, out_mtu = 1500;
	int in_netif = -1, out_netif = -1;
	bool dsa_mode = hwnat->dsa_active;
	u64 allowed_keys;
	u32 l2_row = 0, l2_col = 0;
	int i, ret;

	if (dsa_mode) {
		struct flow_match_meta meta;

		if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META))
			return -EOPNOTSUPP;
		flow_rule_match_meta(rule, &meta);
		if (!meta.mask->ingress_ifindex)
			return -EOPNOTSUPP;
		if (!hwnat->dsa_cbs.resolve_port ||
		    hwnat->dsa_cbs.resolve_port(hwnat->dsa_priv,
						meta.key->ingress_ifindex,
						&in_port, &in_pvid))
			return -EOPNOTSUPP;
	} else {
		in_netif = rtl_dev_to_netif(hwnat, in_dev);
		if (in_netif < 0)
			return -EOPNOTSUPP;

		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META)) {
			struct flow_match_meta meta;

			flow_rule_match_meta(rule, &meta);
			if (meta.mask->ingress_ifindex &&
			    meta.key->ingress_ifindex != in_dev->ifindex)
				return -EOPNOTSUPP;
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

	if (dissector->used_keys & ~allowed_keys) {
		hwnat->stat_add_unsup++;
		return -EOPNOTSUPP;
	}

	if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_IPV4_ADDRS) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS)) {
		hwnat->stat_add_unsup++;
		return -EOPNOTSUPP;
	}

	flow_rule_match_basic(rule, &basic);
	if (basic.key->n_proto != htons(ETH_P_IP) ||
	    (basic.key->ip_proto != IPPROTO_TCP &&
	     basic.key->ip_proto != IPPROTO_UDP)) {
		hwnat->stat_add_unsup++;
		return -EOPNOTSUPP;
	}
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
			if (!dsa_mode) {
				hwnat->stat_add_unsup++;
				return -EOPNOTSUPP;
			}
			break;
		case FLOW_ACTION_VLAN_PUSH:
			if (!dsa_mode) {
				hwnat->stat_add_unsup++;
				return -EOPNOTSUPP;
			}
			has_vlan_push = true;
			push_vid = act->vlan.vid;
			break;
		case FLOW_ACTION_PPPOE_PUSH:
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		default:
			break;
		}
	}

	if (!out_dev || !has_dmac || (has_snat && has_dnat)) {
		hwnat->stat_add_unsup++;
		return -EOPNOTSUPP;
	}

	if (dsa_mode) {
		if (hwnat->dsa_cbs.resolve_port(hwnat->dsa_priv,
						out_dev->ifindex,
						&out_port, &out_pvid)) {
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		}
		out_vid = has_vlan_push ? push_vid : out_pvid;
		if (!in_vid || !out_vid || in_vid == out_vid) {
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		}
		if (!hwnat->dsa_cbs.resolve_vlan_fid ||
		    hwnat->dsa_cbs.resolve_vlan_fid(hwnat->dsa_priv, out_vid, &out_fid)) {
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		}
		if (!hwnat->dsa_cbs.get_router_mac ||
		    hwnat->dsa_cbs.get_router_mac(hwnat->dsa_priv, in_port, in_vid,
						  in_mac, &in_mtu) ||
		    hwnat->dsa_cbs.get_router_mac(hwnat->dsa_priv, out_port, out_vid,
						  out_mac, &out_mtu)) {
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		}
	} else {
		out_netif = rtl_dev_to_netif(hwnat, out_dev);
		if (out_netif < 0) {
			hwnat->stat_add_unsup++;
			return -EOPNOTSUPP;
		}
	}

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

	mutex_lock(&hwnat->lock);

	existing = rtl_find_flow(hwnat, cls->cookie);
	if (existing)
		rtl_remove_flow_locked(hwnat, existing);

	if (dsa_mode) {
		in_netif = rtl_netif_get(hwnat, in_vid, in_mac, in_mtu);
		if (in_netif < 0) {
			hwnat->stat_add_fail++;
			mutex_unlock(&hwnat->lock);
			return in_netif;
		}
		out_netif = rtl_netif_get(hwnat, out_vid, out_mac, out_mtu);
		if (out_netif < 0) {
			rtl_netif_put(hwnat, in_netif);
			hwnat->stat_add_fail++;
			mutex_unlock(&hwnat->lock);
			return out_netif;
		}
		if (in_vid == in_pvid)
			rtl8196e_hw_set_port_netif(in_port, in_netif);
		if (out_vid == out_pvid)
			rtl8196e_hw_set_port_netif(out_port, out_netif);

		ret = rtl_resolve_l2_port(hwnat, dst_mac, out_fid,
					  BIT(out_port), &l2_row, &l2_col);
	} else {
		ret = rtl_resolve_l2(hwnat, dst_mac, out_netif, &l2_row, &l2_col);
	}
	if (ret) {
		if (dsa_mode) {
			rtl_netif_put(hwnat, in_netif);
			rtl_netif_put(hwnat, out_netif);
		}
		hwnat->stat_add_fail++;
		mutex_unlock(&hwnat->lock);
		return ret;
	}

	flow = kzalloc(sizeof(*flow), GFP_KERNEL);
	if (!flow) {
		if (dsa_mode) {
			rtl_netif_put(hwnat, in_netif);
			rtl_netif_put(hwnat, out_netif);
		}
		hwnat->stat_add_fail++;
		mutex_unlock(&hwnat->lock);
		return -ENOMEM;
	}

	flow->cookie = cls->cookie;
	flow->is_tcp = is_tcp;
	flow->src_ip = src_ip;
	flow->dst_ip = dst_ip;
	flow->src_port = src_port;
	flow->dst_port = dst_port;
	ether_addr_copy(flow->dst_mac, dst_mac);
	flow->in_netif = in_netif;
	flow->out_netif = out_netif;
	flow->napt_idx = -1;
	flow->extip_idx = -1;
	flow->nh_idx = -1;
	flow->arp_idx = -1;
	flow->last_aging = RTL_NAPT_AGING_MAX;
	flow->last_used = jiffies;

	if (has_snat && (dsa_mode ? (in_netif != out_netif) : (in_netif == 0 && out_netif == 1))) {
		u32 hash, slot = 0;
		int k, ipidx, nh_idx;

		flow->kind = RTL_FLOW_SNAT;
		flow->nat_ip = nat_src_ip;
		flow->nat_port = nat_src_port;

		rtl_ensure_arp_route(hwnat, src_ip, in_netif, true, NULL);

		ipidx = rtl_extip_get(hwnat, nat_src_ip, 0xff);
		if (ipidx < 0) {
			ret = ipidx;
			goto err_flow;
		}
		flow->extip_idx = ipidx;

		nh_idx = rtl_nh_get(hwnat, dst_mac, out_netif, ipidx, l2_row, l2_col);
		if (nh_idx < 0) {
			ret = nh_idx;
			goto err_flow;
		}
		flow->nh_idx = nh_idx;

		hwnat->extips[ipidx].nh_idx = nh_idx;
		rtl_asic_write_extip(ipidx, true, nat_src_ip, 0, nh_idx);
		rtl_ensure_default_napt_route(hwnat, nh_idx);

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

		ret = rtl_asic_write_napt(slot, true, is_tcp,
					  src_ip, src_port,
					  ipidx,
					  nat_src_port & 0x3ff,
					  (nat_src_port >> 10) & 0x3f,
					  RTL_NAPT_FLAG_OUTBOUND,
					  RTL_NAPT_AGING_MAX);
		if (ret)
			goto err_flow;

		set_bit(slot, hwnat->napt_used);
		flow->napt_idx = slot;
	} else if (has_dnat && (dsa_mode ? (in_netif != out_netif) : (in_netif == 1 && out_netif == 0))) {
		u32 in_idx, very;
		u16 arp_base = 0;
		int ipidx, arp_idx;

		flow->kind = RTL_FLOW_DNAT;
		flow->nat_ip = nat_dst_ip;
		flow->nat_port = nat_dst_port;

		ret = rtl_ensure_arp_route(hwnat, nat_dst_ip, out_netif, true, &arp_base);
		if (ret < 0)
			goto err_flow;

		arp_idx = rtl_arp_get(hwnat, nat_dst_ip, arp_base,
				      dst_mac, l2_row, l2_col);
		if (arp_idx < 0) {
			ret = arp_idx;
			goto err_flow;
		}
		flow->arp_idx = arp_idx;

		ipidx = rtl_extip_get(hwnat, dst_ip, 0xff);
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

		very = rtl_napt_hash((is_tcp ? 1 : 0) | RTL_HASH_FOR_VERI,
				     src_ip, src_port, 0, 0);
		ret = rtl_asic_write_napt(in_idx, true, is_tcp,
					  nat_dst_ip, nat_dst_port,
					  (dst_port >> 6) & 0xf,
					  very & 0x3ff,
					  dst_port & 0x3f,
					  RTL_NAPT_FLAG_INBOUND,
					  RTL_NAPT_AGING_MAX);
		if (ret)
			goto err_flow;

		set_bit(in_idx, hwnat->napt_used);
		flow->napt_idx = in_idx;
	} else if (!has_snat && !has_dnat && in_netif != out_netif) {
		u16 arp_base = 0;
		int arp_idx;

		flow->kind = RTL_FLOW_ROUTE;
		ret = rtl_ensure_arp_route(hwnat, dst_ip, out_netif,
					   dsa_mode ? true : (out_netif == 0),
					   &arp_base);
		if (ret < 0)
			goto err_flow;

		arp_idx = rtl_arp_get(hwnat, dst_ip, arp_base,
				      dst_mac, l2_row, l2_col);
		if (arp_idx < 0) {
			ret = arp_idx;
			goto err_flow;
		}
		flow->arp_idx = arp_idx;
	} else {
		ret = -EOPNOTSUPP;
		goto err_flow;
	}

	list_add_tail(&flow->list, &hwnat->flows);
	hwnat->stat_add_ok++;
	mutex_unlock(&hwnat->lock);
	return 0;

err_flow:
	if (flow->arp_idx >= 0)
		rtl_arp_put(hwnat, flow->arp_idx);
	if (flow->nh_idx >= 0)
		rtl_nh_put(hwnat, flow->nh_idx);
	if (flow->extip_idx >= 0)
		rtl_extip_put(hwnat, flow->extip_idx);
	if (dsa_mode) {
		rtl_netif_put(hwnat, in_netif);
		rtl_netif_put(hwnat, out_netif);
	}
	kfree(flow);
	if (ret == -EOPNOTSUPP)
		hwnat->stat_add_unsup++;
	else
		hwnat->stat_add_fail++;
	mutex_unlock(&hwnat->lock);
	return ret;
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
	u32 words[3];
	u8 aging;
	bool valid;

	mutex_lock(&hwnat->lock);
	flow = rtl_find_flow(hwnat, cls->cookie);
	if (!flow || (!hwnat->dsa_active && flow->in_netif != in_netif)) {
		mutex_unlock(&hwnat->lock);
		return -ENOENT;
	}
	hwnat->stat_stats_calls++;

	if (flow->napt_idx >= 0) {
		if (!rtl8196e_hw_table_read(RTL8196E_TBL_L4_NAPT,
					    flow->napt_idx, words, 3)) {
			valid = !!(words[1] & 0x1);
			aging = (words[1] >> 2) & 0x3f;
			/*
			 * ASIC decrements agingTime on idle and reloads it on
			 * hardware packet hit. If valid and aging stayed >= last
			 * observed value (or near max), report activity so
			 * netfilter conntrack keeps the offloaded flow alive.
			 */
			if (valid && aging >= flow->last_aging && aging > 0) {
				flow->last_used = jiffies;
				hwnat->stat_hw_hits++;
				flow_stats_update(&cls->stats, 0, 1, 0,
						  flow->last_used,
						  FLOW_ACTION_HW_STATS_DELAYED);
			}
			flow->last_aging = aging;
		}
	} else if (flow->arp_idx >= 0) {
		/* Pure L3 routed flow: check ARP entry aging */
		if (!rtl8196e_hw_table_read(RTL8196E_TBL_ARP,
					    flow->arp_idx, words, 1)) {
			valid = !!(words[0] & 0x1);
			aging = (words[0] >> 11) & 0x1f;
			if (valid && aging > 0) {
				flow->last_used = jiffies;
				hwnat->stat_hw_hits++;
				flow_stats_update(&cls->stats, 0, 1, 0,
						  flow->last_used,
						  FLOW_ACTION_HW_STATS_DELAYED);
			}
		}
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

	if (!tc_can_offload(bp->dev))
		return -EOPNOTSUPP;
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
				struct rtl_hwnat_flow *flow, *tmp;

				list_for_each_entry_safe(flow, tmp, &hwnat->flows, list)
					rtl_remove_flow_locked(hwnat, flow);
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
	seq_printf(m, "  add_ok=%u add_fail=%u add_unsup=%u del_ok=%u stats=%u hw_hits=%u resets=%u\n",
		   hwnat->stat_add_ok, hwnat->stat_add_fail,
		   hwnat->stat_add_unsup, hwnat->stat_del_ok,
		   hwnat->stat_stats_calls, hwnat->stat_hw_hits,
		   hwnat->stat_resets);

	seq_puts(m, "\nNETIF table:\n");
	for (i = 0; i < 2; i++) {
		if (!rtl8196e_hw_table_read(RTL8196E_TBL_NETIF, i, words, 4))
			seq_printf(m, "  [%d] w0=0x%08x w1=0x%08x (enHWRoute=%u) w2=0x%08x w3=0x%08x\n",
				   i, words[0], words[1], !!(words[1] & NETIF_EN_HW_ROUTE),
				   words[2], words[3]);
	}

	seq_puts(m, "\nActive L3 routes:\n");
	for (i = 0; i < RTL_ROUTE_TABLE_SIZE; i++) {
		if (!hwnat->routes[i].used)
			continue;
		rtl8196e_hw_table_read(RTL8196E_TBL_L3_ROUTE, i, words, 2);
		seq_printf(m, "  [%d] %pI4h/%pI4h proc=%u netif=%u int=%u asic=(0x%08x,0x%08x)\n",
			   i, &hwnat->routes[i].ip_net, &hwnat->routes[i].ip_mask,
			   hwnat->routes[i].process, hwnat->routes[i].netif,
			   hwnat->routes[i].internal, words[0], words[1]);
	}

	seq_puts(m, "\nActive ExtIP entries:\n");
	for (i = 0; i < RTL_EXTIP_TABLE_SIZE; i++) {
		if (!hwnat->extips[i].used)
			continue;
		rtl8196e_hw_table_read(RTL8196E_TBL_EXT_IP, i, words, 3);
		seq_printf(m, "  [%d] ext=%pI4h nh=%u ref=%u asic=(0x%08x,0x%08x,0x%08x)\n",
			   i, &hwnat->extips[i].ext_ip, hwnat->extips[i].nh_idx,
			   hwnat->extips[i].refcnt, words[0], words[1], words[2]);
	}

	seq_puts(m, "\nActive offloaded flows:\n");
	list_for_each_entry(flow, &hwnat->flows, list) {
		const char *kstr = flow->kind == RTL_FLOW_SNAT ? "SNAT" :
				   flow->kind == RTL_FLOW_DNAT ? "DNAT" : "ROUTE";
		u32 w[3] = { 0, 0, 0 };

		if (flow->napt_idx >= 0)
			rtl8196e_hw_table_read(RTL8196E_TBL_L4_NAPT, flow->napt_idx, w, 3);
		seq_printf(m, "  [%d] %s %s %pI4h:%u -> %pI4h:%u nat=%pI4h:%u dmac=%pM napt=%d valid=%u age=%u\n",
			   flow_cnt++, kstr, flow->is_tcp ? "TCP" : "UDP",
			   &flow->src_ip, flow->src_port,
			   &flow->dst_ip, flow->dst_port,
			   &flow->nat_ip, flow->nat_port,
			   flow->dst_mac, flow->napt_idx,
			   flow->napt_idx >= 0 ? !!(w[1] & 1) : 1,
			   flow->napt_idx >= 0 ? ((w[1] >> 2) & 0x3f) : 0);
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
	return hwnat;
}

void rtl8196e_hwnat_exit(struct rtl8196e_hwnat *hwnat)
{
	struct rtl_hwnat_flow *flow, *tmp;

	if (!hwnat)
		return;

	if (hwnat->proc_entry)
		proc_remove(hwnat->proc_entry);

	mutex_lock(&hwnat->lock);
	list_for_each_entry_safe(flow, tmp, &hwnat->flows, list)
		rtl_remove_flow_locked(hwnat, flow);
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
