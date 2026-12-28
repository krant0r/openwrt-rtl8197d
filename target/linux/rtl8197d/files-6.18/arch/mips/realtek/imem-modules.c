// SPDX-License-Identifier: GPL-2.0
/*
 * Hot functions of modules in the on-chip instruction memory of RTL8197D.
 *
 * The I-MEM covers one window of 16 KB in the kernel image. The kernel functions
 * of imem-rtl8197d.lds.h do not fill it. The module loader puts the section
 * .text.imem of a module into the rest, before it applies the relocations, or
 * leaves it in the memory of the module if there is no room.
 *
 * Parameters, on the kernel command line or in /sys/module/imem/parameters:
 *   imem.on       use the I-MEM; 0 fetches the same code from RAM
 *   imem.modules  place functions of the modules that are loaded from now on
 */

#include <linux/bitmap.h>
#include <linux/kernel.h>
#include <linux/moduleloader.h>
#include <linux/moduleparam.h>
#include <linux/spinlock.h>

#include <asm/mach-realtek/imem.h>

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "imem."

#define IMEM_UNIT	32		/* one line of the I-cache */
#define IMEM_UNITS	(RTL8197D_IMEM_SIZE / IMEM_UNIT)

void _imem_load(void *start);

static bool imem_on = true;
static bool imem_modules;
static DEFINE_SPINLOCK(imem_lock);
static DECLARE_BITMAP(imem_used, IMEM_UNITS);

void rtl8197d_imem_refill(void)
{
	if (imem_on)
		_imem_load(__iram);
}

static int imem_on_set(const char *val, const struct kernel_param *kp)
{
	int ret = param_set_bool(val, kp);

	if (!ret)
		_imem_load(imem_on ? __iram : NULL);
	return ret;
}

static const struct kernel_param_ops imem_on_ops = {
	.flags = KERNEL_PARAM_OPS_FL_NOARG,
	.set = imem_on_set,
	.get = param_get_bool,
};
module_param_cb(on, &imem_on_ops, &imem_on, 0644);
module_param_named(modules, imem_modules, bool, 0644);

static unsigned int imem_first_unit(void)
{
	return DIV_ROUND_UP(__iram_mod_start - __iram, IMEM_UNIT);
}

/* Room for the code of a module, or NULL. The caller flushes the caches. */
void *module_imem_alloc(const char *name, unsigned long size, unsigned long align)
{
	unsigned long units = DIV_ROUND_UP(size, IMEM_UNIT);
	unsigned long unit, flags;

	if (!READ_ONCE(imem_modules) || !size || size > RTL8197D_IMEM_SIZE ||
	    align > IMEM_UNIT)
		return NULL;

	spin_lock_irqsave(&imem_lock, flags);
	unit = bitmap_find_next_zero_area(imem_used, IMEM_UNITS,
					  imem_first_unit(), units, 0);
	if (unit < IMEM_UNITS)
		bitmap_set(imem_used, unit, units);
	spin_unlock_irqrestore(&imem_lock, flags);

	if (unit >= IMEM_UNITS) {
		pr_info("imem: %s: no room for %lu bytes\n", name, size);
		return NULL;
	}
	pr_info("imem: %s: %lu bytes at %08lx\n", name, size,
		(unsigned long)__iram + unit * IMEM_UNIT);
	return __iram + unit * IMEM_UNIT;
}

void module_imem_free(void *base, unsigned long size)
{
	unsigned long flags;

	if (!base)
		return;

	spin_lock_irqsave(&imem_lock, flags);
	bitmap_clear(imem_used, ((char *)base - __iram) / IMEM_UNIT,
		     DIV_ROUND_UP(size, IMEM_UNIT));
	spin_unlock_irqrestore(&imem_lock, flags);
}
