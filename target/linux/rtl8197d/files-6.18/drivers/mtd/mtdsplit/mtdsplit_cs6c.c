// SPDX-License-Identifier: GPL-2.0-only
/*
 * Realtek cs6c/xs6c/cr6b and Sercomm Dual-Image (Ser\0) firmware mtdsplit parser.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/partitions.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#include "mtdsplit.h"

static int mtdsplit_parse_cs6c(struct mtd_info *master, const struct mtd_partition **pparts,
			       struct mtd_part_parser_data *data)
{
	enum mtdsplit_part_type type;
	struct mtd_partition *parts;
	size_t retlen, off, end, sq;
	u8 hdr[48];

	if (mtd_read(master, 0, sizeof(hdr), &retlen, hdr) || retlen != sizeof(hdr))
		return -EIO;

	if (memcmp(hdr, "Ser\0", 4) == 0) {
		u32 img0_start = get_unaligned_le32(hdr + 16);
		u32 img1_start = get_unaligned_le32(hdr + 40);
		u32 base_off = img0_start >= 0x100 ? img0_start - 0x100 : 0;

		if (img1_start <= base_off)
			return -ENOENT;
		off = img1_start - base_off;
		if (off >= master->size)
			return -ENOENT;
		if (mtd_check_rootfs_magic(master, off, &type) ||
		    type != MTDSPLIT_PART_TYPE_SQUASHFS)
			return -ENOENT;

		parts = kcalloc(2, sizeof(*parts), GFP_KERNEL);
		if (!parts)
			return -ENOMEM;
		parts[0].name = KERNEL_PART_NAME;
		parts[0].offset = 0;
		parts[0].size = off;
		parts[1].name = ROOTFS_PART_NAME;
		parts[1].offset = off;
		parts[1].size = master->size - off;
		*pparts = parts;
		return 2;
	}

	/* The D-Link DIR-815/AC bootloader only starts images tagged "cr6b". */
	if (memcmp(hdr, "cs6c", 4) && memcmp(hdr, "xs6c", 4) &&
	    memcmp(hdr, "cr6b", 4))
		return -ENOENT;
	end = min_t(size_t, 16 + get_unaligned_be32(hdr + 12), master->size);
	for (off = SZ_4K; off < end; off += SZ_4K)
		if (!mtd_check_rootfs_magic(master, off, &type) && type == MTDSPLIT_PART_TYPE_SQUASHFS &&
		    !mtd_get_squashfs_len(master, off, &sq) && off + sq <= end)
			break;
	if (off >= end)
		return -ENOENT;

	parts = kcalloc(2, sizeof(*parts), GFP_KERNEL);
	if (!parts)
		return -ENOMEM;
	parts[0].name = KERNEL_PART_NAME;
	parts[0].size = off;
	parts[1].name = ROOTFS_PART_NAME;
	parts[1].offset = off;
	parts[1].size = master->size - off;
	*pparts = parts;
	return 2;
}

static const struct of_device_id mtdsplit_cs6c_of_match_table[] = {
	{ .compatible = "realtek,cs6c" },
	{},
};
MODULE_DEVICE_TABLE(of, mtdsplit_cs6c_of_match_table);

static struct mtd_part_parser mtdsplit_cs6c_parser = {
	.owner = THIS_MODULE,
	.name = "cs6c-fw",
	.of_match_table = mtdsplit_cs6c_of_match_table,
	.parse_fn = mtdsplit_parse_cs6c,
	.type = MTD_PARSER_TYPE_FIRMWARE,
};
module_mtd_part_parser(mtdsplit_cs6c_parser);
