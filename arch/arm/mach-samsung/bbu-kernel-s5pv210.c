// SPDX-License-Identifier: GPL-2.0-only

#include <bbu.h>
#include <common.h>
#include <driver.h>
#include <errno.h>
#include <init.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/nand_s5pv210.h>
#include <linux/sizes.h>

#define S5PV210_ZIMAGE_HEADER_SIZE 48
#define S5PV210_ZIMAGE_MAGIC 0x016f2818

static u32 s5pv210_kernel_get_le32(const u8 *data)
{
	return data[0] | (u32)data[1] << 8 | (u32)data[2] << 16 |
	       (u32)data[3] << 24;
}

static int s5pv210_kernel_bbu_update(struct bbu_handler *handler,
				     struct bbu_data *data)
{
	struct cdev *cdev;
	struct mtd_info *mtd;
	const u8 *image = data->image;
	u32 image_end;
	int ret;

	if (!image || data->len < S5PV210_ZIMAGE_HEADER_SIZE)
		return -EINVAL;
	if (s5pv210_kernel_get_le32(image + 36) != S5PV210_ZIMAGE_MAGIC)
		return -EINVAL;

	image_end = s5pv210_kernel_get_le32(image + 44);
	if (image_end != data->len)
		return -EINVAL;

	cdev = cdev_by_name(handler->devicefile);
	if (!cdev)
		return -ENODEV;
	mtd = cdev->mtd;
	if (!mtd || mtd->writesize != SZ_8K || mtd->erasesize != SZ_1M)
		return -EINVAL;

	ret = bbu_confirm(data);
	if (ret)
		return ret;

	return s5pv210_nand_write_kernel_image(mtd, image, data->len);
}

static struct bbu_handler s5pv210_kernel_bbu_handler = {
	.name = "s5pv210-kernel",
	.handler = s5pv210_kernel_bbu_update,
	.devicefile = "nand0",
};

static int s5pv210_kernel_bbu_init(void)
{
	return bbu_register_handler(&s5pv210_kernel_bbu_handler);
}
device_initcall(s5pv210_kernel_bbu_init);