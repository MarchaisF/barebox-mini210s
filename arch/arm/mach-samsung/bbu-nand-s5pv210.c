// SPDX-License-Identifier: GPL-2.0-only

#include <bbu.h>
#include <common.h>
#include <errno.h>
#include <init.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/nand_s5pv210.h>
#include <linux/sizes.h>

#define S5PV210_S5P_HEADER_SIZE	SZ_16K

static u32 s5pv210_get_le32(const u8 *data)
{
	return data[0] | (u32)data[1] << 8 | (u32)data[2] << 16 |
	       (u32)data[3] << 24;
}

static int s5pv210_bbu_nand_update(struct bbu_handler *handler,
				  struct bbu_data *data)
{
	struct cdev *cdev;
	struct mtd_info *mtd;
	const u8 *image = data->image;
	u32 checksum = 0;
	size_t index;
	int bad, ret;

	if (!image || data->len < S5PV210_S5P_HEADER_SIZE)
		return -EINVAL;
	if (s5pv210_get_le32(image) != S5PV210_S5P_HEADER_SIZE ||
	    s5pv210_get_le32(image + 4) || s5pv210_get_le32(image + 12))
		return -EINVAL;
	for (index = 16; index < S5PV210_S5P_HEADER_SIZE; index++)
		checksum += image[index];
	if (checksum != s5pv210_get_le32(image + 8))
		return -EBADMSG;

	cdev = cdev_by_name(handler->devicefile);
	if (!cdev)
		return -ENODEV;
	mtd = cdev->mtd;
	if (!mtd)
		return -EINVAL;
	if (mtd->writesize != SZ_8K || mtd->erasesize != SZ_1M ||
	    data->len > mtd->erasesize - S5PV210_S5P_HEADER_SIZE) {
		ret = -EINVAL;
		goto put_mtd;
	}

	bad = mtd_block_isbad(mtd, 0);
	if (bad) {
		ret = bad < 0 ? bad : -EIO;
		goto put_mtd;
	}

	ret = bbu_confirm(data);
	if (ret)
		goto put_mtd;

	ret = s5pv210_nand_write_boot_image(mtd, image, data->len);

put_mtd:
	return ret;
}

static struct bbu_handler s5pv210_nand_bbu_handler = {
	.name = "s5pv210-nand",
	.handler = s5pv210_bbu_nand_update,
	.devicefile = "nand0",
};

static int s5pv210_nand_bbu_init(void)
{
	return bbu_register_handler(&s5pv210_nand_bbu_handler);
}
device_initcall(s5pv210_nand_bbu_init);