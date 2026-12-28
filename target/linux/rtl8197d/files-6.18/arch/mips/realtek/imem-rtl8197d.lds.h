/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Kernel functions for the 16 KB on-chip instruction memory of RTL8197D.
 * Included by vmlinux.lds.S. Taken from timer profiles of the router serving
 * a file and forwarding a download over Wi-Fi: the most samples per byte,
 * without loops, which stay in the I-cache anyway.
 * A name the kernel does not have is ignored by the linker, so
 * scripts/check-imem.py looks for every name in the built kernel.
 */
*(.text.arch_sync_dma_for_device)
*(.text.arch_sync_dma_for_cpu)
*(.text.__local_bh_enable_ip)
*(.text.__dma_sync_single_for_device)
*(.text.ktime_get)
*(.text.get_jiffies_64)
*(.text.kfree)
*(.text.kmem_cache_alloc_node_noprof)
*(.text.generic_atomic64_add)
*(.text.__bswapsi2)
*(.text.__bswapdi2)
*(.text.skb_push)
*(.text.skb_put)
*(.text.__build_skb_around)
*(.text.__alloc_skb)
*(.text.kfree_skbmem)
*(.text.__netdev_alloc_skb)
*(.text.skb_copy_bits)
*(.text.__copy_skb_header)
*(.text.skb_release_head_state)
*(.text.skb_release_data)
*(.text.__kfree_skb)
*(.text.sk_skb_reason_drop)
*(.text.dev_get_by_index_rcu)
*(.text.is_skb_forwardable)
*(.text.dev_hard_start_xmit)
*(.text.__skb_gro_checksum_complete)
*(.text.skb_gso_transport_seglen)
*(.text.ipv4_dst_check)
*(.text.ip_send_check)
*(.text.inet_ehashfn)
*(.text.tcp_rbtree_insert)
*(.text.tcp_v4_send_check)
*(.text.rb_first)
*(.text.memcmp)

#ifdef CONFIG_CC_OPTIMIZE_FOR_SIZE
/*
 * -Os does not inline these helpers of the functions above, a call would leave
 * the I-MEM. The rest of the 16 KB, about 6 KB, is for modules: see
 * asm/module.lds.h. Their functions have more samples per byte than
 * dev_gro_receive, net_rx_action and others that were here before.
 */
*(.text.timekeeping_cycles_to_ns)
*(.text.tk_clock_read)
*(.text.slab_want_init_on_free)
*(.text.slab_want_init_on_alloc)
*(.text.memcg_kmem_online)
*(.text.__update_cpu_freelist_fast)
*(.text.virt_to_folio)
*(.text.dma_to_phys .text.dma_to_phys.*)
*(.text.csum_fold)
*(.text.__slab_build_skb)
*(.text.napi_skb_cache_get)
*(.text.sk_memalloc_socks)
*(.text.skb_free_head)
*(.text.skb_release_all)
*(.text.skb_unref)
*(.text.skb_zcopy_clear)
*(.text.netdev_start_xmit)
*(.text.__tcp_v4_send_check)
/* The next ones in the same profiles */
*(.text.__dma_sync_single_for_cpu)
*(.text.ktime_get_with_offset)
*(.text.page_frag_free)
*(.text.release_sock)
*(.text.napi_complete_done)
*(.text.tcp_mstamp_refresh)
#endif
