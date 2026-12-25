/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __ASM_MACH_REALTEK_RTL8196E_KMALLOC_H
#define __ASM_MACH_REALTEK_RTL8196E_KMALLOC_H

/*
 * Cache maintenance for non-coherent DMA works on whole D-cache lines, so a
 * kmalloc buffer aligned to the line never shares one with another object.
 * The line is 32 bytes on the RTL8197D (RLX5281) and 16 bytes on the RTL8196E
 * (RLX4181), see RLX_CACHE_LINE in arch/mips/mm/c-lexra.c.
 *
 * Without this header mach-generic/kmalloc.h sets ARCH_DMA_MINALIGN to 128,
 * and every allocation of 1 to 128 bytes takes 128 bytes.
 *
 * Based on the RTL8196E version from github.com/jnilo1/rtl8196e-linux.
 */
#ifdef CONFIG_SOC_RTL8197D
#define ARCH_DMA_MINALIGN	32
#else
#define ARCH_DMA_MINALIGN	16
#endif

#endif /* __ASM_MACH_REALTEK_RTL8196E_KMALLOC_H */
