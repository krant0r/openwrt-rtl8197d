// SPDX-License-Identifier: GPL-2.0
/*
 * tag_rtl8196e.c - Zero-copy DSA tagger for Realtek RTL8197D / RTL8196E.
 *
 * RX path: handled zero-copy in rtl8196e_ring_rx_poll() via Linux's native
 *          METADATA_HW_PORT_MUX (net/dsa/tag.c), so rcv() is only a fallback.
 * TX path: appends a 4-byte software trailer (zero memmove) carrying target
 *          port and VID; rtl8196e_start_xmit() strips it before DMA flush.
 */
#include <linux/etherdevice.h>
#include <linux/if_vlan.h>
#include <linux/module.h>
#include "tag.h"

#include "rtl8196e_dsa_api.h"

#define RTL8196E_TAG_NAME	"rtl8196e"

static struct sk_buff *rtl8196e_tag_xmit(struct sk_buff *skb,
					struct net_device *dev)
{
	struct dsa_port *dp = dsa_user_to_port(dev);
	u16 vid = 0;
	__be32 *trailer;
	u32 tag;

	/* Push any hwaccel VLAN tag into the Ethernet payload so the wire
	 * bytes sent via direct TX match the exact 802.1Q header.
	 */
	if (skb_vlan_tag_present(skb)) {
		vid = skb_vlan_tag_get_id(skb);
		skb = __vlan_hwaccel_push_inside(skb);
		if (!skb)
			return NULL;
	} else if (eth_type_vlan(skb->protocol) && skb->len >= VLAN_ETH_HLEN) {
		struct vlan_ethhdr *vhdr = (struct vlan_ethhdr *)skb->data;

		vid = ntohs(vhdr->h_vlan_TCI) & VLAN_VID_MASK;
	}

	tag = ((u32)RTL8196E_TAG_MAGIC << RTL8196E_TAG_MAGIC_SHIFT) |
	      (((u32)dp->index & RTL8196E_TAG_PORT_MASK) << RTL8196E_TAG_PORT_SHIFT) |
	      (vid & RTL8196E_TAG_VID_MASK);

	trailer = skb_put(skb, RTL8196E_TAG_LEN);
	*trailer = htonl(tag);
	return skb;
}

static struct sk_buff *rtl8196e_tag_rcv(struct sk_buff *skb,
				       struct net_device *dev)
{
	/* Normal RX uses METADATA_HW_PORT_MUX in net/dsa/tag.c before calling rcv(). */
	return NULL;
}

static const struct dsa_device_ops rtl8196e_netdev_ops = {
	.name			= RTL8196E_TAG_NAME,
	.proto			= (enum dsa_tag_protocol)DSA_TAG_PROTO_RTL8196E_VALUE,
	.xmit			= rtl8196e_tag_xmit,
	.rcv			= rtl8196e_tag_rcv,
	.needed_headroom	= 0,
	.needed_tailroom	= RTL8196E_TAG_LEN,
};

MODULE_DESCRIPTION("DSA tag driver for Realtek RTL8197D/RTL8196E built-in switch");
MODULE_LICENSE("GPL");
MODULE_ALIAS("dsa_tag-id-64");
MODULE_ALIAS("dsa_tag-" RTL8196E_TAG_NAME);

module_dsa_tag_driver(rtl8196e_netdev_ops);

int rtl8196e_tag_get_proto(void)
{
	return DSA_TAG_PROTO_RTL8196E_VALUE;
}
EXPORT_SYMBOL_GPL(rtl8196e_tag_get_proto);
