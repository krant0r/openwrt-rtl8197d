/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_MACH_REALTEK_IMEM_H
#define _ASM_MACH_REALTEK_IMEM_H

#include <linux/types.h>

#define RTL8197D_IMEM_SIZE	0x4000

/* The window that the on-chip I-MEM covers, aligned to its size */
extern char __iram[];
/* The part of it that the kernel leaves to modules, up to the end */
extern char __iram_mod_start[];

void rtl8197d_imem_refill(void);

#endif
