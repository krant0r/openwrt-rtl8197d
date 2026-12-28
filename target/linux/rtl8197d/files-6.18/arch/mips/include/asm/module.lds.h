/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Functions of modules for the on-chip I-MEM of RTL8197D, see
 * arch/mips/realtek/imem-modules.c. A module needs -ffunction-sections for
 * this, its name must also be in scripts/Makefile.lib.
 *
 * The names come from the same profiles as those of imem-rtl8197d.lds.h. The
 * linker ignores a name that it does not find, scripts/check-imem.py shows
 * them. A function here must be smaller than a page without 64 bytes, or a
 * branch could go from the end of one page to the end of another.
 */
#ifdef CONFIG_RTL8197D_IMEM
SECTIONS {
	.text.imem 0 : ALIGN(32) {
		*rtl_pci.o(.text._rtl_pci_rx .text._rtl_pci_rx.*)
		*rtl_pci.o(.text.pci_read32_async .text.pci_write32_async)
		*rtlwifi.o(.text.rtl_is_special_data)
		*cfg80211.o(.text.ieee80211_get_hdrlen_from_skb)
		*cfg80211.o(.text.ieee80211_hdrlen)
		*mac80211.o(.text.ieee80211_next_txq)
		*mac80211.o(.text.ieee80211_txq_airtime_check)
		*mac80211.o(.text.__ieee80211_schedule_txq)
		*mac80211.o(.text.rate_control_get_rate)
		*mac80211.o(.text.sta_info_get)
		*mac80211.o(.text.sta_info_hash_lookup)
		*mac80211.o(.text.jhash .text.jhash.*)
		*mac80211.o(.text.ieee80211_get_bssid)
		*nf_flow_table.o(.text.jhash .text.jhash.*)
		*nf_flow_table.o(.text.flow_offload_hash .text.flow_offload_hash.*)
		*nf_flow_table.o(.text.flow_offload_refresh)
		*nf_flow_table.o(.text.flow_offload_get_timeout)
	}
	.text 0 : {
		*(.text .text.[0-9a-zA-Z_]*)
	}
}
#endif
