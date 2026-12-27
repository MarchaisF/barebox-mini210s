// SPDX-License-Identifier: GPL-2.0-only

#include <bbu.h>
#include <common.h>
#include <driver.h>
#include <envfs.h>
#include <errno.h>
#include <init.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/nand_s5pv210.h>
#include <linux/sizes.h>

static int s5pv210_env_bbu_update(struct bbu_handler *handler,
				  struct bbu_data *data)
{
	struct envfs_super *super;
	struct cdev *cdev;
	struct mtd_info *mtd;
	size_t payload_size, envfs_size;
	int ret;

	if (!data->image || data->len < sizeof(*super))
		return -EINVAL;

	super = (struct envfs_super *)data->image;
	ret = envfs_check_super(super, &payload_size);
	if (ret)
		return ret;
	if (payload_size > data->len - sizeof(*super))
		return -EINVAL;
	envfs_size = sizeof(*super) + payload_size;
	ret = envfs_check_data(super, (const u8 *)data->image + sizeof(*super),
			       payload_size);
	if (ret)
		return ret;

	cdev = cdev_by_name(handler->devicefile);
	if (!cdev)
		return -ENODEV;
	mtd = cdev->mtd;
	if (!mtd || mtd->erasesize != SZ_1M || envfs_size > mtd->erasesize)
		return -EINVAL;

	ret = bbu_confirm(data);
	if (ret)
		return ret;

	return s5pv210_nand_write_env_image(mtd, data->image, envfs_size);
}

static struct bbu_handler s5pv210_env_bbu_handler = {
	.name = "s5pv210-env",
	.handler = s5pv210_env_bbu_update,
	.devicefile = "nand0",
};

static int s5pv210_env_bbu_init(void)
{
	return bbu_register_handler(&s5pv210_env_bbu_handler);
}
device_initcall(s5pv210_env_bbu_init);