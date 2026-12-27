/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __LINUX_MTD_NAND_S5PV210_H
#define __LINUX_MTD_NAND_S5PV210_H

#include <linux/mtd/mtd.h>

int s5pv210_nand_write_boot_image(struct mtd_info *mtd, const void *image,
				  size_t length);
int s5pv210_nand_write_env_image(struct mtd_info *mtd, const void *image,
				 size_t length);
int s5pv210_nand_write_kernel_image(struct mtd_info *mtd, const void *image,
				    size_t length);

#endif
