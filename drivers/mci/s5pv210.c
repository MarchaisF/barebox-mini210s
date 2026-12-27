// SPDX-License-Identifier: GPL-2.0-or-later

#include <clock.h>
#include <common.h>
#include <driver.h>
#include <errno.h>
#include <init.h>
#include <linux/bitops.h>
#include <linux/err.h>
#include <linux/sizes.h>
#include <mach/iomux.h>
#include <mach/s3c-clocks.h>
#include <mach/s3c-generic.h>
#include <mach/s3c-iomap.h>
#include <mci.h>

#include "sdhci.h"

#define S5PV210_SDMMC_CONTROL2		0x80
#define S5PV210_SDMMC_SELBASE		GENMASK(5, 4)
#define S5PV210_SDMMC_SELBASE_SCLK	(2 << 4)
#define S5PV210_SDMMC_ENCLKOUTHOLD	BIT(8)
#define S5PV210_SDMMC_CLK_SOURCE_MPLL	6
#define S5PV210_SDMMC_CLK_DIVIDER	15
#define S5PV210_SDMMC_MAX_CARD_CLOCK	25000000
#define S5PV210_SDMMC_STRIDE		SZ_1M
#define S5PV210_SDMMC_CHANNELS		4

struct s5pv210_mci {
	struct mci_host mci;
	struct sdhci sdhci;
	unsigned int id;
};

static inline struct s5pv210_mci *to_s5pv210_mci(struct mci_host *mci)
{
	return container_of(mci, struct s5pv210_mci, mci);
}

static void s5pv210_mci_setup_pins(unsigned int id)
{
	unsigned int group = 13 + id;
	unsigned int pin;
	unsigned int mode;

	for (pin = 0; pin < 7; pin++) {
		mode = PIN(group, pin) | FUNC(2);
		if (pin == 1 || pin >= 3)
			mode |= ENABLE_PU;
		s3c_gpio_mode(mode);
	}
}

static unsigned int s5pv210_mci_setup_clock(unsigned int id)
{
	unsigned int shift = id * 4;
	u32 value;
	unsigned int rate;

	value = readl(S5P_CLK_SRC4);
	value &= ~(0xf << shift);
	value |= S5PV210_SDMMC_CLK_SOURCE_MPLL << shift;
	writel(value, S5P_CLK_SRC4);

	value = readl(S5P_CLK_DIV4);
	value &= ~(0xf << shift);
	value |= S5PV210_SDMMC_CLK_DIVIDER << shift;
	writel(value, S5P_CLK_DIV4);

	value = readl(S5P_CLK_GATE_IP0) | BIT(9) | BIT(16 + id);
	writel(value, S5P_CLK_GATE_IP0);

	rate = s3c_get_mpllclk() / (S5PV210_SDMMC_CLK_DIVIDER + 1);

	return rate;
}

static int s5pv210_mci_init(struct mci_host *mci, struct device *dev)
{
	struct s5pv210_mci *host = to_s5pv210_mci(mci);
	u32 value;
	int ret;

	ret = sdhci_reset(&host->sdhci, SDHCI_RESET_ALL);
	if (ret)
		return ret;

	value = readl(host->sdhci.base + S5PV210_SDMMC_CONTROL2);
	value &= ~S5PV210_SDMMC_SELBASE;
	value |= S5PV210_SDMMC_SELBASE_SCLK | S5PV210_SDMMC_ENCLKOUTHOLD;
	writel(value, host->sdhci.base + S5PV210_SDMMC_CONTROL2);

	sdhci_write8(&host->sdhci, SDHCI_POWER_CONTROL,
		    SDHCI_POWER_330 | SDHCI_BUS_POWER_EN);
	udelay(400);

	sdhci_write32(&host->sdhci, SDHCI_INT_STATUS, ~0);
	sdhci_write32(&host->sdhci, SDHCI_INT_ENABLE, ~0);
	sdhci_write32(&host->sdhci, SDHCI_SIGNAL_ENABLE, 0);

	return 0;
}

static void s5pv210_mci_set_ios(struct mci_host *mci, struct mci_ios *ios)
{
	struct s5pv210_mci *host = to_s5pv210_mci(mci);
	u8 value;

	value = sdhci_read8(&host->sdhci, SDHCI_HOST_CONTROL);
	value &= ~(SDHCI_CTRL_4BITBUS | SDHCI_CTRL_HISPD);
	if (ios->bus_width == MMC_BUS_WIDTH_4)
		value |= SDHCI_CTRL_4BITBUS;
	if (ios->clock > 26000000)
		value |= SDHCI_CTRL_HISPD;
	sdhci_write8(&host->sdhci, SDHCI_HOST_CONTROL, value);

	sdhci_set_clock(&host->sdhci, ios->clock, host->sdhci.max_clk);
}

static int s5pv210_mci_wait_for_done(struct s5pv210_mci *host, u32 mask,
				     struct mci_cmd *cmd)
{
	u64 start = get_time_ns();
	u32 status;

	do {
		status = sdhci_read32(&host->sdhci, SDHCI_INT_STATUS);
		if (status & SDHCI_INT_ERROR) {
			dev_dbg(host->mci.hw_dev,
				"SDHCI command %u failed (status %08x)\n",
				cmd->cmdidx, status);
			return -EIO;
		}
		if ((status & mask) == mask)
			return 0;
	} while (!is_timeout(start, 1000 * MSECOND));

	dev_dbg(host->mci.hw_dev, "SDHCI command %u timed out (mask %08x)\n",
		cmd->cmdidx, mask);
	return -ETIMEDOUT;
}

static int s5pv210_mci_send_cmd(struct mci_host *mci, struct mci_cmd *cmd,
				struct mci_data *data)
{
	struct s5pv210_mci *host = to_s5pv210_mci(mci);
	u32 mask, command, xfer;
	int ret;

	mask = SDHCI_CMD_INHIBIT_CMD;
	if (cmd->cmdidx != MMC_CMD_STOP_TRANSMISSION)
		mask |= SDHCI_CMD_INHIBIT_DATA;
	ret = wait_on_timeout(10 * MSECOND,
			      !(sdhci_read32(&host->sdhci,
					     SDHCI_PRESENT_STATE) & mask));
	if (ret)
		return ret;

	sdhci_write32(&host->sdhci, SDHCI_INT_STATUS, ~0);
	mask = SDHCI_INT_CMD_COMPLETE;
	if (data && data->flags == MMC_DATA_READ)
		mask |= SDHCI_INT_DATA_AVAIL;
	if (data && (cmd->resp_type & MMC_RSP_BUSY))
		mask |= SDHCI_INT_XFER_COMPLETE;

	sdhci_set_cmd_xfer_mode(&host->sdhci, cmd, data, false,
				&command, &xfer);
	sdhci_write8(&host->sdhci, SDHCI_TIMEOUT_CONTROL, 0xe);
	if (data) {
		sdhci_write16(&host->sdhci, SDHCI_TRANSFER_MODE, xfer);
		sdhci_write16(&host->sdhci, SDHCI_BLOCK_SIZE,
			      SDHCI_DMA_BOUNDARY_512K |
			      SDHCI_TRANSFER_BLOCK_SIZE(data->blocksize));
		sdhci_write16(&host->sdhci, SDHCI_BLOCK_COUNT, data->blocks);
	}
	sdhci_write32(&host->sdhci, SDHCI_ARGUMENT, cmd->cmdarg);
	sdhci_write16(&host->sdhci, SDHCI_COMMAND, command);

	ret = s5pv210_mci_wait_for_done(host, mask, cmd);
	if (ret)
		goto reset;

	sdhci_read_response(&host->sdhci, cmd);
	sdhci_write32(&host->sdhci, SDHCI_INT_STATUS, mask);
	if (cmd->resp_type & MMC_RSP_BUSY) {
		ret = wait_on_timeout(10 * SECOND,
				      !(sdhci_read32(&host->sdhci,
						     SDHCI_PRESENT_STATE) &
					SDHCI_CMD_INHIBIT_DATA));
		if (ret) {
			dev_dbg(host->mci.hw_dev,
				"SDHCI command %u busy timeout\n", cmd->cmdidx);
			goto reset;
		}
	}
	if (data)
		ret = sdhci_transfer_data_pio(&host->sdhci, data);

reset:
	if (ret) {
		sdhci_reset(&host->sdhci, SDHCI_RESET_CMD);
		sdhci_reset(&host->sdhci, SDHCI_RESET_DATA);
	}
	sdhci_write32(&host->sdhci, SDHCI_INT_STATUS, ~0);

	return ret;
}

static int s5pv210_mci_card_present(struct mci_host *mci)
{
	struct s5pv210_mci *host = to_s5pv210_mci(mci);

	return !!(sdhci_read32(&host->sdhci, SDHCI_PRESENT_STATE) &
		  SDHCI_CARD_PRESENT);
}

static int s5pv210_mci_probe(struct device *dev)
{
	struct resource *iores;
	struct s5pv210_mci *host;
	struct mci_host *mci;
	resource_size_t offset;
	unsigned int rate;
	int ret;

	iores = dev_request_mem_resource(dev, 0);
	if (IS_ERR(iores))
		return PTR_ERR(iores);
	if (iores->start < S5PV210_SDMMC0_BASE)
		return -EINVAL;

	offset = iores->start - S5PV210_SDMMC0_BASE;
	if (offset % S5PV210_SDMMC_STRIDE ||
	    offset / S5PV210_SDMMC_STRIDE >= S5PV210_SDMMC_CHANNELS)
		return -EINVAL;

	host = xzalloc(sizeof(*host));
	host->id = offset / S5PV210_SDMMC_STRIDE;
	mci = &host->mci;
	host->sdhci.base = IOMEM(iores->start);
	host->sdhci.mci = mci;
	mci->hw_dev = dev;

	s5pv210_mci_setup_pins(host->id);
	rate = s5pv210_mci_setup_clock(host->id);
	if (!rate) {
		ret = -EINVAL;
		goto free_host;
	}
	host->sdhci.max_clk = rate;

	ret = sdhci_reset(&host->sdhci, SDHCI_RESET_ALL);
	if (ret)
		goto free_host;

	mci->host_caps = MMC_CAP_4_BIT_DATA;
	mci->max_req_size = 512;
	mci->disable_wp = true;
	mci->init = s5pv210_mci_init;
	mci->set_ios = s5pv210_mci_set_ios;
	mci->send_cmd = s5pv210_mci_send_cmd;
	mci->card_present = s5pv210_mci_card_present;

	ret = sdhci_setup_host(&host->sdhci);
	if (ret)
		goto free_host;
	mci->f_max = min_t(unsigned int, host->sdhci.max_clk,
			   S5PV210_SDMMC_MAX_CARD_CLOCK);
	mci->f_min = host->sdhci.max_clk / SDHCI_MAX_DIV_SPEC_200;
	dev->priv = host;

	ret = mci_register(mci);
	if (ret)
		goto free_host;

	dev_info(dev, "S5PV210 SD/MMC host %u input %u Hz, card max %u Hz\n",
		 host->id, host->sdhci.max_clk, mci->f_max);
	return 0;

free_host:
	free(host);
	return ret;
}

static const struct of_device_id s5pv210_mci_dt_ids[] = {
	{ .compatible = "samsung,s5pv210-sdhci" },
	{ /* sentinel */ }
};

static struct driver s5pv210_mci_driver = {
	.name = "s5pv210-mci",
	.probe = s5pv210_mci_probe,
	.of_compatible = DRV_OF_COMPAT(s5pv210_mci_dt_ids),
};
device_platform_driver(s5pv210_mci_driver);