// SPDX-License-Identifier: GPL-2.0
/*
 * rtl8196e_dsa.c - Linux DSA switch driver for Realtek RTL8197D / RTL8196E
 *                  built-in 5-port L2/L3/L4 switch ASIC (RTL865xC family).
 *
 * Ports:
 *   0..4 : Built-in 10/100 PHY ports (0=wan, 1..4=lan1..lan4 on Smart Box)
 *   5    : Internal CPU port (bit 5 in VLAN/L2 masks, MAC reg port 6)
 *
 * ASIC limits enforced cleanly:
 *   - 16 active VLAN entries (returns -ENOSPC on 17th)
 *   - 4 FDB filtering databases (FID 0 standalone/WAN, FID 1..3 bridge IVL/SVL)
 *   - 1024 L2 FDB entries (256 rows x 4 ways)
 */
#include <linux/etherdevice.h>
#include <linux/ethtool.h>
#include <net/switchdev.h>
#include <net/flow_offload.h>
#include <net/pkt_cls.h>
#include <net/pkt_sched.h>
#include <linux/if_bridge.h>
#include <linux/if_vlan.h>
#include <linux/mdio.h>
#include <linux/mii.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_mdio.h>
#include <linux/phylink.h>
#include <linux/platform_device.h>
#include <net/dsa.h>

#include "rtl8196e_regs.h"
#include "rtl8196e_hw.h"
#include "rtl8196e_dsa_api.h"

#define RTL8196E_DSA_NUM_PORTS		6 /* 0..4 user PHYs, 5 CPU */
#define RTL8196E_DSA_CPU_PORT		5
#define RTL8196E_DSA_PHY_PORTS		0x1fU /* port mask, also the VCR0 ingress filter bits */
#define RTL8196E_DSA_STANDALONE_VID(p)	(4090 + (p)) /* 4090..4094 */
#define RTL8196E_DSA_MAX_BRIDGES	3 /* bridge numbers 1..3 */
#define RTL8196E_DSA_BRIDGE_VID(n)	(4089 - ((n) & 0x7)) /* 4086..4088 */
#define RTL8196E_DSA_DROP_PVID		4095 /* Not in VLAN table -> drop untagged */

#define RTL8196E_DSA_MAX_SW_VLANS	64
#define RTL8196E_DSA_MAX_HOST_FDBS	32
#define RTL8196E_DSA_MAX_STATIC_FDBS	64
#define RTL8196E_DSA_MAX_MDBS		32
#define RTL8196E_DSA_NO_FID		0xff

struct rtl8196e_sw_vlan {
	bool used;
	u16 vid;
	u8 member_ports; /* bitmask of ports 0..4 */
	u8 untag_ports;  /* bitmask of ports 0..4 */
};

struct rtl8196e_hw_vlan {
	u16 vid;
	u8 fid;
	u32 member_ports;
	u32 untag_ports;
};

struct rtl8196e_fdb_entry {
	bool used;
	u8 mac[ETH_ALEN];
	u16 vid;
	u8 port;
};

struct rtl8196e_mdb_entry {
	bool used;
	u8 mac[ETH_ALEN];
	u16 vid;
	u8 fid;		/* RTL8196E_DSA_NO_FID while not in the L2 table */
	u32 portmask;
};

/* get_stats64 sources, in the order of rtl8196e_dsa_ctr_off[] */
enum {
	CTR_RX_BYTES, CTR_TX_BYTES,
	CTR_RX_UCAST, CTR_RX_MCAST, CTR_RX_BCAST,
	CTR_TX_UCAST, CTR_TX_MCAST, CTR_TX_BCAST,
	CTR_RX_FCS, CTR_RX_SYMBOL, CTR_RX_DROPS, CTR_RX_DISCARDS,
	CTR_TX_DISCARDS, CTR_TX_COLLISIONS,
	CTR_COUNT
};

struct rtl8196e_dsa_ctr {
	u64 total;
	u64 last;	/* ASIC value at the previous read */
};

struct rtl8196e_dsa_priv {
	struct device *dev;
	struct dsa_switch *ds;
	struct net_device *conduit;
	struct rtl8196e_hw *hw;
	struct mii_bus *bus;
	struct mutex lock;

	/* Per-port state (ports 0..4) */
	bool in_bridge[RTL8196E_NUM_PHY_PORTS];
	unsigned int bridge_num[RTL8196E_NUM_PHY_PORTS];
	bool vlan_filtering[RTL8196E_NUM_PHY_PORTS];
	u16 port_sw_pvid[RTL8196E_NUM_PHY_PORTS];
	u16 port_hw_pvid[RTL8196E_NUM_PHY_PORTS];
	u8 stp_state[RTL8196E_NUM_PHY_PORTS];
	bool port_enabled[RTL8196E_NUM_PHY_PORTS];

	/* Software VLAN table (persisted even while vlan_filtering == 0) */
	struct rtl8196e_sw_vlan sw_vlans[RTL8196E_DSA_MAX_SW_VLANS];

	/* Currently programmed ASIC VLAN slots (0..15) */
	struct rtl8196e_hw_vlan hw_vlans[RTL8196E_VLAN_TABLE_SIZE];
	unsigned int hw_vlan_count;

	/* Tracked host (toCPU) and static user FDB entries for replay on reset */
	struct rtl8196e_fdb_entry host_fdbs[RTL8196E_DSA_MAX_HOST_FDBS];
	struct rtl8196e_fdb_entry static_fdbs[RTL8196E_DSA_MAX_STATIC_FDBS];

	/* Port mirroring (PMCR): one monitor port, RX/TX source masks. */
	u8 mirror_to;
	bool mirror_active;
	u32 mirror_rx;
	u32 mirror_tx;

	/* Hardware MDB groups programmed into the L2 table. */
	struct rtl8196e_mdb_entry mdbs[RTL8196E_DSA_MAX_MDBS];

	/* Ingress policer units (16 kbps) and storm-control state. */
	u16 policer_units[RTL8196E_NUM_PHY_PORTS];
	/* Egress shaper units (64 kbps, 0 = off) and the TBF qdisc that set them. */
	u16 shaper_units[RTL8196E_NUM_PHY_PORTS];
	u32 shaper_handle[RTL8196E_NUM_PHY_PORTS];
	u8 storm_bcast;
	u8 storm_mcast;
	u8 storm_percent;

	spinlock_t stats_lock; /* ctr, get_stats64 cannot sleep */
	struct rtl8196e_dsa_ctr ctr[RTL8196E_NUM_PHY_PORTS][CTR_COUNT];

	bool eee_enabled[RTL8196E_NUM_PHY_PORTS];
	u8 pause_bits[RTL8196E_NUM_PHY_PORTS];
};

static const u8 rtl8196e_fid_hash[4] = { 0x00, 0x0f, 0xf0, 0xff };

/*
 * priv->lock for operations that change L2 entries or VLANs. NAT flows keep
 * the VID and FID they started with, so a VLAN change drops all of them. The
 * conduit's lock is the outer one: it is held when rtl8196e_dsa_cbs are called.
 */
static void rtl8196e_dsa_lock_l2(struct rtl8196e_dsa_priv *priv, u32 ports,
				 const u8 *mac)
{
	rtl8196e_dsa_l2_lock(priv->conduit, ports, mac);
	mutex_lock(&priv->lock);
}

static void rtl8196e_dsa_unlock_l2(struct rtl8196e_dsa_priv *priv)
{
	mutex_unlock(&priv->lock);
	rtl8196e_dsa_l2_unlock(priv->conduit);
}

/* ---- Internal VLAN / FID / FDB helpers (caller holds priv->lock) ---- */

static int rtl8196e_dsa_vid_to_fid_locked(struct rtl8196e_dsa_priv *priv,
					  u16 vid, u8 *fid_out)
{
	unsigned int i;

	for (i = 0; i < priv->hw_vlan_count; i++) {
		if (priv->hw_vlans[i].vid == vid) {
			if (fid_out)
				*fid_out = priv->hw_vlans[i].fid;
			return 0;
		}
	}
	return -ENOENT;
}

/*
 * (Re)write one multicast group into the FID its VLAN has now. A group with no
 * user port, or in a VLAN that is not active, stays out of the table.
 */
static int rtl8196e_dsa_mdb_program_locked(struct rtl8196e_dsa_priv *priv,
					   struct rtl8196e_mdb_entry *e)
{
	u32 users = e->portmask & RTL8196E_DSA_PHY_PORTS;
	u8 fid = RTL8196E_DSA_NO_FID;
	u16 vid = e->vid;

	if (users) {
		if (!vid)
			vid = priv->port_hw_pvid[__ffs(users)];
		rtl8196e_dsa_vid_to_fid_locked(priv, vid, &fid);
	}
	if (e->fid != RTL8196E_DSA_NO_FID && e->fid != fid)
		rtl8196e_hw_l2_del_entry(e->mac, e->fid);
	e->fid = fid;
	if (fid == RTL8196E_DSA_NO_FID)
		return 0;
	return rtl8196e_hw_l2_add_entry(e->mac, fid, e->portmask, true, false,
					NULL, NULL);
}

static void rtl8196e_dsa_program_host_macs_locked(struct rtl8196e_dsa_priv *priv)
{
	static const u8 bcast[ETH_ALEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	unsigned int i, fid;
	int p;

	/* Broadcast toCPU + flood (ASIC masks flood by ingress VLAN member_ports) */
	for (fid = 0; fid < 4; fid++)
		rtl8196e_hw_l2_add_entry(bcast, fid, 0x1f, true, true, NULL, NULL);

	/* Unicast host entries carry no ports: toCPU alone delivers the frame,
	 * port bits on top would copy it to those ports as well.
	 */
	/* Conduit MAC in all FIDs */
	if (priv->conduit && is_valid_ether_addr(priv->conduit->dev_addr)) {
		for (fid = 0; fid < 4; fid++)
			rtl8196e_hw_l2_add_entry(priv->conduit->dev_addr, fid,
						 0, true, true, NULL, NULL);
	}

	/* Each user port MAC and bridge MAC in all FIDs */
	if (priv->ds) {
		for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
			struct dsa_port *dp = dsa_to_port(priv->ds, p);
			struct net_device *br;

			if (!dp || !dp->user)
				continue;
			if (is_valid_ether_addr(dp->user->dev_addr)) {
				for (fid = 0; fid < 4; fid++)
					rtl8196e_hw_l2_add_entry(dp->user->dev_addr,
								 fid, 0, true,
								 true, NULL, NULL);
			}
			br = dsa_port_bridge_dev_get(dp);
			if (br && is_valid_ether_addr(br->dev_addr)) {
				for (fid = 0; fid < 4; fid++)
					rtl8196e_hw_l2_add_entry(br->dev_addr,
								 fid, 0, true,
								 true, NULL, NULL);
			}
		}
	}

	/* Explicitly requested host (CPU-port) FDBs */
	for (i = 0; i < RTL8196E_DSA_MAX_HOST_FDBS; i++) {
		u8 f;

		if (!priv->host_fdbs[i].used)
			continue;
		if (priv->host_fdbs[i].vid == 0) {
			for (fid = 0; fid < 4; fid++)
				rtl8196e_hw_l2_add_entry(priv->host_fdbs[i].mac,
							 fid, 0, true, true,
							 NULL, NULL);
		} else if (rtl8196e_dsa_vid_to_fid_locked(priv,
							  priv->host_fdbs[i].vid,
							  &f) == 0) {
			rtl8196e_hw_l2_add_entry(priv->host_fdbs[i].mac, f,
						 0, true, true, NULL, NULL);
		}
	}

	/* Static user-port FDBs */
	for (i = 0; i < RTL8196E_DSA_MAX_STATIC_FDBS; i++) {
		u8 f = 0;
		u16 v;

		if (!priv->static_fdbs[i].used)
			continue;
		v = priv->static_fdbs[i].vid;
		if (v == 0)
			v = priv->port_hw_pvid[priv->static_fdbs[i].port];
		if (rtl8196e_dsa_vid_to_fid_locked(priv, v, &f) == 0)
			rtl8196e_hw_l2_add_entry(priv->static_fdbs[i].mac, f,
						 BIT(priv->static_fdbs[i].port),
						 true, false, NULL, NULL);
	}
}

/*
 * FID for an 802.1Q VLAN of a bridge. Keep the FID of a VLAN that is already
 * active, or addresses learned in it are lost to a VLAN moving in. A new VLAN
 * takes the FID used least, so sharing starts only when all three are taken.
 */
static u8 rtl8196e_dsa_vlan_fid(struct rtl8196e_dsa_priv *priv, u16 vid,
				const struct rtl8196e_hw_vlan *plan,
				unsigned int count)
{
	u8 fid, best = 1, users[4] = { 0 };
	unsigned int i;

	if (!rtl8196e_dsa_vid_to_fid_locked(priv, vid, &fid) && fid)
		return fid;

	for (i = 0; i < priv->hw_vlan_count; i++)
		if (priv->hw_vlans[i].vid < RTL8196E_DSA_RSVD_VID_BASE)
			users[priv->hw_vlans[i].fid]++;
	for (i = 0; i < count; i++)
		if (plan[i].vid >= RTL8196E_DSA_RSVD_VID_BASE ||
		    rtl8196e_dsa_vid_to_fid_locked(priv, plan[i].vid, NULL))
			users[plan[i].fid]++;
	for (fid = 2; fid < 4; fid++)
		if (users[fid] < users[best])
			best = fid;
	return best;
}

/* Forwarding domain of @port: its bridge, or the port itself if standalone. */
static unsigned int rtl8196e_dsa_domain(struct rtl8196e_dsa_priv *priv, int port)
{
	return priv->in_bridge[port] ? 0x100 + priv->bridge_num[port] : port;
}

static int rtl8196e_dsa_sync_vlans_locked(struct rtl8196e_dsa_priv *priv,
					  struct netlink_ext_ack *extack)
{
	struct rtl8196e_hw_vlan plan[RTL8196E_VLAN_TABLE_SIZE];
	unsigned int count = 0;
	u16 new_pvid[RTL8196E_NUM_PHY_PORTS] = { 0 };
	bool vlan_aware = false;
	u32 vcr0;
	u8 br_seen_mask = 0;
	unsigned int i;
	int p;

	/* 1. Standalone ports: 1 reserved VLAN per standalone port (freed on bridge join) */
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		if (!priv->in_bridge[p]) {
			if (count >= RTL8196E_VLAN_TABLE_SIZE) {
				if (extack)
					NL_SET_ERR_MSG_MOD(extack,
							   "RTL8197D ASIC supports max 16 active VLANs");
				return -ENOSPC;
			}
			plan[count].vid = RTL8196E_DSA_STANDALONE_VID(p);
			plan[count].fid = 0;
			plan[count].member_ports = BIT(p) | BIT(RTL8196E_DSA_CPU_PORT);
			plan[count].untag_ports = BIT(p) | BIT(RTL8196E_DSA_CPU_PORT);
			count++;

			new_pvid[p] = RTL8196E_DSA_STANDALONE_VID(p);
		}
	}

	/* 2. Non-filtering bridges: 1 shared VLAN per bridge */
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		unsigned int bnum;
		u8 bmask = 0;
		u16 bvid;
		int q;

		if (!priv->in_bridge[p] || priv->vlan_filtering[p])
			continue;
		bnum = priv->bridge_num[p];
		if (br_seen_mask & BIT(bnum & 7))
			continue;
		br_seen_mask |= BIT(bnum & 7);

		for (q = 0; q < RTL8196E_NUM_PHY_PORTS; q++) {
			if (priv->in_bridge[q] && !priv->vlan_filtering[q] &&
			    priv->bridge_num[q] == bnum)
				bmask |= BIT(q);
		}
		if (!bmask)
			continue;

		if (count >= RTL8196E_VLAN_TABLE_SIZE) {
			if (extack)
				NL_SET_ERR_MSG_MOD(extack,
						   "RTL8197D ASIC supports max 16 active VLANs");
			return -ENOSPC;
		}
		bvid = RTL8196E_DSA_BRIDGE_VID(bnum);
		plan[count].vid = bvid;
		plan[count].fid = 1 + (bnum % 3);
		plan[count].member_ports = bmask | BIT(RTL8196E_DSA_CPU_PORT);
		plan[count].untag_ports = bmask | BIT(RTL8196E_DSA_CPU_PORT);
		count++;

		for (q = 0; q < RTL8196E_NUM_PHY_PORTS; q++) {
			if (bmask & BIT(q))
				new_pvid[q] = bvid;
		}
	}

	/* 3. Software-configured VLANs (active on filtering bridges + standalone 802.1Q) */
	for (i = 0; i < RTL8196E_DSA_MAX_SW_VLANS; i++) {
		struct rtl8196e_sw_vlan *sv = &priv->sw_vlans[i];
		u8 active_mem = 0, active_untag = 0;
		bool has_bridge_port = false;

		if (!sv->used || !sv->member_ports)
			continue;

		for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
			if (!(sv->member_ports & BIT(p)))
				continue;
			if (!priv->in_bridge[p]) {
				/* Standalone port with 802.1Q upper (e.g. wan.20) */
				active_mem |= BIT(p);
				if (sv->untag_ports & BIT(p))
					active_untag |= BIT(p);
			} else if (priv->vlan_filtering[p]) {
				active_mem |= BIT(p);
				has_bridge_port = true;
				if (sv->untag_ports & BIT(p))
					active_untag |= BIT(p);
			}
		}

		if (!active_mem)
			continue;

		/* The VLAN table is keyed by VID alone, so one VID cannot serve
		 * two bridges, or a bridge and a standalone port (wan.20 and
		 * VLAN 20 of br-lan), without joining them in hardware.
		 */
		for (p = __ffs(active_mem) + 1; p < RTL8196E_NUM_PHY_PORTS; p++) {
			if (!(active_mem & BIT(p)) ||
			    rtl8196e_dsa_domain(priv, p) ==
			    rtl8196e_dsa_domain(priv, __ffs(active_mem)))
				continue;
			if (extack)
				NL_SET_ERR_MSG_MOD(extack,
						   "VID already used by another bridge or standalone port");
			return -EBUSY;
		}

		if (count >= RTL8196E_VLAN_TABLE_SIZE) {
			if (extack)
				NL_SET_ERR_MSG_MOD(extack,
						   "RTL8197D ASIC supports max 16 active VLANs");
			return -ENOSPC;
		}

		vlan_aware = true;
		plan[count].vid = sv->vid;
		if (has_bridge_port) {
			plan[count].fid = rtl8196e_dsa_vlan_fid(priv, sv->vid,
								plan, count);
		} else {
			plan[count].fid = 0;
		}
		plan[count].member_ports = active_mem | BIT(RTL8196E_DSA_CPU_PORT);
		/* CPU port (bit 5) always tagged for VLAN-aware entries */
		plan[count].untag_ports = active_untag & ~BIT(RTL8196E_DSA_CPU_PORT);
		count++;
	}

	/* 4. PVID for VLAN-filtering bridge ports */
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		if (priv->in_bridge[p] && priv->vlan_filtering[p]) {
			vlan_aware = true;
			new_pvid[p] = priv->port_sw_pvid[p] ?
				      priv->port_sw_pvid[p] : RTL8196E_DSA_DROP_PVID;
		}
	}

	/*
	 * An 802.1Q tag selects the VLAN, so without a check a host on wan could
	 * send a frame tagged with the VID of a LAN bridge and enter the LAN.
	 * While no 802.1Q VLAN is configured the ASIC ignores the VID of tagged
	 * frames and uses the PVID; otherwise ingress filtering is on for all
	 * ports, including standalone ones and those of VLAN-unaware bridges.
	 * The new protection is set before the tables change, the old one is
	 * lifted after.
	 */
	vcr0 = rtl8196e_hw_read_reg(VCR0);
	vcr0 |= vlan_aware ? RTL8196E_DSA_PHY_PORTS : EN_1QTAGVIDIGNORE;
	rtl8196e_hw_write_reg(VCR0, vcr0);

	/* Commit to ASIC */
	for (i = 0; i < count; i++) {
		int ret = rtl8196e_hw_vlan_write(i, plan[i].vid, plan[i].fid,
						 plan[i].member_ports,
						 plan[i].untag_ports);
		if (ret)
			return ret;
	}
	for (i = count; i < RTL8196E_VLAN_TABLE_SIZE; i++)
		rtl8196e_hw_vlan_clear(i);

	memcpy(priv->hw_vlans, plan, sizeof(plan));
	priv->hw_vlan_count = count;

	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		priv->port_hw_pvid[p] = new_pvid[p];
		rtl8196e_hw_set_pvid(p, new_pvid[p]);
	}

	vcr0 &= ~(vlan_aware ? EN_1QTAGVIDIGNORE : RTL8196E_DSA_PHY_PORTS);
	rtl8196e_hw_write_reg(VCR0, vcr0);

	rtl8196e_dsa_program_host_macs_locked(priv);
	for (i = 0; i < RTL8196E_DSA_MAX_MDBS; i++)
		if (priv->mdbs[i].used)
			rtl8196e_dsa_mdb_program_locked(priv, &priv->mdbs[i]);
	return 0;
}

/* ---- Conduit & HW NAT callbacks ---- */

static void rtl8196e_dsa_replay_features_locked(struct rtl8196e_dsa_priv *priv);
static void rtl8196e_dsa_apply_pause(int port, bool tx_pause, bool rx_pause);

/* Power the built-in PHY of @port down/up via MDIO BMCR.PDOWN.
 * EnablePHYIf in PCRP is intentionally left untouched so the conduit
 * watchdog never reports phyif-lost for an admin-down port.
 */
static void rtl8196e_dsa_phy_power_locked(int port, bool up)
{
	u16 bmcr;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return;
	if (rtl8196e_hw_mdio_read(port, MII_BMCR, &bmcr))
		return;

	if (!up) {
		if (bmcr & BMCR_PDOWN)
			return;
		bmcr |= BMCR_PDOWN;
	} else {
		if (!(bmcr & BMCR_PDOWN))
			return;
		bmcr &= ~BMCR_PDOWN;
		if (bmcr & BMCR_ANENABLE)
			bmcr |= BMCR_ANRESTART;
	}
	rtl8196e_hw_mdio_write(port, MII_BMCR, bmcr);
}

static void rtl8196e_dsa_cb_reprogram(void *dsa_priv)
{
	struct rtl8196e_dsa_priv *priv = dsa_priv;
	int p;

	mutex_lock(&priv->lock);
	rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		/* Keep EnablePHYIf set so conduit watchdog never sees phyif-lost on admin-down ports. */
		rtl8196e_hw_set_port_enable(p, true);
		rtl8196e_hw_set_port_stp(p, priv->port_enabled[p] ? priv->stp_state[p] : 0);
		/* A core reset sets the pause bits again. Clear them now, while
		 * the link is still down: doing it in mac_link_up restarts
		 * autonegotiation and drops the link that just came up.
		 */
		rtl8196e_dsa_apply_pause(p, false, false);
		rtl8196e_dsa_phy_power_locked(p, priv->port_enabled[p]);
	}
	rtl8196e_dsa_replay_features_locked(priv);
	mutex_unlock(&priv->lock);
}

static int rtl8196e_dsa_cb_resolve_port(void *dsa_priv, int ifindex,
					u8 *port_out, u16 *pvid_out)
{
	struct rtl8196e_dsa_priv *priv = dsa_priv;
	int p;

	if (!priv || !priv->ds)
		return -ENODEV;

	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		struct dsa_port *dp = dsa_to_port(priv->ds, p);

		if (dp && dp->user && dp->user->ifindex == ifindex) {
			if (port_out)
				*port_out = (u8)p;
			if (pvid_out)
				*pvid_out = READ_ONCE(priv->port_hw_pvid[p]);
			return 0;
		}
	}
	return -ENOENT;
}

static int rtl8196e_dsa_cb_resolve_vlan_fid(void *dsa_priv, u16 vid, u8 *fid_out)
{
	struct rtl8196e_dsa_priv *priv = dsa_priv;
	int ret;

	mutex_lock(&priv->lock);
	ret = rtl8196e_dsa_vid_to_fid_locked(priv, vid, fid_out);
	mutex_unlock(&priv->lock);
	return ret;
}

static int rtl8196e_dsa_cb_get_router_mac(void *dsa_priv, u8 port, u16 vid,
					  u8 *mac_out, u16 *mtu_out)
{
	struct rtl8196e_dsa_priv *priv = dsa_priv;
	struct net_device *dev, *vlan;
	struct dsa_port *dp;

	if (!priv || !priv->ds || port >= RTL8196E_NUM_PHY_PORTS)
		return -EINVAL;

	dp = dsa_to_port(priv->ds, port);
	if (!dp || !dp->user)
		return -ENODEV;

	dev = dsa_port_bridge_dev_get(dp) ?: dp->user;

	rcu_read_lock();
	/* wan.20 may have a MAC and an MTU of its own */
	vlan = __vlan_find_dev_deep_rcu(dev, htons(ETH_P_8021Q), vid);
	if (vlan)
		dev = vlan;
	ether_addr_copy(mac_out, dev->dev_addr);
	*mtu_out = dev->mtu;
	rcu_read_unlock();
	return 0;
}

static bool rtl8196e_dsa_cb_port_needs_rx_vlan_tag(void *dsa_priv, u8 port)
{
	struct rtl8196e_dsa_priv *priv = dsa_priv;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return false;
	/* A standalone port matters only with an 8021q upper; its untagged
	 * frames carry a reserved VID, which the caller skips.
	 */
	return !READ_ONCE(priv->in_bridge[port]) ||
	       READ_ONCE(priv->vlan_filtering[port]);
}

static const struct rtl8196e_dsa_callbacks rtl8196e_dsa_cbs = {
	.reprogram = rtl8196e_dsa_cb_reprogram,
	.resolve_port = rtl8196e_dsa_cb_resolve_port,
	.resolve_vlan_fid = rtl8196e_dsa_cb_resolve_vlan_fid,
	.get_router_mac = rtl8196e_dsa_cb_get_router_mac,
	.port_needs_rx_vlan_tag = rtl8196e_dsa_cb_port_needs_rx_vlan_tag,
};

/* ---- MDIO bus over ASIC MDCIOCR/MDCIOSR ---- */

static int rtl8196e_dsa_mdio_read(struct mii_bus *bus, int addr, int regnum)
{
	u16 val = 0;
	int ret;

	if (addr < 0 || addr >= RTL8196E_NUM_PHY_PORTS)
		return 0xffff;

	ret = rtl8196e_hw_mdio_read(addr, regnum, &val);
	if (ret)
		return ret;
	return val;
}

static int rtl8196e_dsa_mdio_write(struct mii_bus *bus, int addr,
				   int regnum, u16 val)
{
	if (addr < 0 || addr >= RTL8196E_NUM_PHY_PORTS)
		return -ENODEV;
	return rtl8196e_hw_mdio_write(addr, regnum, val);
}

/* ---- Phylink MAC ops ---- */

static void rtl8196e_dsa_phylink_get_caps(struct dsa_switch *ds, int port,
					  struct phylink_config *config)
{
	if (dsa_is_cpu_port(ds, port)) {
		config->mac_capabilities = MAC_1000FD | MAC_100FD |
					   MAC_SYM_PAUSE | MAC_ASYM_PAUSE;
		__set_bit(PHY_INTERFACE_MODE_INTERNAL,
			  config->supported_interfaces);
		__set_bit(PHY_INTERFACE_MODE_MII,
			  config->supported_interfaces);
		return;
	}

	config->mac_capabilities = MAC_10 | MAC_100 |
				   MAC_SYM_PAUSE | MAC_ASYM_PAUSE;
	__set_bit(PHY_INTERFACE_MODE_INTERNAL, config->supported_interfaces);
	__set_bit(PHY_INTERFACE_MODE_MII, config->supported_interfaces);
}

static void rtl8196e_dsa_mac_config(struct phylink_config *config,
				    unsigned int mode,
				    const struct phylink_link_state *state)
{
	/* Internal 10/100 PHYs negotiate directly with the switch MAC. */
}

static void rtl8196e_dsa_mac_link_down(struct phylink_config *config,
				       unsigned int mode,
				       phy_interface_t interface)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct rtl8196e_dsa_priv *priv = dp->ds->priv;

	if (dp->index < RTL8196E_NUM_PHY_PORTS) {
		rtl8196e_dsa_lock_l2(priv, BIT(dp->index), NULL);
		rtl8196e_hw_l2_fast_age_port(dp->index);
		rtl8196e_dsa_unlock_l2(priv);
	}
}

static void rtl8196e_dsa_mac_link_up(struct phylink_config *config,
				     struct phy_device *phy,
				     unsigned int mode,
				     phy_interface_t interface,
				     int speed, int duplex,
				     bool tx_pause, bool rx_pause)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct rtl8196e_dsa_priv *priv = dp->ds->priv;

	if (dp->index < RTL8196E_NUM_PHY_PORTS) {
		mutex_lock(&priv->lock);
		rtl8196e_hw_set_port_enable(dp->index, true);
		rtl8196e_hw_set_port_stp(dp->index, priv->stp_state[dp->index]);
		rtl8196e_dsa_apply_pause(dp->index, tx_pause, rx_pause);
		priv->pause_bits[dp->index] = (tx_pause ? 1 : 0) | (rx_pause ? 2 : 0);
		mutex_unlock(&priv->lock);
	}
}

static const struct phylink_mac_ops rtl8196e_dsa_phylink_ops = {
	.mac_config = rtl8196e_dsa_mac_config,
	.mac_link_down = rtl8196e_dsa_mac_link_down,
	.mac_link_up = rtl8196e_dsa_mac_link_up,
};

/* ---- DSA switch ops ---- */

static enum dsa_tag_protocol rtl8196e_dsa_get_tag_protocol(struct dsa_switch *ds,
							   int port,
							   enum dsa_tag_protocol mp)
{
	extern int rtl8196e_tag_get_proto(void);
	return (enum dsa_tag_protocol)rtl8196e_tag_get_proto();
}

static int rtl8196e_dsa_setup(struct dsa_switch *ds)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	int p, ret;

	ds->configure_vlan_while_not_filtering = true;
	ds->untag_bridge_pvid = false;
	ds->assisted_learning_on_cpu_port = true;
	/*
	 * Without this DSA numbers every bridge 0 and all VLAN-unaware bridges
	 * end up in one ASIC VLAN. Bridges are numbered from 1, one per FID
	 * 1..3; a fourth one gets -EOPNOTSUPP and is bridged in software.
	 */
	ds->max_num_bridges = RTL8196E_DSA_MAX_BRIDGES + 1;
	/* Ingress filtering applies to standalone ports too, so 8021q uppers
	 * such as wan.20 need their VID in the VLAN table.
	 */
	ds->needs_standalone_vlan_filtering = true;

	mutex_lock(&priv->lock);
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		priv->stp_state[p] = 3; /* Forwarding by default for standalone */
		priv->port_enabled[p] = true;
		rtl8196e_hw_init_phy(priv->hw, p, p);
		rtl8196e_hw_set_port_enable(p, true);
		rtl8196e_hw_set_port_stp(p, 3);
		rtl8196e_dsa_apply_pause(p, false, false);
	}
	ret = rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	mutex_unlock(&priv->lock);
	return ret;
}

static int rtl8196e_dsa_port_enable(struct dsa_switch *ds, int port,
				    struct phy_device *phy)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return 0;

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	priv->port_enabled[port] = true;
	rtl8196e_hw_set_port_enable(port, true);
	rtl8196e_hw_set_port_stp(port, priv->stp_state[port]);
	rtl8196e_dsa_phy_power_locked(port, true);
	rtl8196e_dsa_program_host_macs_locked(priv);
	rtl8196e_dsa_unlock_l2(priv);
	return 0;
}

static void rtl8196e_dsa_port_disable(struct dsa_switch *ds, int port)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return;

	rtl8196e_dsa_lock_l2(priv, BIT(port), NULL);
	priv->port_enabled[port] = false;
	rtl8196e_hw_set_port_stp(port, 0); /* Disabled */
	rtl8196e_dsa_phy_power_locked(port, false);
	rtl8196e_hw_l2_fast_age_port(port);
	rtl8196e_dsa_unlock_l2(priv);
}

static void rtl8196e_dsa_port_stp_state_set(struct dsa_switch *ds, int port,
					    u8 state)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	u8 hw_state;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return;

	switch (state) {
	case BR_STATE_DISABLED:
		hw_state = 0;
		break;
	case BR_STATE_BLOCKING:
	case BR_STATE_LISTENING:
		hw_state = 1;
		break;
	case BR_STATE_LEARNING:
		hw_state = 2;
		break;
	case BR_STATE_FORWARDING:
	default:
		hw_state = 3;
		break;
	}

	mutex_lock(&priv->lock);
	priv->stp_state[port] = hw_state;
	if (priv->port_enabled[port])
		rtl8196e_hw_set_port_stp(port, hw_state);
	mutex_unlock(&priv->lock);
}

static int rtl8196e_dsa_port_bridge_join(struct dsa_switch *ds, int port,
					 struct dsa_bridge bridge,
					 bool *tx_fwd_offload,
					 struct netlink_ext_ack *extack)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	int ret;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return -EINVAL;

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	priv->in_bridge[port] = true;
	priv->bridge_num[port] = bridge.num;
	priv->vlan_filtering[port] = br_vlan_enabled(bridge.dev);
	ret = rtl8196e_dsa_sync_vlans_locked(priv, extack);
	if (ret) {
		priv->in_bridge[port] = false;
		priv->bridge_num[port] = 0;
		priv->vlan_filtering[port] = false;
		rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	}
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static void rtl8196e_dsa_port_bridge_leave(struct dsa_switch *ds, int port,
					   struct dsa_bridge bridge)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	int ret;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return;

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	priv->in_bridge[port] = false;
	priv->bridge_num[port] = 0;
	priv->vlan_filtering[port] = false;
	ret = rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	if (ret) {
		/* No VLAN slot for the now standalone port. This op cannot fail,
		 * so cut the port off rather than leave it in the old bridge.
		 */
		dev_err(priv->dev, "port %d: no VLAN for standalone mode (%d), port isolated\n",
			port, ret);
		rtl8196e_hw_set_ingress_filter(port, true);
		rtl8196e_hw_set_pvid(port, RTL8196E_DSA_DROP_PVID);
		priv->port_hw_pvid[port] = RTL8196E_DSA_DROP_PVID;
	}
	rtl8196e_hw_l2_fast_age_port(port);
	rtl8196e_dsa_unlock_l2(priv);
}

static int rtl8196e_dsa_port_vlan_filtering(struct dsa_switch *ds, int port,
					    bool vlan_filtering,
					    struct netlink_ext_ack *extack)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	bool prev;
	int ret;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return 0;

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	prev = priv->vlan_filtering[port];
	priv->vlan_filtering[port] = vlan_filtering;
	ret = rtl8196e_dsa_sync_vlans_locked(priv, extack);
	if (ret) {
		priv->vlan_filtering[port] = prev;
		rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	}
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static int rtl8196e_dsa_port_vlan_add(struct dsa_switch *ds, int port,
				      const struct switchdev_obj_port_vlan *vlan,
				      struct netlink_ext_ack *extack)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	struct rtl8196e_sw_vlan *sv = NULL, *free_sv = NULL;
	bool untagged = !!(vlan->flags & BRIDGE_VLAN_INFO_UNTAGGED);
	bool pvid = !!(vlan->flags & BRIDGE_VLAN_INFO_PVID);
	struct rtl8196e_sw_vlan saved;
	u16 old_pvid;
	bool was_used;
	unsigned int i;
	int ret;

	if (dsa_is_cpu_port(ds, port))
		return 0;
	/* VID 0 (priority tag) is added by 8021q for every port that is up; such
	 * frames belong to the PVID already.
	 */
	if (vlan->vid == 0)
		return 0;
	if (port >= RTL8196E_NUM_PHY_PORTS || vlan->vid >= 4095)
		return -EINVAL;
	if (vlan->vid >= RTL8196E_DSA_RSVD_VID_BASE) {
		if (extack)
			NL_SET_ERR_MSG_MOD(extack,
					   "VIDs 4086-4094 are reserved by the driver");
		return -EINVAL;
	}

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	for (i = 0; i < RTL8196E_DSA_MAX_SW_VLANS; i++) {
		if (priv->sw_vlans[i].used && priv->sw_vlans[i].vid == vlan->vid) {
			sv = &priv->sw_vlans[i];
			break;
		}
		if (!priv->sw_vlans[i].used && !free_sv)
			free_sv = &priv->sw_vlans[i];
	}
	if (!sv) {
		if (!free_sv) {
			rtl8196e_dsa_unlock_l2(priv);
			if (extack)
				NL_SET_ERR_MSG_MOD(extack,
						   "RTL8197D ASIC supports max 16 active VLANs");
			return -ENOSPC;
		}
		sv = free_sv;
	}

	saved = *sv;
	was_used = sv->used;
	old_pvid = priv->port_sw_pvid[port];

	sv->used = true;
	sv->vid = vlan->vid;
	sv->member_ports |= BIT(port);
	if (untagged)
		sv->untag_ports |= BIT(port);
	else
		sv->untag_ports &= ~BIT(port);

	if (pvid)
		priv->port_sw_pvid[port] = vlan->vid;
	else if (priv->port_sw_pvid[port] == vlan->vid)
		priv->port_sw_pvid[port] = 0;

	ret = rtl8196e_dsa_sync_vlans_locked(priv, extack);
	if (ret) {
		*sv = saved;
		sv->used = was_used;
		priv->port_sw_pvid[port] = old_pvid;
		rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	}
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static int rtl8196e_dsa_port_vlan_del(struct dsa_switch *ds, int port,
				      const struct switchdev_obj_port_vlan *vlan)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	unsigned int i;
	int ret = 0;

	if (dsa_is_cpu_port(ds, port))
		return 0;
	if (port >= RTL8196E_NUM_PHY_PORTS)
		return 0;

	rtl8196e_dsa_lock_l2(priv, RTL8196E_DSA_PHY_PORTS, NULL);
	for (i = 0; i < RTL8196E_DSA_MAX_SW_VLANS; i++) {
		struct rtl8196e_sw_vlan *sv = &priv->sw_vlans[i];

		if (!sv->used || sv->vid != vlan->vid)
			continue;
		sv->member_ports &= ~BIT(port);
		sv->untag_ports &= ~BIT(port);
		if (!sv->member_ports)
			sv->used = false;
		break;
	}
	if (priv->port_sw_pvid[port] == vlan->vid)
		priv->port_sw_pvid[port] = 0;

	ret = rtl8196e_dsa_sync_vlans_locked(priv, NULL);
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static int rtl8196e_dsa_port_fdb_add(struct dsa_switch *ds, int port,
				     const unsigned char *addr, u16 vid,
				     struct dsa_db db)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	unsigned int i;
	u8 fid = 0;
	int ret = 0;

	rtl8196e_dsa_lock_l2(priv, 0, addr);
	if (dsa_is_cpu_port(ds, port)) {
		int free_idx = -1;

		for (i = 0; i < RTL8196E_DSA_MAX_HOST_FDBS; i++) {
			if (priv->host_fdbs[i].used &&
			    priv->host_fdbs[i].vid == vid &&
			    ether_addr_equal(priv->host_fdbs[i].mac, addr)) {
				free_idx = i;
				break;
			}
			if (!priv->host_fdbs[i].used && free_idx < 0)
				free_idx = i;
		}
		if (free_idx >= 0) {
			priv->host_fdbs[free_idx].used = true;
			ether_addr_copy(priv->host_fdbs[free_idx].mac, addr);
			priv->host_fdbs[free_idx].vid = vid;
			priv->host_fdbs[free_idx].port = port;
		}
		if (vid == 0) {
			for (fid = 0; fid < 4; fid++)
				rtl8196e_hw_l2_add_entry(addr, fid, 0,
							 true, true, NULL, NULL);
		} else if (rtl8196e_dsa_vid_to_fid_locked(priv, vid, &fid) == 0) {
			ret = rtl8196e_hw_l2_add_entry(addr, fid, 0,
						       true, true, NULL, NULL);
		}
	} else if (port < RTL8196E_NUM_PHY_PORTS) {
		u16 eff_vid = vid ? vid : priv->port_hw_pvid[port];
		int free_idx = -1;

		for (i = 0; i < RTL8196E_DSA_MAX_STATIC_FDBS; i++) {
			if (priv->static_fdbs[i].used &&
			    priv->static_fdbs[i].vid == vid &&
			    priv->static_fdbs[i].port == port &&
			    ether_addr_equal(priv->static_fdbs[i].mac, addr)) {
				free_idx = i;
				break;
			}
			if (!priv->static_fdbs[i].used && free_idx < 0)
				free_idx = i;
		}
		if (free_idx >= 0) {
			priv->static_fdbs[free_idx].used = true;
			ether_addr_copy(priv->static_fdbs[free_idx].mac, addr);
			priv->static_fdbs[free_idx].vid = vid;
			priv->static_fdbs[free_idx].port = port;
		}
		if (rtl8196e_dsa_vid_to_fid_locked(priv, eff_vid, &fid) == 0)
			ret = rtl8196e_hw_l2_add_entry(addr, fid, BIT(port),
						       true, false, NULL, NULL);
	}
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static int rtl8196e_dsa_port_fdb_del(struct dsa_switch *ds, int port,
				     const unsigned char *addr, u16 vid,
				     struct dsa_db db)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	unsigned int i;
	u8 fid = 0;

	rtl8196e_dsa_lock_l2(priv, 0, addr);
	if (dsa_is_cpu_port(ds, port)) {
		for (i = 0; i < RTL8196E_DSA_MAX_HOST_FDBS; i++) {
			if (priv->host_fdbs[i].used &&
			    priv->host_fdbs[i].vid == vid &&
			    ether_addr_equal(priv->host_fdbs[i].mac, addr))
				priv->host_fdbs[i].used = false;
		}
		if (vid == 0) {
			for (fid = 0; fid < 4; fid++)
				rtl8196e_hw_l2_del_entry(addr, fid);
		} else if (rtl8196e_dsa_vid_to_fid_locked(priv, vid, &fid) == 0) {
			rtl8196e_hw_l2_del_entry(addr, fid);
		}
	} else if (port < RTL8196E_NUM_PHY_PORTS) {
		u16 eff_vid = vid ? vid : priv->port_hw_pvid[port];

		for (i = 0; i < RTL8196E_DSA_MAX_STATIC_FDBS; i++) {
			if (priv->static_fdbs[i].used &&
			    priv->static_fdbs[i].vid == vid &&
			    priv->static_fdbs[i].port == port &&
			    ether_addr_equal(priv->static_fdbs[i].mac, addr))
				priv->static_fdbs[i].used = false;
		}
		if (rtl8196e_dsa_vid_to_fid_locked(priv, eff_vid, &fid) == 0)
			rtl8196e_hw_l2_del_entry(addr, fid);
	}
	rtl8196e_dsa_unlock_l2(priv);
	return 0;
}

static int rtl8196e_dsa_port_fdb_dump(struct dsa_switch *ds, int port,
				      dsa_fdb_dump_cb_t *cb, void *data)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	u32 idx, w0, w1;
	int ret = 0;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return 0;

	mutex_lock(&priv->lock);
	for (idx = 0; idx < 1024; idx++) {
		u32 pm, row;
		u8 fid, mac[ETH_ALEN];
		bool is_static;
		u16 vid = 0;
		unsigned int k;

		if (rtl8196e_hw_l2_read_entry(idx, &w0, &w1))
			continue;
		if (((w1 >> 19) & 0x3) == 0 && !((w1 >> 18) & 0x1))
			continue;
		if (w1 & (1U << 17)) /* skip toCPU entries */
			continue;

		pm = ((w1 >> 8) & 0x3f) | (((w1 >> 14) & 0x7) << 6);
		if (!(pm & BIT(port)))
			continue;

		fid = (w1 >> 23) & 0x3;
		is_static = !!(w1 & (1U << 18));
		row = idx >> 2;
		mac[0] = w1 & 0xff;
		mac[1] = (w0 >> 24) & 0xff;
		mac[2] = (w0 >> 16) & 0xff;
		mac[3] = (w0 >> 8) & 0xff;
		mac[4] = w0 & 0xff;
		mac[5] = row ^ mac[0] ^ mac[1] ^ mac[2] ^ mac[3] ^ mac[4] ^
			 rtl8196e_fid_hash[fid];

		/* Broadcast and MDB entries are not part of the FDB */
		if (is_multicast_ether_addr(mac))
			continue;

		/* Map FID back to a matching active VID on this port if filtering */
		if (priv->vlan_filtering[port]) {
			for (k = 0; k < priv->hw_vlan_count; k++) {
				if (priv->hw_vlans[k].fid == fid &&
				    (priv->hw_vlans[k].member_ports & BIT(port))) {
					vid = priv->hw_vlans[k].vid;
					break;
				}
			}
		}

		ret = cb(mac, vid, is_static, data);
		if (ret)
			break;
	}
	mutex_unlock(&priv->lock);
	return ret;
}

static void rtl8196e_dsa_port_fast_age(struct dsa_switch *ds, int port)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port >= RTL8196E_NUM_PHY_PORTS)
		return;
	rtl8196e_dsa_lock_l2(priv, BIT(port), NULL);
	rtl8196e_hw_l2_fast_age_port(port);
	rtl8196e_dsa_unlock_l2(priv);
}

static int rtl8196e_dsa_port_max_mtu(struct dsa_switch *ds, int port)
{
	return 1532;
}

static int rtl8196e_dsa_port_change_mtu(struct dsa_switch *ds, int port,
					int new_mtu)
{
	if (new_mtu < ETH_MIN_MTU || new_mtu > 1532)
		return -EINVAL;
	return 0;
}


/* ---- ASIC feature registers (RTL865xC SDK rtl865xc_asicregs.h) ---- */
#define RTL8196E_MIB_BASE		(SWCORE_BASE + 0x1000)
#define RTL8196E_MIB_PORT_STRIDE	0x80
#define RTL8196E_MIB_IFINOCTETS		0x100
#define RTL8196E_MIB_IFINUCAST		0x108
#define RTL8196E_MIB_RX_MCAST		0x13c
#define RTL8196E_MIB_RX_BCAST		0x140
#define RTL8196E_MIB_RX_DISCARDS	0x144
#define RTL8196E_MIB_RX_DROPS		0x148
#define RTL8196E_MIB_RX_FCS		0x14c
#define RTL8196E_MIB_RX_SYMBOL		0x150
#define RTL8196E_MIB_RX_PAUSE		0x158
#define RTL8196E_MIB_IFOUTOCTETS	0x800
#define RTL8196E_MIB_IFOUTUCAST		0x808
#define RTL8196E_MIB_TX_MCAST		0x80c
#define RTL8196E_MIB_TX_BCAST		0x810
#define RTL8196E_MIB_TX_DISCARDS	0x814
#define RTL8196E_MIB_TX_COLLISIONS	0x834
#define RTL8196E_MIB_TX_PAUSE		0x82c

#define RTL8196E_PMCR			(SWMACCR_BASE + 0x00c)
#define RTL8196E_BSCR			(SWMACCR_BASE + 0x044)
#define RTL8196E_EEECR			(PCRAM_BASE + 0x060)
#define RTL8196E_IBCR0			(SWCORE_BASE + 0x4700 + 0x04)
#define RTL8196E_QNUMCR			(SWCORE_BASE + 0x4700 + 0x54)
#define RTL8196E_PSCR			(SWCORE_BASE + 0x4800)
#define RTL8196E_WFQRCRP0		(RTL8196E_PSCR + 0x0b0)
#define RTL8196E_WFQRCRP(p)		(RTL8196E_WFQRCRP0 + (p) * 0xc)
#define RTL8196E_APR_MASK		0x3fffU	/* all ones: no limit, the reset value */
#define RTL8196E_APR_UNIT		8000U	/* 64 kbps in bytes per second */

#define RTL8196E_PAUSE_MASK		(3U << 16)
#define RTL8196E_ENBCSC			(1U << 8)
#define RTL8196E_BCSC_BCAST		(1U << 9)
#define RTL8196E_BCSC_MCAST		(1U << 10)
#define RTL8196E_STORM_MAX_BYTES	30360U /* SDK RTL865XC_MAXALLOWED_BYTECOUNT */

static u32 rtl8196e_mib_read(u32 port, u32 off)
{
	return rtl8196e_hw_read_reg(RTL8196E_MIB_BASE + off +
				    port * RTL8196E_MIB_PORT_STRIDE);
}

/* SDK rtl865xC_returnAsicCounter64(): low + (high << 22). */
static u64 rtl8196e_mib_read64(u32 port, u32 off)
{
	u32 hi = rtl8196e_mib_read(port, off + 4);
	u32 lo, prev;

	/* The counter runs on: retry if the high word moved in between. */
	do {
		prev = hi;
		lo = rtl8196e_mib_read(port, off);
		hi = rtl8196e_mib_read(port, off + 4);
	} while (hi != prev);

	return (u64)lo + ((u64)hi << 22);
}

static const u16 rtl8196e_dsa_ctr_off[CTR_COUNT] = {
	[CTR_RX_BYTES]		= RTL8196E_MIB_IFINOCTETS,
	[CTR_TX_BYTES]		= RTL8196E_MIB_IFOUTOCTETS,
	[CTR_RX_UCAST]		= RTL8196E_MIB_IFINUCAST,
	[CTR_RX_MCAST]		= RTL8196E_MIB_RX_MCAST,
	[CTR_RX_BCAST]		= RTL8196E_MIB_RX_BCAST,
	[CTR_TX_UCAST]		= RTL8196E_MIB_IFOUTUCAST,
	[CTR_TX_MCAST]		= RTL8196E_MIB_TX_MCAST,
	[CTR_TX_BCAST]		= RTL8196E_MIB_TX_BCAST,
	[CTR_RX_FCS]		= RTL8196E_MIB_RX_FCS,
	[CTR_RX_SYMBOL]		= RTL8196E_MIB_RX_SYMBOL,
	[CTR_RX_DROPS]		= RTL8196E_MIB_RX_DROPS,
	[CTR_RX_DISCARDS]	= RTL8196E_MIB_RX_DISCARDS,
	[CTR_TX_DISCARDS]	= RTL8196E_MIB_TX_DISCARDS,
	[CTR_TX_COLLISIONS]	= RTL8196E_MIB_TX_COLLISIONS,
};

/*
 * Extend the ASIC counters to 64 bits. The packet counters are 32 bits wide,
 * and a switch core reset, which every open of eth0 does, clears them all.
 * A lower value is a wrap only when it fell from the top quarter of the range
 * to the bottom one, otherwise the counter restarted from zero.
 */
static void rtl8196e_dsa_update_ctr_locked(struct rtl8196e_dsa_priv *priv,
					   int port)
{
	int i;

	for (i = 0; i < CTR_COUNT; i++) {
		struct rtl8196e_dsa_ctr *c = &priv->ctr[port][i];
		bool wide = i <= CTR_TX_BYTES;
		u64 cur = wide ? rtl8196e_mib_read64(port, rtl8196e_dsa_ctr_off[i]) :
				 rtl8196e_mib_read(port, rtl8196e_dsa_ctr_off[i]);

		if (cur >= c->last)
			c->total += cur - c->last;
		else if (!wide && c->last >= 0xc0000000U && cur < 0x40000000U)
			c->total += (u32)(cur - c->last);
		else
			c->total += cur;
		c->last = cur;
	}
}

static void rtl8196e_dsa_apply_mirror_locked(struct rtl8196e_dsa_priv *priv)
{
	u32 v = 0;

	if (priv->mirror_active && (priv->mirror_rx || priv->mirror_tx)) {
		v |= (1U << priv->mirror_to) << 18;
		v |= (priv->mirror_rx & 0x1ff) << 9;
		v |= (priv->mirror_tx & 0x1ff);
	}
	rtl8196e_hw_write_reg(RTL8196E_PMCR, v);
}

static int rtl8196e_dsa_port_mirror_add(struct dsa_switch *ds, int port,
					struct dsa_mall_mirror_tc_entry *mirror,
					bool ingress, struct netlink_ext_ack *extack)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	u8 to = mirror->to_local_port;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return -EOPNOTSUPP;
	if (to >= RTL8196E_NUM_PHY_PORTS)
		return -EOPNOTSUPP;
	if (to == port)
		return -EINVAL;

	mutex_lock(&priv->lock);
	if (priv->mirror_active && priv->mirror_to != to) {
		mutex_unlock(&priv->lock);
		NL_SET_ERR_MSG_MOD(extack, "RTL8196E supports one mirror destination");
		return -EBUSY;
	}
	priv->mirror_to = to;
	priv->mirror_active = true;
	if (ingress)
		priv->mirror_rx |= BIT(port);
	else
		priv->mirror_tx |= BIT(port);
	rtl8196e_dsa_apply_mirror_locked(priv);
	mutex_unlock(&priv->lock);
	return 0;
}

static void rtl8196e_dsa_port_mirror_del(struct dsa_switch *ds, int port,
					 struct dsa_mall_mirror_tc_entry *mirror)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return;
	mutex_lock(&priv->lock);
	if (mirror->ingress)
		priv->mirror_rx &= ~BIT(port);
	else
		priv->mirror_tx &= ~BIT(port);
	if (!priv->mirror_rx && !priv->mirror_tx)
		priv->mirror_active = false;
	rtl8196e_dsa_apply_mirror_locked(priv);
	mutex_unlock(&priv->lock);
}


static int rtl8196e_dsa_port_mdb_add(struct dsa_switch *ds, int port,
				     const struct switchdev_obj_port_mdb *mdb,
				     struct dsa_db db)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	unsigned int i;
	struct rtl8196e_mdb_entry *e, saved;
	int free_idx = -1;
	int ret;

	if (port < 0 || port >= RTL8196E_DSA_NUM_PORTS)
		return -EINVAL;

	rtl8196e_dsa_lock_l2(priv, 0, mdb->addr);
	for (i = 0; i < RTL8196E_DSA_MAX_MDBS; i++) {
		if (priv->mdbs[i].used && priv->mdbs[i].vid == mdb->vid &&
		    ether_addr_equal(priv->mdbs[i].mac, mdb->addr)) {
			free_idx = i;
			break;
		}
		if (!priv->mdbs[i].used && free_idx < 0)
			free_idx = i;
	}
	if (free_idx < 0) {
		rtl8196e_dsa_unlock_l2(priv);
		return -ENOSPC;
	}
	e = &priv->mdbs[free_idx];
	saved = *e;
	if (!e->used) {
		e->used = true;
		ether_addr_copy(e->mac, mdb->addr);
		e->vid = mdb->vid;
		e->fid = RTL8196E_DSA_NO_FID;
		/* The CPU always gets a copy, for Wi-Fi and local listeners. */
		e->portmask = BIT(RTL8196E_DSA_CPU_PORT);
	}
	e->portmask |= BIT(port);
	ret = rtl8196e_dsa_mdb_program_locked(priv, e);
	if (ret)
		*e = saved;
	rtl8196e_dsa_unlock_l2(priv);
	return ret;
}

static int rtl8196e_dsa_port_mdb_del(struct dsa_switch *ds, int port,
				     const struct switchdev_obj_port_mdb *mdb,
				     struct dsa_db db)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	unsigned int i;

	rtl8196e_dsa_lock_l2(priv, 0, mdb->addr);
	for (i = 0; i < RTL8196E_DSA_MAX_MDBS; i++) {
		struct rtl8196e_mdb_entry *e = &priv->mdbs[i];

		if (!e->used || e->vid != mdb->vid ||
		    !ether_addr_equal(e->mac, mdb->addr))
			continue;
		if (port < RTL8196E_NUM_PHY_PORTS)
			e->portmask &= ~BIT(port);
		rtl8196e_dsa_mdb_program_locked(priv, e);
		if (!(e->portmask & RTL8196E_DSA_PHY_PORTS))
			e->used = false;
		break;
	}
	rtl8196e_dsa_unlock_l2(priv);
	return 0;
}

static void rtl8196e_dsa_set_ingress_bw(int port, u16 units)
{
	u32 reg = RTL8196E_IBCR0 + (port / 2) * 4;
	u32 v = rtl8196e_hw_read_reg(reg);

	if (port & 1)
		v = (v & ~(0xffffU << 16)) | ((u32)units << 16);
	else
		v = (v & ~0xffffU) | units;
	rtl8196e_hw_write_reg(reg, v);
}

static int rtl8196e_dsa_port_policer_add(struct dsa_switch *ds, int port,
					 const struct flow_action_police *policer,
					 struct netlink_ext_ack *extack)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	u64 kbps;
	u32 units;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return -EOPNOTSUPP;
	if (!policer->rate_bytes_ps || policer->rate_pkt_ps) {
		NL_SET_ERR_MSG_MOD(extack, "Only a byte rate can be offloaded");
		return -EOPNOTSUPP;
	}
	if (policer->exceed.act_id != FLOW_ACTION_DROP ||
	    (policer->notexceed.act_id != FLOW_ACTION_PIPE &&
	     policer->notexceed.act_id != FLOW_ACTION_ACCEPT)) {
		NL_SET_ERR_MSG_MOD(extack, "Only conform-exceed drop can be offloaded");
		return -EOPNOTSUPP;
	}

	/* SDK: ingress bandwidth unit is 16 kbps. */
	kbps = div_u64(policer->rate_bytes_ps * 8, 1000);
	units = div_u64(kbps + 15, 16);
	if (units == 0)
		units = 1;
	if (units > 0xffff)
		units = 0xffff;

	mutex_lock(&priv->lock);
	priv->policer_units[port] = units;
	rtl8196e_dsa_set_ingress_bw(port, units);
	mutex_unlock(&priv->lock);
	return 0;
}

static void rtl8196e_dsa_port_policer_del(struct dsa_switch *ds, int port)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return;
	mutex_lock(&priv->lock);
	priv->policer_units[port] = 0;
	rtl8196e_dsa_set_ingress_bw(port, 0);
	mutex_unlock(&priv->lock);
}

static u16 rtl8196e_dsa_shaper_units(u64 rate_bytes_ps)
{
	return clamp_t(u64, div_u64(rate_bytes_ps, RTL8196E_APR_UNIT),
		       1, RTL8196E_APR_MASK - 1);
}

static void rtl8196e_dsa_set_egress_bw(int port, u16 units)
{
	u32 reg = RTL8196E_WFQRCRP(port);
	u32 v = rtl8196e_hw_read_reg(reg) & ~RTL8196E_APR_MASK;

	rtl8196e_hw_write_reg(reg, v | (units ?: RTL8196E_APR_MASK));
}

static void rtl8196e_dsa_set_shaper_locked(struct rtl8196e_dsa_priv *priv,
					   int port, u16 units, u32 handle)
{
	priv->shaper_units[port] = units;
	priv->shaper_handle[port] = handle;
	rtl8196e_dsa_set_egress_bw(port, units);
}

/*
 * The port limits everything it sends, hardware NAT included. sch_tbf still
 * paces the frames of the CPU at the same rate, so they do not fill the queue
 * of the port. It does not look at the result: a qdisc that is refused here
 * works in software only, "tc qdisc show" then does not print "offloaded".
 */
static int rtl8196e_dsa_setup_tc_tbf(struct rtl8196e_dsa_priv *priv, int port,
				     struct tc_tbf_qopt_offload *qopt)
{
	const struct psched_ratecfg *rate = &qopt->replace_params.rate;
	int ret = 0;

	/* One rate for the whole port */
	if (qopt->parent != TC_H_ROOT) {
		NL_SET_ERR_MSG_MOD(qopt->extack, "Only a root TBF can be offloaded");
		return -EOPNOTSUPP;
	}

	mutex_lock(&priv->lock);
	switch (qopt->command) {
	case TC_TBF_REPLACE:
		/* The size of a frame cannot be corrected */
		if (rate->overhead || rate->mpu ||
		    rate->linklayer == TC_LINKLAYER_ATM) {
			NL_SET_ERR_MSG_MOD(qopt->extack,
					   "overhead, mpu and linklayer atm cannot be offloaded");
			rtl8196e_dsa_set_shaper_locked(priv, port, 0, 0);
			ret = -EOPNOTSUPP;
			break;
		}
		rtl8196e_dsa_set_shaper_locked(priv, port,
					       rtl8196e_dsa_shaper_units(rate->rate_bytes_ps),
					       qopt->handle);
		break;
	case TC_TBF_DESTROY:
		/* A replaced qdisc goes away after the new one has been set up */
		if (priv->shaper_handle[port] == qopt->handle)
			rtl8196e_dsa_set_shaper_locked(priv, port, 0, 0);
		break;
	case TC_TBF_STATS:
		/*
		 * Only tells that the qdisc is offloaded. Its counters are those
		 * of the CPU frames, the port counters have the whole traffic.
		 */
		if (!priv->shaper_units[port] ||
		    priv->shaper_handle[port] != qopt->handle)
			ret = -EOPNOTSUPP;
		break;
	default:
		ret = -EOPNOTSUPP;
		break;
	}
	mutex_unlock(&priv->lock);
	return ret;
}

static int rtl8196e_dsa_port_setup_tc(struct dsa_switch *ds, int port,
				      enum tc_setup_type type, void *type_data)
{
	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return -EOPNOTSUPP;

	switch (type) {
	case TC_SETUP_QDISC_TBF:
		return rtl8196e_dsa_setup_tc_tbf(ds->priv, port, type_data);
	default:
		return -EOPNOTSUPP;
	}
}

/* The switch keeps working without the driver: do not leave a limit behind. */
static void rtl8196e_dsa_teardown(struct dsa_switch *ds)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	int p;

	mutex_lock(&priv->lock);
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++)
		rtl8196e_dsa_set_shaper_locked(priv, p, 0, 0);
	mutex_unlock(&priv->lock);
}

static void rtl8196e_dsa_apply_storm_locked(struct rtl8196e_dsa_priv *priv)
{
	u32 rate, pcr;
	int p;
	u32 pct = priv->storm_percent;

	if (pct > 100)
		pct = 100;
	rate = RTL8196E_STORM_MAX_BYTES * pct / 100;
	rtl8196e_hw_write_reg(RTL8196E_BSCR, rate);
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		u32 orig = rtl8196e_hw_read_reg(PCRP0 + (p << 2));

		pcr = orig & ~(RTL8196E_ENBCSC | RTL8196E_BCSC_BCAST | RTL8196E_BCSC_MCAST);
		if (priv->storm_bcast)
			pcr |= RTL8196E_ENBCSC | RTL8196E_BCSC_BCAST;
		if (priv->storm_mcast)
			pcr |= RTL8196E_ENBCSC | RTL8196E_BCSC_MCAST;
		if (pcr != orig)
			rtl8196e_hw_write_reg(PCRP0 + (p << 2), pcr);
	}
}

static void rtl8196e_dsa_apply_eee_locked(struct rtl8196e_dsa_priv *priv, int port)
{
	u32 v = rtl8196e_hw_read_reg(RTL8196E_EEECR);
	u32 shift = port * 5;
	u32 mask = 0x3U << shift; /* EN_Pn_RX_EEE | EN_Pn_TX_EEE */

	if (priv->eee_enabled[port])
		v |= mask;
	else
		v &= ~mask;
	rtl8196e_hw_write_reg(RTL8196E_EEECR, v);
}

static bool rtl8196e_dsa_support_eee(struct dsa_switch *ds, int port)
{
	return port >= 0 && port < RTL8196E_NUM_PHY_PORTS;
}

static int rtl8196e_dsa_set_mac_eee(struct dsa_switch *ds, int port,
				    struct ethtool_keee *e)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return -EOPNOTSUPP;
	mutex_lock(&priv->lock);
	priv->eee_enabled[port] = e->eee_enabled;
	rtl8196e_dsa_apply_eee_locked(priv, port);
	mutex_unlock(&priv->lock);
	return 0;
}

static void rtl8196e_dsa_apply_pause(int port, bool tx_pause, bool rx_pause)
{
	u32 pcr = rtl8196e_hw_read_reg(PCRP0 + (port << 2));

	/*
	 * EnForceMode=0: PauseFlowControlNway (0 << 16) makes the switch MAC
	 * follow the PHY N-way pause result programmed by phylink/ethtool -A
	 * in MDIO ANAR. Writing non-zero bits [17:16] in mac_link_up restarts
	 * PHY autonegotiation and bounces the link.
	 */
	(void)tx_pause;
	(void)rx_pause;
	if (pcr & RTL8196E_PAUSE_MASK)
		rtl8196e_hw_write_reg(PCRP0 + (port << 2), pcr & ~RTL8196E_PAUSE_MASK);
}

static ssize_t storm_control_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct rtl8196e_dsa_priv *priv = dev_get_drvdata(dev);

	if (!priv)
		return -ENODEV;
	return sysfs_emit(buf, "bcast=%u mcast=%u percent=%u bscr=0x%08x\n",
			  priv->storm_bcast, priv->storm_mcast,
			  priv->storm_percent,
			  rtl8196e_hw_read_reg(RTL8196E_BSCR));
}

static ssize_t storm_control_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct rtl8196e_dsa_priv *priv = dev_get_drvdata(dev);
	unsigned int bcast = 0, mcast = 0, percent = 100;

	if (!priv)
		return -ENODEV;
	if (sscanf(buf, "%u %u %u", &bcast, &mcast, &percent) < 1)
		return -EINVAL;
	mutex_lock(&priv->lock);
	priv->storm_bcast = !!bcast;
	priv->storm_mcast = !!mcast;
	priv->storm_percent = percent > 100 ? 100 : percent;
	rtl8196e_dsa_apply_storm_locked(priv);
	mutex_unlock(&priv->lock);
	return count;
}
static DEVICE_ATTR_RW(storm_control);

static void rtl8196e_dsa_replay_features_locked(struct rtl8196e_dsa_priv *priv)
{
	int p;

	rtl8196e_dsa_apply_mirror_locked(priv);
	rtl8196e_dsa_apply_storm_locked(priv);
	for (p = 0; p < RTL8196E_NUM_PHY_PORTS; p++) {
		rtl8196e_dsa_set_ingress_bw(p, priv->policer_units[p]);
		rtl8196e_dsa_set_egress_bw(p, priv->shaper_units[p]);
		rtl8196e_dsa_apply_eee_locked(priv, p);
	}
}

/* ---- Ethtool per-port stats (ASIC register + MIB diagnostics) ---- */

static const char * const rtl8196e_dsa_stat_names[] = {
	"asic_psrp",
	"asic_pcrp",
	"asic_pvid",
	"asic_vcr0_ifilt",
	"asic_hw_vlans",
	"hw_rx_octets",
	"hw_rx_octets_hi",
	"hw_rx_ucast",
	"hw_rx_mcast",
	"hw_rx_bcast",
	"hw_rx_discards",
	"hw_rx_drops",
	"hw_rx_fcs_errors",
	"hw_rx_symbol_errors",
	"hw_rx_pause",
	"hw_tx_octets",
	"hw_tx_octets_hi",
	"hw_tx_ucast",
	"hw_tx_mcast",
	"hw_tx_bcast",
	"hw_tx_discards",
	"hw_tx_collisions",
	"hw_tx_pause",
	"asic_pmcr",
	"asic_bscr",
	"asic_eeecr",
	"asic_ibcr",
	"asic_qnumcr",
	"asic_wfqrcrp",
};

static void rtl8196e_dsa_get_strings(struct dsa_switch *ds, int port,
				     u32 stringset, uint8_t *data)
{
	unsigned int i;

	if (stringset != ETH_SS_STATS)
		return;
	for (i = 0; i < ARRAY_SIZE(rtl8196e_dsa_stat_names); i++)
		ethtool_puts(&data, rtl8196e_dsa_stat_names[i]);
}

static int rtl8196e_dsa_get_sset_count(struct dsa_switch *ds, int port, int sset)
{
	if (sset != ETH_SS_STATS)
		return 0;
	return ARRAY_SIZE(rtl8196e_dsa_stat_names);
}

static void rtl8196e_dsa_get_ethtool_stats(struct dsa_switch *ds, int port,
					   uint64_t *data)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;

	if (port >= RTL8196E_NUM_PHY_PORTS) {
		memset(data, 0, sizeof(u64) * ARRAY_SIZE(rtl8196e_dsa_stat_names));
		return;
	}
	data[0] = rtl8196e_hw_read_reg(PSRP0 + (port << 2));
	data[1] = rtl8196e_hw_read_reg(PCRP0 + (port << 2));
	data[2] = READ_ONCE(priv->port_hw_pvid[port]);
	data[3] = (rtl8196e_hw_read_reg(VCR0) >> port) & 1U;
	data[4] = READ_ONCE(priv->hw_vlan_count);
	data[5] = rtl8196e_mib_read(port, RTL8196E_MIB_IFINOCTETS);
	data[6] = rtl8196e_mib_read(port, RTL8196E_MIB_IFINOCTETS + 4);
	data[7] = rtl8196e_mib_read(port, RTL8196E_MIB_IFINUCAST);
	data[8] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_MCAST);
	data[9] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_BCAST);
	data[10] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_DISCARDS);
	data[11] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_DROPS);
	data[12] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_FCS);
	data[13] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_SYMBOL);
	data[14] = rtl8196e_mib_read(port, RTL8196E_MIB_RX_PAUSE);
	data[15] = rtl8196e_mib_read(port, RTL8196E_MIB_IFOUTOCTETS);
	data[16] = rtl8196e_mib_read(port, RTL8196E_MIB_IFOUTOCTETS + 4);
	data[17] = rtl8196e_mib_read(port, RTL8196E_MIB_IFOUTUCAST);
	data[18] = rtl8196e_mib_read(port, RTL8196E_MIB_TX_MCAST);
	data[19] = rtl8196e_mib_read(port, RTL8196E_MIB_TX_BCAST);
	data[20] = rtl8196e_mib_read(port, RTL8196E_MIB_TX_DISCARDS);
	data[21] = rtl8196e_mib_read(port, RTL8196E_MIB_TX_COLLISIONS);
	data[22] = rtl8196e_mib_read(port, RTL8196E_MIB_TX_PAUSE);
	data[23] = rtl8196e_hw_read_reg(RTL8196E_PMCR);
	data[24] = rtl8196e_hw_read_reg(RTL8196E_BSCR);
	data[25] = rtl8196e_hw_read_reg(RTL8196E_EEECR);
	data[26] = rtl8196e_hw_read_reg(RTL8196E_IBCR0 + (port / 2) * 4);
	data[27] = rtl8196e_hw_read_reg(RTL8196E_QNUMCR);
	data[28] = rtl8196e_hw_read_reg(RTL8196E_WFQRCRP(port));
}

static void rtl8196e_dsa_get_stats64(struct dsa_switch *ds, int port,
				    struct rtnl_link_stats64 *s)
{
	struct rtl8196e_dsa_priv *priv = ds->priv;
	struct rtl8196e_dsa_ctr *c;

	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return;
	c = priv->ctr[port];
	spin_lock_bh(&priv->stats_lock);
	rtl8196e_dsa_update_ctr_locked(priv, port);
	s->rx_bytes = c[CTR_RX_BYTES].total;
	s->tx_bytes = c[CTR_TX_BYTES].total;
	s->rx_packets = c[CTR_RX_UCAST].total + c[CTR_RX_MCAST].total +
			c[CTR_RX_BCAST].total;
	s->tx_packets = c[CTR_TX_UCAST].total + c[CTR_TX_MCAST].total +
			c[CTR_TX_BCAST].total;
	s->multicast = c[CTR_RX_MCAST].total;
	s->rx_errors = c[CTR_RX_FCS].total + c[CTR_RX_SYMBOL].total;
	s->rx_dropped = c[CTR_RX_DROPS].total + c[CTR_RX_DISCARDS].total;
	s->tx_dropped = c[CTR_TX_DISCARDS].total;
	s->collisions = c[CTR_TX_COLLISIONS].total;
	spin_unlock_bh(&priv->stats_lock);
}

static void rtl8196e_dsa_get_pause_stats(struct dsa_switch *ds, int port,
					struct ethtool_pause_stats *pause_stats)
{
	if (port < 0 || port >= RTL8196E_NUM_PHY_PORTS)
		return;
	pause_stats->rx_pause_frames = rtl8196e_mib_read(port, RTL8196E_MIB_RX_PAUSE);
	pause_stats->tx_pause_frames = rtl8196e_mib_read(port, RTL8196E_MIB_TX_PAUSE);
}

static const struct dsa_switch_ops rtl8196e_dsa_switch_ops = {
	.get_tag_protocol	= rtl8196e_dsa_get_tag_protocol,
	.setup			= rtl8196e_dsa_setup,
	.teardown		= rtl8196e_dsa_teardown,
	.phylink_get_caps	= rtl8196e_dsa_phylink_get_caps,
	.port_enable		= rtl8196e_dsa_port_enable,
	.port_disable		= rtl8196e_dsa_port_disable,
	.port_stp_state_set	= rtl8196e_dsa_port_stp_state_set,
	.port_bridge_join	= rtl8196e_dsa_port_bridge_join,
	.port_bridge_leave	= rtl8196e_dsa_port_bridge_leave,
	.port_vlan_filtering	= rtl8196e_dsa_port_vlan_filtering,
	.port_vlan_add		= rtl8196e_dsa_port_vlan_add,
	.port_vlan_del		= rtl8196e_dsa_port_vlan_del,
	.port_fdb_add		= rtl8196e_dsa_port_fdb_add,
	.port_fdb_del		= rtl8196e_dsa_port_fdb_del,
	.port_fdb_dump		= rtl8196e_dsa_port_fdb_dump,
	.port_fast_age		= rtl8196e_dsa_port_fast_age,
	.port_max_mtu		= rtl8196e_dsa_port_max_mtu,
	.port_change_mtu	= rtl8196e_dsa_port_change_mtu,
	.get_strings		= rtl8196e_dsa_get_strings,
	.get_sset_count		= rtl8196e_dsa_get_sset_count,
	.get_ethtool_stats	= rtl8196e_dsa_get_ethtool_stats,
	.get_stats64		= rtl8196e_dsa_get_stats64,
	.get_pause_stats	= rtl8196e_dsa_get_pause_stats,
	.port_mirror_add	= rtl8196e_dsa_port_mirror_add,
	.port_mirror_del	= rtl8196e_dsa_port_mirror_del,
	.port_mdb_add		= rtl8196e_dsa_port_mdb_add,
	.port_mdb_del		= rtl8196e_dsa_port_mdb_del,
	.port_policer_add	= rtl8196e_dsa_port_policer_add,
	.port_policer_del	= rtl8196e_dsa_port_policer_del,
	.port_setup_tc		= rtl8196e_dsa_port_setup_tc,
	.support_eee		= rtl8196e_dsa_support_eee,
	.set_mac_eee		= rtl8196e_dsa_set_mac_eee,
};

/* ---- Platform driver probe / remove ---- */

static int rtl8196e_dsa_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device *parent = dev->parent;
	struct rtl8196e_dsa_priv *priv;
	struct dsa_switch *ds;
	struct mii_bus *bus;
	struct device_node *mdio_np;
	int ret;

	if (!parent)
		return -ENODEV;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->storm_percent = 100;
	mutex_init(&priv->lock);
	spin_lock_init(&priv->stats_lock);

	priv->conduit = rtl8196e_dsa_attach(parent, &rtl8196e_dsa_cbs,
					    priv, &priv->hw);
	if (IS_ERR(priv->conduit))
		return PTR_ERR(priv->conduit);

	/* Register internal MDIO bus for PHYs 0..4 */
	bus = devm_mdiobus_alloc(dev);
	if (!bus) {
		ret = -ENOMEM;
		goto err_detach;
	}
	bus->name = "rtl8196e-dsa-mdio";
	snprintf(bus->id, MII_BUS_ID_SIZE, "%s-mii", dev_name(dev));
	bus->parent = dev;
	bus->read = rtl8196e_dsa_mdio_read;
	bus->write = rtl8196e_dsa_mdio_write;
	bus->phy_mask = ~0x1fU; /* Only built-in PHYs 0..4 */
	bus->priv = priv;

	mdio_np = of_get_child_by_name(dev->of_node, "mdio");
	if (mdio_np) {
		ret = devm_of_mdiobus_register(dev, bus, mdio_np);
		of_node_put(mdio_np);
	} else {
		ret = devm_mdiobus_register(dev, bus);
	}
	if (ret) {
		dev_err(dev, "MDIO bus register failed (%d)\n", ret);
		goto err_detach;
	}
	priv->bus = bus;

	ds = devm_kzalloc(dev, sizeof(*ds), GFP_KERNEL);
	if (!ds) {
		ret = -ENOMEM;
		goto err_detach;
	}
	ds->dev = dev;
	ds->num_ports = RTL8196E_DSA_NUM_PORTS;
	ds->priv = priv;
	ds->ops = &rtl8196e_dsa_switch_ops;
	ds->phylink_mac_ops = &rtl8196e_dsa_phylink_ops;
	ds->user_mii_bus = bus;
	priv->ds = ds;

	platform_set_drvdata(pdev, priv);

	ret = device_create_file(dev, &dev_attr_storm_control);
	if (ret)
		dev_warn(dev, "storm_control sysfs failed (%d)\n", ret);

	ret = dsa_register_switch(ds);
	if (ret) {
		dev_err(dev, "dsa_register_switch failed (%d)\n", ret);
		device_remove_file(dev, &dev_attr_storm_control);
		goto err_detach;
	}

	dev_info(dev, "RTL8197D/RTL8196E 5-port DSA switch registered\n");
	return 0;

err_detach:
	rtl8196e_dsa_detach(priv->conduit);
	return ret;
}

static void rtl8196e_dsa_remove(struct platform_device *pdev)
{
	struct rtl8196e_dsa_priv *priv = platform_get_drvdata(pdev);

	if (!priv)
		return;
	device_remove_file(&pdev->dev, &dev_attr_storm_control);
	dsa_unregister_switch(priv->ds);
	rtl8196e_dsa_detach(priv->conduit);
}

static const struct of_device_id rtl8196e_dsa_of_match[] = {
	{ .compatible = "realtek,rtl8196e-dsa" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, rtl8196e_dsa_of_match);

static struct platform_driver rtl8196e_dsa_driver = {
	.probe	= rtl8196e_dsa_probe,
	.remove	= rtl8196e_dsa_remove,
	.driver	= {
		.name		= "rtl8196e-dsa",
		.of_match_table	= rtl8196e_dsa_of_match,
	},
};

module_platform_driver(rtl8196e_dsa_driver);

MODULE_DESCRIPTION("Linux DSA switch driver for Realtek RTL8197D/RTL8196E");
MODULE_LICENSE("GPL");
