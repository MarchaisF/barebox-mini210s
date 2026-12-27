#include <common.h>
#include <bootsource.h>
#include <clock.h>
#include <command.h>
#include <crc.h>
#include <driver.h>
#include <fs.h>
#include <getopt.h>
#include <io.h>
#include <malloc.h>
#include <param.h>
#include <progress.h>
#include <linux/bch.h>
#include <linux/bitops.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/nand.h>
#include <linux/mtd/nand_s5pv210.h>
#include <linux/mtd/rawnand.h>
#include <linux/sizes.h>
#include <mach/s3c-clocks.h>
#include <mach/s3c-iomap.h>

#include "internals.h"

#define S5PV210_NFCONF			0x00000
#define S5PV210_NFCONT			0x00004
#define S5PV210_NFCMD			0x00008
#define S5PV210_NFADDR			0x0000c
#define S5PV210_NFDATA			0x00010
#define S5PV210_NFSBLK			0x00020
#define S5PV210_NFEBLK			0x00024
#define S5PV210_NFSTAT			0x00028
#define S5PV210_NFECCCONF		0x20000
#define S5PV210_NFECCCONT		0x20020
#define S5PV210_NFECCSTAT		0x20030
#define S5PV210_NFECCSECSTAT		0x20040
#define S5PV210_NFECCPRGECC		0x20090
#define S5PV210_NFECCERL		0x200c0
#define S5PV210_NFECCERP		0x200f0
#define S5PV210_NFCONT_ENABLE		BIT(0)
#define S5PV210_NFCONT_CS0		BIT(1)
#define S5PV210_NFCONT_CS_MASK		(BIT(1) | BIT(2) | BIT(22) | BIT(23))
#define S5PV210_NFCONT_INIT_SECC	BIT(4)
#define S5PV210_NFCONT_INIT_MECC	BIT(5)
#define S5PV210_NFCONT_ECC_LOCK	BIT(7)
#define S5PV210_NFCONT_LOCK		BIT(16)
#define S5PV210_NFCONT_LOCK_TIGHT	BIT(17)
#define S5PV210_NFCONF_ADDR_CYCLE	BIT(1)
#define S5PV210_NFSTAT_READY		BIT(0)
#define S5PV210_NFSTAT_ILLEGAL_ACCESS	BIT(5)
#define S5PV210_NFSTAT_CLEAR		(BIT(4) | BIT(5))
#define S5PV210_NFCONF_EXT_ECC		(BIT(23) | BIT(24))
#define S5PV210_NFCONF_MLC		BIT(3)
#define S5PV210_NFCONF_PAGE_2K		BIT(2)
#define S5PV210_NFECCCONT_INIT		BIT(2)
#define S5PV210_NFECCCONT_ENCODE	BIT(16)
#define S5PV210_NFECCSTAT_FREE		BIT(8)
#define S5PV210_NFECCSTAT_DECODE_DONE	BIT(24)
#define S5PV210_NFECCSTAT_ENCODE_DONE	BIT(25)
#define S5PV210_NFECCSTAT_BUSY		BIT(31)
#define S5PV210_NAND_CLOCK_GATE	(BIT(28) | BIT(24))
#define S5PV210_NAND_TIMING_MASK	0xfff0
#define S5PV210_NAND_TIMING_SLOW	0xfff0

#define S5PV210_NAND_PAGE_SIZE		8192
#define S5PV210_NAND_OOB_SIZE		640
#define S5PV210_NAND_ECC_STEP		512
#define S5PV210_NAND_ECC_SLOT		28
#define S5PV210_NAND_ECC_PARITY		26
#define S5PV210_NAND_ECC_STRENGTH	16
#define S5PV210_NAND_ECC_OFFSET		36
#define S5PV210_NAND_OOB_READ_ATTEMPTS	3
#define S5PV210_NAND_ROM_PAGE_DATA	SZ_4K
#define S5PV210_NAND_ROM_PAGES		4
#define S5PV210_NAND_ROM_PARITY_OFFSET	(S5PV210_NAND_ROM_PAGE_DATA + 12)
#define S5PV210_NAND_ROM_PARITY_SIZE	(S5PV210_NAND_ROM_PAGE_DATA / \
					 S5PV210_NAND_ECC_STEP * S5PV210_NAND_ECC_PARITY)
#define S5PV210_NAND_ROM_TRAILER_SIZE	(12 + S5PV210_NAND_ROM_PARITY_SIZE)
#define S5PV210_NAND_BOOT_ECC_BYTES	13
#define S5PV210_NAND_ROM_ECC_OFFSET	12
#define S5PV210_NAND_BOOT_ECC_OFFSET	40
#define S5PV210_NAND_BOOT_ECC_STRENGTH	8
#define S5PV210_NAND_META_OFFSET	4
#define S5PV210_NAND_META_SIZE		32
#define S5PV210_NAND_META_ECC		484
#define S5PV210_BCH40_STEP		1024
#define S5PV210_BCH40_STRENGTH		40
#define S5PV210_BCH40_DATA_BYTES	70
#define S5PV210_BCH40_DATA_OFFSET	36
#define S5PV210_BCH40_TAG_STRENGTH	16
#define S5PV210_BCH40_TAG_BYTES		26
#define S5PV210_BCH40_TAG_OFFSET	596
#define S5PV210_NAND_ROOTFS_FIRST_PEB	16
#define S5PV210_NAND_YAFFS_OOB_SIZE	64
#define S5PV210_NAND_YAFFS_RECORD_SIZE	(S5PV210_NAND_PAGE_SIZE + \
					 S5PV210_NAND_YAFFS_OOB_SIZE)
#define S5PV210_NAND_SAMSUNG_ID	0xec
#define S5PV210_NAND_DEVICE_ID		0xd7
#define S5PV210_NAND_ENV_FIRST_PEB	1
#define S5PV210_NAND_ENV_PEB_COUNT	3
#define S5PV210_NAND_KERNEL_FIRST_PEB	4
#define S5PV210_NAND_KERNEL_PEB_COUNT	10

struct s5pv210_nand {
	struct nand_chip chip;
	struct nand_controller controller;
	struct device *dev;
	void __iomem *regs;
	bool command_blocked;
	struct bch_control *bch_data;
	struct bch_control *bch_tags;
	u8 bch_data_mask[S5PV210_BCH40_DATA_BYTES];
	u8 bch_tag_mask[S5PV210_BCH40_TAG_BYTES];
};

static struct driver s5pv210_nand_driver;


static bool s5pv210_command_allowed(int command)
{
	switch (command) {
	case NAND_CMD_READ0:
	case NAND_CMD_READ1:
	case NAND_CMD_READOOB:
	case NAND_CMD_READSTART:
	case NAND_CMD_RNDOUT:
	case NAND_CMD_RNDOUTSTART:
	case NAND_CMD_READID:
	case NAND_CMD_STATUS:
	case NAND_CMD_PARAM:
	case NAND_CMD_GET_FEATURES:
	case NAND_CMD_RESET:
		return true;
	case NAND_CMD_SEQIN:
	case NAND_CMD_PAGEPROG:
	case NAND_CMD_ERASE1:
	case NAND_CMD_ERASE2:
		return IS_ENABLED(CONFIG_MTD_WRITE) ||
		       IS_ENABLED(CONFIG_NAND_S5PV210_BOOT_WRITE) ||
		       IS_ENABLED(CONFIG_NAND_S5PV210_ENV_WRITE) ||
		       IS_ENABLED(CONFIG_NAND_S5PV210_KERNEL_WRITE) ||
		       IS_ENABLED(CONFIG_CMD_NAND_S5PV210_LLF);
	default:
		return false;
	}
}

static void s5pv210_cmd_ctrl(struct nand_chip *chip, int command,
			     unsigned int control)
{
	struct s5pv210_nand *host = chip->priv;

	if (command == NAND_CMD_NONE)
		return;

	if (control & NAND_CLE) {
		host->command_blocked = !s5pv210_command_allowed(command);
		if (host->command_blocked) {
			dev_err(host->dev, "refusing NAND command 0x%02x\n", command);
			return;
		}
		writeb(command, host->regs + S5PV210_NFCMD);
	} else if ((control & NAND_ALE) && !host->command_blocked) {
		writeb(command, host->regs + S5PV210_NFADDR);
	}
}

static u8 s5pv210_read_byte(struct nand_chip *chip)
{
	struct s5pv210_nand *host = chip->priv;

	return readb(host->regs + S5PV210_NFDATA);
}

static void s5pv210_write_forbidden(struct nand_chip *chip, const u8 *buf,
				    int length)
{
	struct s5pv210_nand *host = chip->priv;

	dev_err(host->dev, "refusing NAND data write\n");
}

static void s5pv210_read_buf(struct nand_chip *chip, u8 *buf, int len)
{
	struct s5pv210_nand *host = chip->priv;
	void __iomem *nfdata = host->regs + S5PV210_NFDATA;

	if (((uintptr_t)buf & 3) == 0 && len >= 4) {
		int words = len >> 2;
		readsl(nfdata, buf, words);
		buf += words << 2;
		len &= 3;
	}
	while (len-- > 0)
		*buf++ = readb(nfdata);
}

static bool s5pv210_all_ff_fast(const u8 *buf, unsigned int len)
{
	if (((uintptr_t)buf & 3) == 0) {
		const u32 *w = (const u32 *)buf;
		unsigned int words = len >> 2;
		while (words--)
			if (*w++ != 0xffffffffU)
				return false;
		buf = (const u8 *)w;
		len &= 3;
	}
	while (len--)
		if (*buf++ != 0xff)
			return false;
	return true;
}

static void s5pv210_write_buf(struct nand_chip *chip, const u8 *buf,
			      int length)
{
	struct s5pv210_nand *host = chip->priv;

	while (length--)
		writeb(*buf++, host->regs + S5PV210_NFDATA);
}


static void s5pv210_select_chip(struct nand_chip *chip, int target)
{
	struct s5pv210_nand *host = chip->priv;
	u32 value = readl(host->regs + S5PV210_NFCONT);

	value |= S5PV210_NFCONT_CS_MASK;
	if (target == 0)
		value &= ~S5PV210_NFCONT_CS0;

	writel(value, host->regs + S5PV210_NFCONT);
}

static int s5pv210_dev_ready(struct nand_chip *chip)
{
	struct s5pv210_nand *host = chip->priv;

	return !!(readl(host->regs + S5PV210_NFSTAT) & S5PV210_NFSTAT_READY);
}

static int s5pv210_encode_chunk(struct nand_chip *chip, const u8 *data,
				unsigned int length, u8 *parity)
{
	struct s5pv210_nand *host = chip->priv;
	u32 value, status;
	uint64_t start;
	unsigned int index, byte;
	int ret;

	if (!length || length > S5PV210_NAND_ECC_STEP)
		return -EINVAL;

	value = readl(host->regs + S5PV210_NFCONF) | S5PV210_NFCONF_EXT_ECC;
	writel(value, host->regs + S5PV210_NFCONF);
	writel(((length - 1) << 16) | 5, host->regs + S5PV210_NFECCCONF);

	value = readl(host->regs + S5PV210_NFECCCONT);
	value |= S5PV210_NFECCCONT_ENCODE;
	writel(value, host->regs + S5PV210_NFECCCONT);
	writel(S5PV210_NFSTAT_CLEAR, host->regs + S5PV210_NFSTAT);
	writel(S5PV210_NFECCSTAT_DECODE_DONE |
	       S5PV210_NFECCSTAT_ENCODE_DONE,
	       host->regs + S5PV210_NFECCSTAT);

	value = readl(host->regs + S5PV210_NFCONT);
	writel(value & ~S5PV210_NFCONT_ECC_LOCK,
	       host->regs + S5PV210_NFCONT);
	value = readl(host->regs + S5PV210_NFECCCONT);
	writel(value | S5PV210_NFECCCONT_INIT,
	       host->regs + S5PV210_NFECCCONT);

	ret = nand_write_data_op(chip, data, length, false);
	value = readl(host->regs + S5PV210_NFCONT);
	writel(value | S5PV210_NFCONT_ECC_LOCK,
	       host->regs + S5PV210_NFCONT);
	if (ret)
		return ret;

	start = get_time_ns();
	do {
		status = readl(host->regs + S5PV210_NFECCSTAT);
		if ((status & S5PV210_NFECCSTAT_ENCODE_DONE) &&
		    !(status & S5PV210_NFECCSTAT_BUSY))
			break;
	} while (!is_timeout(start, 100 * MSECOND));

	if (!(status & S5PV210_NFECCSTAT_ENCODE_DONE) ||
	    (status & S5PV210_NFECCSTAT_BUSY))
		return -ETIMEDOUT;

	writel(S5PV210_NFECCSTAT_ENCODE_DONE,
	       host->regs + S5PV210_NFECCSTAT);

	for (index = 0; index < S5PV210_NAND_ECC_SLOT / 4; index++) {
		value = readl(host->regs + S5PV210_NFECCPRGECC + index * 4);
		if (index == S5PV210_NAND_ECC_SLOT / 4 - 1)
			value |= 0xffff0000;
		for (byte = 0; byte < 4; byte++)
			parity[index * 4 + byte] = value >> (byte * 8);
	}

	return 0;
}

static void s5pv210_bch40_make_mask(struct bch_control *bch, unsigned int length,
				    u8 *scratch, u8 *mask)
{
	unsigned int i;

	memset(scratch, 0xff, length);
	memset(mask, 0, bch->ecc_bytes);
	encode_bch(bch, scratch, length, mask);
	for (i = 0; i < bch->ecc_bytes; i++)
		mask[i] ^= 0xff;
}

static void s5pv210_bch40_codec_free(struct s5pv210_nand *host)
{
	if (host->bch_tags) {
		free_bch(host->bch_tags);
		host->bch_tags = NULL;
	}
	if (host->bch_data) {
		free_bch(host->bch_data);
		host->bch_data = NULL;
	}
}

static int s5pv210_bch40_codec_init(struct s5pv210_nand *host)
{
	u8 *scratch;

	host->bch_data = init_bch(14, S5PV210_BCH40_STRENGTH, 0);
	if (!host->bch_data)
		return -ENOMEM;
	host->bch_tags = init_bch(13, S5PV210_BCH40_TAG_STRENGTH, 0);
	if (!host->bch_tags) {
		s5pv210_bch40_codec_free(host);
		return -ENOMEM;
	}
	if (host->bch_data->ecc_bytes != S5PV210_BCH40_DATA_BYTES ||
	    host->bch_tags->ecc_bytes != S5PV210_BCH40_TAG_BYTES) {
		s5pv210_bch40_codec_free(host);
		return -EINVAL;
	}
	scratch = malloc(S5PV210_BCH40_STEP);
	if (!scratch) {
		s5pv210_bch40_codec_free(host);
		return -ENOMEM;
	}
	s5pv210_bch40_make_mask(host->bch_data, S5PV210_BCH40_STEP,
				scratch, host->bch_data_mask);
	s5pv210_bch40_make_mask(host->bch_tags, S5PV210_NAND_META_SIZE,
				scratch, host->bch_tag_mask);
	free(scratch);
	return 0;
}

static void s5pv210_bch40_encode_step(struct bch_control *bch, const u8 *data,
				      unsigned int length, const u8 *mask,
				      u8 *ecc)
{
	unsigned int i;

	memset(ecc, 0, bch->ecc_bytes);
	encode_bch(bch, data, length, ecc);
	for (i = 0; i < bch->ecc_bytes; i++)
		ecc[i] ^= mask[i];
}

static int s5pv210_bch40_decode_step(struct bch_control *bch, u8 *data,
				     unsigned int length, const u8 *mask,
				     u8 *ecc)
{
	unsigned int locations[S5PV210_BCH40_STRENGTH];
	u8 unmasked[S5PV210_BCH40_DATA_BYTES];
	unsigned int i, pos, count;
	int ret;

	for (i = 0; i < bch->ecc_bytes; i++)
		unmasked[i] = ecc[i] ^ mask[i];
	ret = decode_bch(bch, data, length, unmasked, NULL, NULL, locations);
	if (ret < 0)
		return ret;
	count = ret;
	if (count > bch->t)
		return -EBADMSG;
	for (i = 0; i < count; i++) {
		if (locations[i] >= (length + bch->ecc_bytes) * 8)
			return -EBADMSG;
	}
	for (i = 0; i < count; i++) {
		pos = locations[i];
		if (pos < length * 8) {
			data[pos / 8] ^= 1U << (pos % 8);
		} else {
			pos -= length * 8;
			ecc[pos / 8] ^= 1U << (pos % 8);
		}
	}
	return ret;
}

static void s5pv210_bch40_encode_page(struct s5pv210_nand *host,
				      const u8 *data, u8 *oob)
{
	unsigned int step;

	memset(oob, 0xff, S5PV210_NAND_META_OFFSET);
	memset(oob + S5PV210_BCH40_TAG_OFFSET + S5PV210_BCH40_TAG_BYTES, 0xff,
	       S5PV210_NAND_OOB_SIZE -
	       (S5PV210_BCH40_TAG_OFFSET + S5PV210_BCH40_TAG_BYTES));
	for (step = 0; step < S5PV210_NAND_PAGE_SIZE / S5PV210_BCH40_STEP; step++)
		s5pv210_bch40_encode_step(host->bch_data,
			data + step * S5PV210_BCH40_STEP, S5PV210_BCH40_STEP,
			host->bch_data_mask,
			oob + S5PV210_BCH40_DATA_OFFSET +
			step * S5PV210_BCH40_DATA_BYTES);
	s5pv210_bch40_encode_step(host->bch_tags,
		oob + S5PV210_NAND_META_OFFSET, S5PV210_NAND_META_SIZE,
		host->bch_tag_mask, oob + S5PV210_BCH40_TAG_OFFSET);
}

static int s5pv210_write_page(struct nand_chip *chip, const u8 *buf,
			      int oob_required, int page)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	u8 status;
	u32 nfstat;
	int ret;

	if (!oob_required)
		memset(chip->oob_poi, 0xff, mtd->oobsize);
	s5pv210_bch40_encode_page(host, buf, chip->oob_poi);

	ret = nand_prog_page_begin_op(chip, page, 0, buf, mtd->writesize);
	if (ret)
		return ret;
	ret = nand_write_data_op(chip, chip->oob_poi, mtd->oobsize, false);
	if (ret)
		goto abort_program;
	ret = nand_prog_page_end_op(chip);
	if (ret)
		goto abort_program;

	nfstat = readl(host->regs + S5PV210_NFSTAT);
	if (nfstat & S5PV210_NFSTAT_ILLEGAL_ACCESS) {
		dev_err(host->dev,
			"NAND controller rejected page %d: NFSTAT=%08x NFSBLK=%08x NFEBLK=%08x\n",
			page, nfstat, readl(host->regs + S5PV210_NFSBLK),
			readl(host->regs + S5PV210_NFEBLK));
		ret = -EACCES;
		goto abort_program;
	}
	ret = nand_status_op(chip, &status);
	if (ret)
		goto abort_program;
	if (status & NAND_STATUS_FAIL) {
		dev_err(host->dev, "NAND page %d program status %02x\n",
			page, status);
		ret = -EIO;
		goto abort_program;
	}
	return 0;

abort_program:
	nand_reset_op(chip);
	return ret;
}

static int s5pv210_read_raw_page(struct nand_chip *chip, u8 *buf,
				 int oob_required, int page);
static int s5pv210_read_page(struct nand_chip *chip, u8 *buf,
			     int oob_required, int page);

static int s5pv210_verify_bch40_page(struct nand_chip *chip, unsigned int page,
				     const u8 *expected_data,
				     const u8 *expected_tags, u8 *verify,
				     unsigned int *max_data_bf_out,
				     unsigned int *tag_bf_out)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	unsigned int step, max_data_bf = 0;
	int ret;

	ret = s5pv210_read_raw_page(chip, verify, 1, page);
	if (ret)
		return ret;
	for (step = 0; step < S5PV210_NAND_PAGE_SIZE / S5PV210_BCH40_STEP; step++) {
		ret = s5pv210_bch40_decode_step(host->bch_data,
			verify + step * S5PV210_BCH40_STEP, S5PV210_BCH40_STEP,
			host->bch_data_mask,
			chip->oob_poi + S5PV210_BCH40_DATA_OFFSET +
			step * S5PV210_BCH40_DATA_BYTES);
		if (ret < 0)
			return ret;
		if ((unsigned int)ret > max_data_bf)
			max_data_bf = ret;
	}
	ret = s5pv210_bch40_decode_step(host->bch_tags,
		chip->oob_poi + S5PV210_NAND_META_OFFSET, S5PV210_NAND_META_SIZE,
		host->bch_tag_mask, chip->oob_poi + S5PV210_BCH40_TAG_OFFSET);
	if (ret < 0)
		return ret;
	if (max_data_bf_out)
		*max_data_bf_out = max_data_bf;
	if (tag_bf_out)
		*tag_bf_out = ret;
	if (memcmp(verify, expected_data, mtd->writesize))
		return -EIO;
	if (expected_tags &&
	    memcmp(chip->oob_poi + S5PV210_NAND_META_OFFSET,
		   expected_tags, S5PV210_NAND_META_SIZE))
		return -EIO;
	return 0;
}

static int s5pv210_decode_chunk(struct nand_chip *chip, unsigned int column,
				u8 *data, unsigned int length, u8 *parity);

static int s5pv210_verify_boot_page(struct nand_chip *chip, unsigned int page,
		const u8 *data, u8 *verify, u8 *oob_verify,
		const u8 *expected_oob, bool report_corrections,
		unsigned int *corrected_errors)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	u8 parity[S5PV210_NAND_ECC_SLOT];
	unsigned int data_length = page < S5PV210_NAND_ROM_PAGES ?
		S5PV210_NAND_ROM_PAGE_DATA : mtd->writesize;
	unsigned int sector, index, attempt;
	bool strict_oob_match;
	int ret;

	if (page < S5PV210_NAND_ROM_PAGES) {
		ret = nand_read_page_op(chip, page, S5PV210_NAND_ROM_PAGE_DATA,
			verify + S5PV210_NAND_ROM_PAGE_DATA,
			S5PV210_NAND_ROM_TRAILER_SIZE);
		if (ret || !s5pv210_dev_ready(chip))
			return ret ? ret : -ETIMEDOUT;
		for (index = S5PV210_NAND_ROM_PAGE_DATA;
		     index < S5PV210_NAND_ROM_PAGE_DATA +
			     S5PV210_NAND_ROM_TRAILER_SIZE; index++) {
			if (data[index] == verify[index])
				continue;
			dev_err(host->dev,
				"boot page %u: ROM data mismatch at %04x, wrote %02x read %02x\n",
				page, index, data[index], verify[index]);
			return -EIO;
		}
	}

	for (attempt = 0; attempt < S5PV210_NAND_OOB_READ_ATTEMPTS; attempt++) {
		ret = nand_read_oob_op(chip, page, 0, oob_verify, mtd->oobsize);
		if (ret || !s5pv210_dev_ready(chip)) {
			if (!ret)
				ret = -ETIMEDOUT;
			dev_err(host->dev, "boot page %u: OOB readback failed: %d\n",
				page, ret);
			return ret;
		}
		strict_oob_match = true;
		if (page < S5PV210_NAND_ROM_PAGES) {
			for (index = 0; index < mtd->oobsize; index++)
				if (expected_oob[index] != oob_verify[index]) {
					strict_oob_match = false;
					break;
				}
		} else {
			for (index = 0; index < S5PV210_NAND_META_OFFSET; index++)
				if (expected_oob[index] != oob_verify[index]) {
					strict_oob_match = false;
					break;
				}
		}
		if (strict_oob_match)
			break;
		if (attempt + 1 < S5PV210_NAND_OOB_READ_ATTEMPTS)
			dev_warn(host->dev,
				 "boot page %u: OOB mismatch at %03x, wrote %02x read %02x; retrying read\n",
				 page, index, expected_oob[index], oob_verify[index]);
	}
	if (!strict_oob_match) {
		dev_err(host->dev,
			"boot page %u: OOB mismatch at %03x, wrote %02x read %02x after %u reads\n",
			page, index, expected_oob[index], oob_verify[index], attempt);
		return -EIO;
	}

	if (page >= S5PV210_NAND_ROM_PAGES) {
		ret = s5pv210_decode_chunk(chip,
			mtd->writesize + S5PV210_NAND_META_OFFSET,
			oob_verify + S5PV210_NAND_META_OFFSET,
			S5PV210_NAND_META_SIZE,
			oob_verify + S5PV210_NAND_META_ECC);
		if (ret < 0) {
			dev_err(host->dev,
				"boot page %u: metadata BCH16 readback failed: %d\n",
				page, ret);
			return ret;
		}
		if (corrected_errors)
			*corrected_errors += ret;
		if (report_corrections && ret)
			dev_warn(host->dev,
				 "boot page %u: metadata BCH16 corrected %d errors\n",
				 page, ret);
		for (index = S5PV210_NAND_META_OFFSET;
		     index < S5PV210_NAND_META_OFFSET + S5PV210_NAND_META_SIZE;
		     index++) {
			if (expected_oob[index] == oob_verify[index])
				continue;
			dev_err(host->dev,
				"boot page %u: metadata mismatch at %03x, wrote %02x read %02x\n",
				page, index, expected_oob[index], oob_verify[index]);
			return -EIO;
		}
	}

	for (sector = 0; sector < data_length / S5PV210_NAND_ECC_STEP;
	     sector++) {
		unsigned int offset = sector * S5PV210_NAND_ECC_STEP;

		if (page < S5PV210_NAND_ROM_PAGES) {
			memcpy(parity, verify + S5PV210_NAND_ROM_PARITY_OFFSET +
			       sector * S5PV210_NAND_ECC_PARITY,
			       S5PV210_NAND_ECC_PARITY);
			memset(parity + S5PV210_NAND_ECC_PARITY, 0xff,
			       S5PV210_NAND_ECC_SLOT - S5PV210_NAND_ECC_PARITY);
		} else {
			memcpy(parity, oob_verify + S5PV210_NAND_ECC_OFFSET +
			       sector * S5PV210_NAND_ECC_SLOT, sizeof(parity));
		}
		ret = s5pv210_decode_chunk(chip, offset, verify + offset,
					   S5PV210_NAND_ECC_STEP, parity);
		if (ret < 0) {
			dev_err(host->dev,
				"boot page %u sector %u: BCH16 readback failed: %d\n",
				page, sector, ret);
			return ret;
		}
		if (ret) {
			if (corrected_errors)
				*corrected_errors += ret;
			if (report_corrections)
				dev_warn(host->dev,
				 "boot page %u sector %u: BCH16 corrected %d errors\n",
				 page, sector, ret);
		}

		for (index = offset; index < offset + S5PV210_NAND_ECC_STEP;
		     index++) {
			if (data[index] == verify[index])
				continue;
			dev_err(host->dev,
				"boot page %u: BCH16 data mismatch at %04x, wrote %02x read %02x\n",
				page, index, data[index], verify[index]);
			return -EIO;
		}
	}

	return 0;
}

static int s5pv210_write_boot_page(struct nand_chip *chip, unsigned int page,
				   u8 *data, u8 *verify,
				   u8 *oob_verify)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	u8 parity[S5PV210_NAND_ECC_SLOT];
	u8 status;
	unsigned int sector, data_length = page < S5PV210_NAND_ROM_PAGES ?
		S5PV210_NAND_ROM_PAGE_DATA : mtd->writesize;
	int ret;

	memset(chip->oob_poi, 0xff, mtd->oobsize);
	ret = nand_prog_page_begin_op(chip, page, 0, NULL, 0);
	if (ret) {
		dev_err(host->dev, "boot page %u: program begin failed: %d\n",
			page, ret);
		goto abort_program;
	}

	for (sector = 0; sector < data_length / S5PV210_NAND_ECC_STEP;
	     sector++) {
		ret = s5pv210_encode_chunk(chip,
			data + sector * S5PV210_NAND_ECC_STEP,
			S5PV210_NAND_ECC_STEP, parity);
		if (ret) {
			dev_err(host->dev,
				"boot page %u: ECC encode sector %u failed: %d\n",
				page, sector, ret);
			goto abort_program;
		}
		if (page < S5PV210_NAND_ROM_PAGES)
			memcpy(data + S5PV210_NAND_ROM_PARITY_OFFSET +
			       sector * S5PV210_NAND_ECC_PARITY, parity,
			       S5PV210_NAND_ECC_PARITY);
		else
			memcpy(chip->oob_poi + S5PV210_NAND_ECC_OFFSET +
			       sector * S5PV210_NAND_ECC_SLOT, parity, sizeof(parity));
	}

	if (page < S5PV210_NAND_ROM_PAGES) {
		ret = nand_write_data_op(chip, data + S5PV210_NAND_ROM_PAGE_DATA,
			12 + S5PV210_NAND_ROM_PARITY_SIZE, false);
	} else {
		ret = nand_write_data_op(chip, chip->oob_poi,
					 S5PV210_NAND_META_OFFSET, false);
		if (ret)
			goto abort_program;
		ret = s5pv210_encode_chunk(chip,
			chip->oob_poi + S5PV210_NAND_META_OFFSET,
			S5PV210_NAND_META_SIZE, parity);
		if (ret)
			goto abort_program;
		memcpy(chip->oob_poi + S5PV210_NAND_META_ECC, parity, sizeof(parity));
		ret = nand_write_data_op(chip,
			chip->oob_poi + S5PV210_NAND_ECC_OFFSET,
			mtd->oobsize - S5PV210_NAND_ECC_OFFSET, false);
	}
	if (ret) {
		dev_err(host->dev, "boot page %u: OOB write failed: %d\n",
			page, ret);
		goto abort_program;
	}
	ret = nand_prog_page_end_op(chip);
	if (ret) {
		dev_err(host->dev, "boot page %u: program end failed: %d\n",
			page, ret);
		goto abort_program;
	}
	ret = nand_status_op(chip, &status);
	if (ret) {
		dev_err(host->dev, "boot page %u: status read failed: %d\n",
			page, ret);
		goto abort_program;
	}
	if (status & NAND_STATUS_FAIL) {
		dev_err(host->dev, "boot page %u: NAND status %02x\n",
			page, status);
		ret = -EIO;
		goto abort_program;
	}
	return s5pv210_verify_boot_page(chip, page, data, verify, oob_verify,
					 chip->oob_poi, true, NULL);

abort_program:
	nand_reset_op(chip);
	return ret;
}

int s5pv210_nand_write_boot_image(struct mtd_info *mtd, const void *image,
				  size_t length)
{
	struct nand_chip *chip;
	struct s5pv210_nand *host;
	const u8 *source = image;
	u8 *page_data, *verify, *oob_verify, *expected_oobs;
	u8 expected_rom_parity[S5PV210_NAND_ROM_PAGES][S5PV210_NAND_ROM_PARITY_SIZE];
	u8 status;
	size_t offset, page_count;
	unsigned int page = 0;
	bool target_selected = false;
	int bad, ret;

	if (!IS_ENABLED(CONFIG_NAND_S5PV210_BOOT_WRITE))
		return -EROFS;
	if (!mtd || !image || !length || mtd->parent ||
	    (mtd->type != MTD_NANDFLASH &&
	     mtd->type != MTD_MLCNANDFLASH))
		return -EINVAL;
	if (mtd->writesize != S5PV210_NAND_PAGE_SIZE ||
	    mtd->oobsize != S5PV210_NAND_OOB_SIZE ||
	    mtd->erasesize != SZ_1M || length < SZ_16K ||
	    length > mtd->erasesize - SZ_16K ||
	    S5PV210_NAND_ECC_OFFSET +
	    mtd->writesize / S5PV210_NAND_ECC_STEP *
	    S5PV210_NAND_ECC_SLOT > mtd->oobsize)
		return -EINVAL;

	chip = mtd_to_nand(mtd);
	host = chip->priv;
	page_count = S5PV210_NAND_ROM_PAGES +
		DIV_ROUND_UP(length - SZ_16K, mtd->writesize);
	page_data = kmalloc(mtd->writesize, GFP_KERNEL);
	verify = kmalloc(mtd->writesize, GFP_KERNEL);
	oob_verify = kmalloc(mtd->oobsize, GFP_KERNEL);
	expected_oobs = kmalloc(page_count * mtd->oobsize, GFP_KERNEL);
	if (!page_data || !verify || !oob_verify || !expected_oobs) {
		ret = -ENOMEM;
		goto free_buffers;
	}

	bad = mtd_block_isbad(mtd, 0);
	if (bad) {
		dev_err(host->dev, "boot PEB 0 bad-block check failed: %d\n", bad);
		ret = bad < 0 ? bad : -EIO;
		goto free_buffers;
	}

	nand_select_target(chip, 0);
	target_selected = true;
	ret = nand_erase_op(chip, 0);
	if (ret) {
		dev_err(host->dev, "boot PEB 0 erase failed: %d\n", ret);
		goto deselect_target;
	}
	ret = nand_status_op(chip, &status);
	if (ret) {
		dev_err(host->dev, "boot PEB 0 status read failed: %d\n", ret);
		goto deselect_target;
	}
	if (status & NAND_STATUS_FAIL) {
		dev_err(host->dev, "boot PEB 0 erase status %02x\n", status);
		ret = -EIO;
		goto deselect_target;
	}

	for (offset = 0; offset < length; page++) {
		size_t page_length = page < S5PV210_NAND_ROM_PAGES ?
			S5PV210_NAND_ROM_PAGE_DATA : mtd->writesize;
		size_t count = min_t(size_t, page_length, length - offset);

		memset(page_data, 0xff, mtd->writesize);
		memcpy(page_data, source + offset, count);
		ret = s5pv210_write_boot_page(chip, page, page_data, verify,
					      oob_verify);
		if (ret)
			goto deselect_target;
		if (page < S5PV210_NAND_ROM_PAGES)
			memcpy(expected_rom_parity[page],
			       page_data + S5PV210_NAND_ROM_PARITY_OFFSET,
			       S5PV210_NAND_ROM_PARITY_SIZE);
		memcpy(expected_oobs + page * mtd->oobsize, chip->oob_poi,
		       mtd->oobsize);
		offset += count;
	}

	for (offset = 0, page = 0; offset < length; page++) {
		size_t page_length = page < S5PV210_NAND_ROM_PAGES ?
			S5PV210_NAND_ROM_PAGE_DATA : mtd->writesize;
		size_t count = min_t(size_t, page_length, length - offset);

		memset(page_data, 0xff, mtd->writesize);
		memcpy(page_data, source + offset, count);
		if (page < S5PV210_NAND_ROM_PAGES)
			memcpy(page_data + S5PV210_NAND_ROM_PARITY_OFFSET,
			       expected_rom_parity[page], S5PV210_NAND_ROM_PARITY_SIZE);
		ret = s5pv210_verify_boot_page(chip, page, page_data, verify,
					       oob_verify,
					       expected_oobs + page * mtd->oobsize,
					       true, NULL);
		if (ret) {
			dev_err(host->dev, "boot page %u: final verification failed\n",
				page);
			goto deselect_target;
		}
		offset += count;
	}

	dev_info(host->dev, "updated BCH16 boot image in PEB 0 (%zu bytes)\n",
		 length);
	ret = 0;

deselect_target:
	if (target_selected)
		nand_deselect_target(chip);
free_buffers:
	kfree(expected_oobs);
	kfree(oob_verify);
	kfree(verify);
	kfree(page_data);
	return ret;
}

int s5pv210_nand_write_env_image(struct mtd_info *mtd, const void *image,
				 size_t length)
{
	struct nand_chip *chip;
	struct s5pv210_nand *host;
	u8 *page_data, *verify, *oob_verify;
	u8 status;
	size_t offset;
	unsigned int page, first_page;
	int peb, bad, ret;
	bool target_selected = false;

	if (!IS_ENABLED(CONFIG_NAND_S5PV210_ENV_WRITE))
		return -EROFS;
	if (!mtd || !image || !length || mtd->parent ||
	    (mtd->type != MTD_NANDFLASH &&
	     mtd->type != MTD_MLCNANDFLASH))
		return -EINVAL;
	if (mtd->writesize != S5PV210_NAND_PAGE_SIZE ||
	    mtd->oobsize != S5PV210_NAND_OOB_SIZE ||
	    mtd->erasesize != SZ_1M || length > mtd->erasesize ||
	    (S5PV210_NAND_ENV_FIRST_PEB + S5PV210_NAND_ENV_PEB_COUNT) *
	    mtd->erasesize > mtd->size)
		return -EINVAL;

	chip = mtd_to_nand(mtd);
	host = chip->priv;
	for (peb = S5PV210_NAND_ENV_FIRST_PEB;
	     peb < S5PV210_NAND_ENV_FIRST_PEB + S5PV210_NAND_ENV_PEB_COUNT;
	     peb++) {
		bad = mtd_block_isbad(mtd, (loff_t)peb * mtd->erasesize);
		if (bad < 0)
			return bad;
		if (!bad)
			break;
	}
	if (peb == S5PV210_NAND_ENV_FIRST_PEB + S5PV210_NAND_ENV_PEB_COUNT)
		return -ENOSPC;

	page_data = kmalloc(mtd->writesize, GFP_KERNEL);
	verify = kmalloc(mtd->writesize, GFP_KERNEL);
	oob_verify = kmalloc(mtd->oobsize, GFP_KERNEL);
	if (!page_data || !verify || !oob_verify) {
		ret = -ENOMEM;
		goto free_buffers;
	}

	first_page = peb * (mtd->erasesize >> chip->page_shift);
	nand_select_target(chip, 0);
	target_selected = true;
	ret = nand_erase_op(chip, peb);
	if (ret) {
		dev_err(host->dev, "ENV PEB %d erase failed: %d\n", peb, ret);
		goto deselect_target;
	}
	ret = nand_status_op(chip, &status);
	if (ret)
		goto deselect_target;
	if (status & NAND_STATUS_FAIL) {
		dev_err(host->dev, "ENV PEB %d erase status %02x\n", peb, status);
		ret = -EIO;
		goto deselect_target;
	}

	for (offset = 0, page = 0; offset < length; page++) {
		size_t count = min_t(size_t, mtd->writesize, length - offset);
		unsigned int nand_page = first_page + page;

		memset(page_data, 0xff, mtd->writesize);
		memcpy(page_data, (const u8 *)image + offset, count);
		memset(chip->oob_poi, 0xff, mtd->oobsize);
		ret = s5pv210_write_page(chip, page_data, 0, nand_page);
		if (ret) {
			dev_err(host->dev,
				"ENV PEB %d page %u program failed: %d\n",
				peb, nand_page, ret);
			goto deselect_target;
		}
		ret = s5pv210_verify_bch40_page(chip, nand_page, page_data,
						NULL, verify, NULL, NULL);
		if (ret) {
			dev_err(host->dev,
				"ENV PEB %d page %u readback failed: %d\n",
				peb, nand_page, ret);
			goto deselect_target;
		}
		offset += count;
	}

	dev_info(host->dev, "updated ENVFS in PEB %d (%zu bytes)\n",
		 peb, length);
	ret = 0;

deselect_target:
	if (target_selected)
		nand_deselect_target(chip);
free_buffers:
	kfree(oob_verify);
	kfree(verify);
	kfree(page_data);
	return ret;
}

int s5pv210_nand_write_kernel_image(struct mtd_info *mtd, const void *image,
				    size_t length)
{
	struct nand_chip *chip;
	struct s5pv210_nand *host;
	int good_pebs[S5PV210_NAND_KERNEL_PEB_COUNT];
	u8 *page_data, *verify, *oob_verify;
	u8 status;
	size_t offset = 0;
	unsigned int pages_per_peb, blocks_to_write, block_index;
	int peb, bad, good_count = 0, ret;
	int first_written_peb = -1, last_written_peb = -1;
	bool target_selected = false;

	if (!IS_ENABLED(CONFIG_NAND_S5PV210_KERNEL_WRITE))
		return -EROFS;
	if (!mtd || !image || !length || mtd->parent ||
	    (mtd->type != MTD_NANDFLASH &&
	     mtd->type != MTD_MLCNANDFLASH))
		return -EINVAL;
	if (mtd->writesize != S5PV210_NAND_PAGE_SIZE ||
	    mtd->oobsize != S5PV210_NAND_OOB_SIZE ||
	    mtd->erasesize != SZ_1M ||
	    (S5PV210_NAND_KERNEL_FIRST_PEB + S5PV210_NAND_KERNEL_PEB_COUNT) *
	    mtd->erasesize > mtd->size)
		return -EINVAL;

	chip = mtd_to_nand(mtd);
	host = chip->priv;
	for (peb = S5PV210_NAND_KERNEL_FIRST_PEB;
	     peb < S5PV210_NAND_KERNEL_FIRST_PEB +
		   S5PV210_NAND_KERNEL_PEB_COUNT; peb++) {
		bad = mtd_block_isbad(mtd, (loff_t)peb * mtd->erasesize);
		if (bad < 0)
			return bad;
		if (!bad)
			good_pebs[good_count++] = peb;
	}
	if ((size_t)good_count * mtd->erasesize < length)
		return -ENOSPC;

	blocks_to_write = DIV_ROUND_UP(length, mtd->erasesize);
	pages_per_peb = mtd->erasesize / mtd->writesize;
	page_data = kmalloc(mtd->writesize, GFP_KERNEL);
	verify = kmalloc(mtd->writesize, GFP_KERNEL);
	oob_verify = kmalloc(mtd->oobsize, GFP_KERNEL);
	if (!page_data || !verify || !oob_verify) {
		ret = -ENOMEM;
		goto free_buffers;
	}

	nand_select_target(chip, 0);
	target_selected = true;
	for (block_index = 0; block_index < blocks_to_write; block_index++) {
		size_t block_offset = 0;
		size_t block_length = min_t(size_t, mtd->erasesize,
						    length - offset);
		unsigned int page_in_peb;

		peb = good_pebs[block_index];
		ret = nand_erase_op(chip, peb);
		if (ret) {
			dev_err(host->dev, "kernel PEB %d erase failed: %d\n",
				peb, ret);
			goto deselect_target;
		}
		ret = nand_status_op(chip, &status);
		if (ret)
			goto deselect_target;
		if (status & NAND_STATUS_FAIL) {
			dev_err(host->dev, "kernel PEB %d erase status %02x\n",
				peb, status);
			ret = -EIO;
			goto deselect_target;
		}

		for (page_in_peb = 0; block_offset < block_length;
		     page_in_peb++) {
			size_t count = min_t(size_t, mtd->writesize,
						    block_length - block_offset);
			unsigned int nand_page = peb * pages_per_peb + page_in_peb;

			memset(page_data, 0xff, mtd->writesize);
			memcpy(page_data, (const u8 *)image + offset, count);
			memset(chip->oob_poi, 0xff, mtd->oobsize);
			ret = s5pv210_write_page(chip, page_data, 0, nand_page);
			if (ret) {
				dev_err(host->dev,
					"kernel PEB %d page %u program failed: %d\n",
					peb, nand_page, ret);
				goto deselect_target;
			}
			ret = s5pv210_verify_bch40_page(chip, nand_page,
							page_data, NULL,
							verify, NULL, NULL);
			if (ret) {
				dev_err(host->dev,
					"kernel PEB %d page %u readback failed: %d\n",
					peb, nand_page, ret);
				goto deselect_target;
			}
			if (first_written_peb < 0)
				first_written_peb = peb;
			last_written_peb = peb;
			block_offset += count;
			offset += count;
		}
	}

	dev_info(host->dev,
		 "updated zImage kernel in PEBs %d-%d (%zu bytes)\n",
		 first_written_peb, last_written_peb, length);
	ret = 0;

deselect_target:
	if (target_selected)
		nand_deselect_target(chip);
free_buffers:
	kfree(oob_verify);
	kfree(verify);
	kfree(page_data);
	return ret;
}

static int s5pv210_controller_init(struct s5pv210_nand *host)
{
	u32 value;

	value = readl(S5P_CLK_GATE_IP1) | S5PV210_NAND_CLOCK_GATE;
	writel(value, S5P_CLK_GATE_IP1);

	value = readl(host->regs + S5PV210_NFCONF);
	value &= ~S5PV210_NAND_TIMING_MASK;
	value |= S5PV210_NAND_TIMING_SLOW | S5PV210_NFCONF_ADDR_CYCLE;
	writel(value, host->regs + S5PV210_NFCONF);

	value = readl(host->regs + S5PV210_NFCONT);
	if (IS_ENABLED(CONFIG_MTD_WRITE) ||
	    IS_ENABLED(CONFIG_NAND_S5PV210_BOOT_WRITE) ||
	    IS_ENABLED(CONFIG_NAND_S5PV210_ENV_WRITE) ||
	    IS_ENABLED(CONFIG_NAND_S5PV210_KERNEL_WRITE) ||
	    IS_ENABLED(CONFIG_NAND_S5PV210_ROOTFS_WRITE)) {
		if (value & S5PV210_NFCONT_LOCK_TIGHT) {
			dev_err(host->dev,
				"refusing NAND write test: LockTight is active\n");
			return -EPERM;
		}
		value &= ~S5PV210_NFCONT_LOCK;
	}
	value |= S5PV210_NFCONT_CS_MASK | S5PV210_NFCONT_ECC_LOCK |
		 S5PV210_NFCONT_ENABLE;
	writel(value, host->regs + S5PV210_NFCONT);

	return 0;
}

static int s5pv210_ooblayout_ecc(struct mtd_info *mtd, int section,
				struct mtd_oob_region *region)
{
	if (section == 0) {
		region->offset = S5PV210_BCH40_DATA_OFFSET;
		region->length = (S5PV210_NAND_PAGE_SIZE / S5PV210_BCH40_STEP) *
				 S5PV210_BCH40_DATA_BYTES;
		return 0;
	}
	if (section == 1) {
		region->offset = S5PV210_BCH40_TAG_OFFSET;
		region->length = S5PV210_BCH40_TAG_BYTES;
		return 0;
	}
	return -ERANGE;
}

static int s5pv210_ooblayout_free(struct mtd_info *mtd, int section,
				 struct mtd_oob_region *region)
{
	if (section != 0)
		return -ERANGE;

	region->offset = S5PV210_NAND_META_OFFSET;
	region->length = S5PV210_NAND_META_SIZE;

	return 0;
}

static const struct mtd_ooblayout_ops s5pv210_ooblayout_ops = {
	.ecc = s5pv210_ooblayout_ecc,
	.free = s5pv210_ooblayout_free,
};

static int s5pv210_apply_errors(u8 *data, unsigned int length,
			      unsigned int count, const u32 *locations,
			      const u32 *patterns)
{
	unsigned int index, position;
	u8 pattern;

	if (count > S5PV210_NAND_ECC_STRENGTH)
		return -EBADMSG;

	for (index = 0; index < count; index++) {
		position = (locations[index / 2] >> ((index % 2) * 16)) & 0x3ff;
		pattern = patterns[index / 4] >> ((index % 4) * 8);
		if (position < length)
			data[position] ^= pattern;
	}

	return count;
}


static int s5pv210_decode_chunk(struct nand_chip *chip, unsigned int column,
				u8 *data, unsigned int length, u8 *parity)
{
	struct s5pv210_nand *host = chip->priv;
	u32 locations[8] = { 0 }, patterns[4] = { 0 };
	u32 value, status, count;
	uint64_t start;
	unsigned int index;
	int ret;

	ret = nand_change_read_column_op(chip, column, NULL, 0, false);
	if (ret)
		return ret;

	value = readl(host->regs + S5PV210_NFCONF) | S5PV210_NFCONF_EXT_ECC;
	writel(value, host->regs + S5PV210_NFCONF);
	writel(((length - 1) << 16) | 5, host->regs + S5PV210_NFECCCONF);

	value = readl(host->regs + S5PV210_NFECCCONT);
	value &= ~S5PV210_NFECCCONT_ENCODE;
	writel(value, host->regs + S5PV210_NFECCCONT);
	writel(S5PV210_NFSTAT_CLEAR, host->regs + S5PV210_NFSTAT);
	writel(S5PV210_NFECCSTAT_DECODE_DONE | S5PV210_NFECCSTAT_ENCODE_DONE,
	       host->regs + S5PV210_NFECCSTAT);

	value = readl(host->regs + S5PV210_NFCONT);
	writel(value & ~S5PV210_NFCONT_ECC_LOCK, host->regs + S5PV210_NFCONT);
	value = readl(host->regs + S5PV210_NFECCCONT);
	writel(value | S5PV210_NFECCCONT_INIT, host->regs + S5PV210_NFECCCONT);

	ret = nand_read_data_op(chip, data, length, false, false);
	if (!ret) {
		for (index = 0; index < S5PV210_NAND_ECC_SLOT; index++)
			writeb(parity[index], host->regs + S5PV210_NFDATA);
	}

	value = readl(host->regs + S5PV210_NFCONT);
	writel(value | S5PV210_NFCONT_ECC_LOCK, host->regs + S5PV210_NFCONT);
	if (ret)
		return ret;

	start = get_time_ns();
	do {
		status = readl(host->regs + S5PV210_NFECCSTAT);
		if ((status & S5PV210_NFECCSTAT_DECODE_DONE) &&
		    !(status & S5PV210_NFECCSTAT_BUSY))
			break;
	} while (!is_timeout(start, 100 * MSECOND));

	if (!(status & S5PV210_NFECCSTAT_DECODE_DONE) ||
	    (status & S5PV210_NFECCSTAT_BUSY))
		return -ETIMEDOUT;

	writel(S5PV210_NFECCSTAT_DECODE_DONE, host->regs + S5PV210_NFECCSTAT);
	count = readl(host->regs + S5PV210_NFECCSECSTAT) & 0x1f;

	if ((status & S5PV210_NFECCSTAT_FREE) ||
	    count > S5PV210_NAND_ECC_STRENGTH) {
		ret = nand_check_erased_ecc_chunk(data, length, parity,
				S5PV210_NAND_ECC_PARITY, NULL, 0,
				S5PV210_NAND_ECC_STRENGTH);
		if (ret >= 0)
			return ret;
	}

	if (count > S5PV210_NAND_ECC_STRENGTH)
		return -EBADMSG;

	for (index = 0; index < (count + 1) / 2; index++)
		locations[index] = readl(host->regs + S5PV210_NFECCERL + index * 4);
	for (index = 0; index < (count + 3) / 4; index++)
		patterns[index] = readl(host->regs + S5PV210_NFECCERP + index * 4);

	return s5pv210_apply_errors(data, length, count, locations, patterns);
}

static int s5pv210_read_raw_oob(struct nand_chip *chip, int page)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	int ret;

	ret = nand_read_oob_op(chip, page, 0, chip->oob_poi, mtd->oobsize);
	if (ret)
		return ret;

	return s5pv210_dev_ready(chip) ? 0 : -ETIMEDOUT;
}

static int s5pv210_read_raw_page(struct nand_chip *chip, u8 *buf,
				 int oob_required, int page)
{
	int ret;

	ret = nand_read_page_raw(chip, buf, oob_required, page);
	if (ret)
		return ret;

	return s5pv210_dev_ready(chip) ? 0 : -ETIMEDOUT;
}

static int s5pv210_read_oob(struct nand_chip *chip, int page)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	int ret;

	ret = s5pv210_read_raw_oob(chip, page);
	if (ret)
		return ret;

	ret = s5pv210_bch40_decode_step(host->bch_tags,
		chip->oob_poi + S5PV210_NAND_META_OFFSET, S5PV210_NAND_META_SIZE,
		host->bch_tag_mask, chip->oob_poi + S5PV210_BCH40_TAG_OFFSET);
	if (ret == -EBADMSG)
		mtd->ecc_stats.failed++;
	else if (ret >= 0)
		mtd->ecc_stats.corrected += ret;

	return ret;
}

static int s5pv210_read_page(struct nand_chip *chip, u8 *buf,
			     int oob_required, int page)
{
	struct s5pv210_nand *host = chip->priv;
	struct mtd_info *mtd = nand_to_mtd(chip);
	unsigned int step, max_bitflips = 0;
	int ret;

	ret = s5pv210_read_raw_page(chip, buf, 1, page);
	if (ret)
		return ret;

	if (s5pv210_all_ff_fast(buf, S5PV210_NAND_PAGE_SIZE) &&
	    s5pv210_all_ff_fast(chip->oob_poi + S5PV210_NAND_META_OFFSET,
				S5PV210_BCH40_TAG_OFFSET + S5PV210_BCH40_TAG_BYTES -
				S5PV210_NAND_META_OFFSET))
		return 0;

	for (step = 0; step < S5PV210_NAND_PAGE_SIZE / S5PV210_BCH40_STEP; step++) {
		ret = s5pv210_bch40_decode_step(host->bch_data,
			buf + step * S5PV210_BCH40_STEP, S5PV210_BCH40_STEP,
			host->bch_data_mask,
			chip->oob_poi + S5PV210_BCH40_DATA_OFFSET +
			step * S5PV210_BCH40_DATA_BYTES);
		if (ret == -EBADMSG) {
			mtd->ecc_stats.failed++;
		} else if (ret < 0) {
			return ret;
		} else {
			mtd->ecc_stats.corrected += ret;
			if ((unsigned int)ret > max_bitflips)
				max_bitflips = ret;
		}
	}

	ret = s5pv210_bch40_decode_step(host->bch_tags,
		chip->oob_poi + S5PV210_NAND_META_OFFSET, S5PV210_NAND_META_SIZE,
		host->bch_tag_mask, chip->oob_poi + S5PV210_BCH40_TAG_OFFSET);
	if (ret == -EBADMSG) {
		mtd->ecc_stats.failed++;
	} else if (ret < 0) {
		return ret;
	} else {
		mtd->ecc_stats.corrected += ret;
		if ((unsigned int)ret > max_bitflips)
			max_bitflips = ret;
	}

	return max_bitflips;
}

static int s5pv210_block_bad(struct nand_chip *chip, loff_t offset)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	u8 marker;
	int page, ret;

	offset &= ~((loff_t)mtd->erasesize - 1);
	page = offset >> chip->page_shift;
	ret = nand_read_oob_op(chip, page, 0, &marker, 1);
	if (ret)
		return ret;
	if (!s5pv210_dev_ready(chip))
		return -ETIMEDOUT;
	if (hweight8(marker) < chip->badblockbits)
		return 1;

	page += mtd->erasesize / mtd->writesize - 1;
	ret = nand_read_oob_op(chip, page, 0, &marker, 1);
	if (ret)
		return ret;
	if (!s5pv210_dev_ready(chip))
		return -ETIMEDOUT;

	return hweight8(marker) < chip->badblockbits;
}

static int s5pv210_block_markbad_raw(struct nand_chip *chip, unsigned int peb)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	static const u8 marker[S5PV210_NAND_META_OFFSET] = { 0x00, 0x00, 0x00, 0x00 };
	unsigned int pages_per_peb = mtd->erasesize / mtd->writesize;
	unsigned int first_page = peb * pages_per_peb;
	unsigned int pages[2] = { first_page, first_page + pages_per_peb - 1 };
	unsigned int i;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(pages); i++) {
		int err = nand_prog_page_begin_op(chip, pages[i], mtd->writesize,
						  marker, sizeof(marker));
		if (!err)
			err = nand_prog_page_end_op(chip);
		if (err && !ret)
			ret = err;
	}

	return ret;
}

static int s5pv210_block_markbad(struct nand_chip *chip, loff_t offset)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	unsigned int peb;

	if (offset < 0 || (u64)offset >= mtd->size)
		return -EINVAL;
	peb = div_u64(offset, mtd->erasesize);
	return s5pv210_block_markbad_raw(chip, peb);
}

static int s5pv210_write_page_forbidden(struct nand_chip *chip, const u8 *buf,
					int oob_required, int page)
{
	return -EROFS;
}

static int s5pv210_write_oob_forbidden(struct nand_chip *chip, int page)
{
	return -EROFS;
}

static int s5pv210_markbad_forbidden(struct nand_chip *chip, loff_t offset)
{
	return -EROFS;
}


static int s5pv210_attach_chip(struct nand_chip *chip)
{
	struct s5pv210_nand *host = chip->priv;
	struct nand_memory_organization *memorg = nanddev_get_memorg(&chip->base);
	struct mtd_info *mtd = nand_to_mtd(chip);
	u32 value;

	if (chip->id.data[0] != S5PV210_NAND_SAMSUNG_ID ||
	    chip->id.data[1] != S5PV210_NAND_DEVICE_ID || nand_is_slc(chip) ||
	    mtd->writesize != S5PV210_NAND_PAGE_SIZE ||
	    mtd->oobsize != S5PV210_NAND_OOB_SIZE ||
	    mtd->erasesize != SZ_1M || mtd->size != SZ_4G ||
	    memorg->pages_per_eraseblock != 128) {
		dev_err(host->dev, "unsupported NAND ID %02x %02x %02x %02x %02x %02x\n",
			chip->id.data[0], chip->id.data[1], chip->id.data[2],
			chip->id.data[3], chip->id.data[4], chip->id.data[5]);
		dev_err(host->dev, "size %llu, page %u, OOB %u\n",
			(unsigned long long)mtd->size, mtd->writesize, mtd->oobsize);
		dev_err(host->dev, "erase %u, pages/block %u\n",
			mtd->erasesize, memorg->pages_per_eraseblock);
		return -ENODEV;
	}

	value = readl(host->regs + S5PV210_NFCONF);
	value &= ~S5PV210_NFCONF_PAGE_2K;
	value |= S5PV210_NFCONF_MLC | S5PV210_NFCONF_EXT_ECC;
	writel(value, host->regs + S5PV210_NFCONF);

	{
		int ret = s5pv210_bch40_codec_init(host);
		if (ret) {
			dev_err(host->dev, "failed to initialize BCH40 codec: %d\n", ret);
			return ret;
		}
	}

	chip->badblockbits = 4;
	chip->ecc.mode = NAND_ECC_HW;
	chip->ecc.algo = NAND_ECC_ALGO_BCH;
	chip->ecc.size = S5PV210_BCH40_STEP;
	chip->ecc.bytes = S5PV210_BCH40_DATA_BYTES;
	chip->ecc.strength = S5PV210_BCH40_STRENGTH;
	chip->ecc.read_page = s5pv210_read_page;
	chip->ecc.read_page_raw = s5pv210_read_raw_page;
	chip->ecc.read_oob = s5pv210_read_oob;
	chip->ecc.read_oob_raw = s5pv210_read_raw_oob;
	chip->ecc.write_page = IS_ENABLED(CONFIG_MTD_WRITE) ?
		s5pv210_write_page : s5pv210_write_page_forbidden;
	chip->ecc.write_page_raw = s5pv210_write_page_forbidden;
	chip->ecc.write_oob = s5pv210_write_oob_forbidden;
	chip->ecc.write_oob_raw = s5pv210_write_oob_forbidden;
	mtd_set_ooblayout(mtd, &s5pv210_ooblayout_ops);

	return 0;
}

static const struct nand_controller_ops s5pv210_controller_ops = {
	.attach_chip = s5pv210_attach_chip,
};

static int s5pv210_nand_probe(struct device *dev)
{
	struct s5pv210_nand *host;
	struct nand_chip *chip;
	struct mtd_info *mtd;
	struct resource *resource;
	int ret;

	host = kzalloc(sizeof(*host), GFP_KERNEL);
	if (!host)
		return -ENOMEM;

	resource = dev_request_mem_resource(dev, 0);
	if (IS_ERR(resource)) {
		ret = PTR_ERR(resource);
		goto free_host;
	}

	host->dev = dev;
	host->regs = IOMEM(resource->start);
	chip = &host->chip;
	chip->priv = host;
	nand_controller_init(&host->controller);
	host->controller.ops = &s5pv210_controller_ops;
	chip->controller = &host->controller;
	chip->options = NAND_SKIP_BBTSCAN | NAND_KEEP_TIMINGS |
			NAND_NO_SUBPAGE_WRITE | NAND_WAIT_TCCS;
	if (!IS_ENABLED(CONFIG_MTD_WRITE))
		chip->options |= NAND_ROM;
	chip->legacy.IO_ADDR_R = host->regs + S5PV210_NFDATA;
	chip->legacy.IO_ADDR_W = host->regs + S5PV210_NFDATA;
	chip->legacy.cmd_ctrl = s5pv210_cmd_ctrl;
	chip->legacy.select_chip = s5pv210_select_chip;
	chip->legacy.dev_ready = s5pv210_dev_ready;
	chip->legacy.read_byte = s5pv210_read_byte;
	chip->legacy.read_buf = s5pv210_read_buf;
	chip->legacy.write_buf =
		(IS_ENABLED(CONFIG_MTD_WRITE) ||
		 IS_ENABLED(CONFIG_NAND_S5PV210_BOOT_WRITE) ||
		 IS_ENABLED(CONFIG_NAND_S5PV210_ENV_WRITE) ||
		 IS_ENABLED(CONFIG_NAND_S5PV210_KERNEL_WRITE) ||
		 IS_ENABLED(CONFIG_CMD_NAND_S5PV210_LLF)) ?
		s5pv210_write_buf : s5pv210_write_forbidden;
	chip->legacy.block_bad = s5pv210_block_bad;
	chip->legacy.block_markbad = IS_ENABLED(CONFIG_MTD_WRITE) ?
		s5pv210_block_markbad : s5pv210_markbad_forbidden;
	chip->legacy.chip_delay = 50;

	mtd = nand_to_mtd(chip);
	mtd->dev.parent = dev;
	mtd->no_auto_bb = true;
	ret = s5pv210_controller_init(host);
	if (ret)
		goto free_host;

	ret = nand_scan(chip, 1);
	if (ret) {
		dev_err(dev, "scan failed %d\n", ret);
		dev_err(dev, "ID: %02x %02x %02x %02x %02x %02x %02x %02x\n",
			chip->id.data[0], chip->id.data[1], chip->id.data[2],
			chip->id.data[3], chip->id.data[4], chip->id.data[5],
			chip->id.data[6], chip->id.data[7]);
		goto free_host;
	}

	if ((mtd->flags & MTD_WRITEABLE) &&
	    !IS_ENABLED(CONFIG_MTD_WRITE)) {
		ret = -EROFS;
		goto cleanup_nand;
	}


	ret = add_mtd_nand_device(mtd, "nand");
	if (ret)
		goto cleanup_nand;

	dev_add_param_uint32_ro(&mtd->dev, "ecc.corrected",
				&mtd->ecc_stats.corrected, "%u");
	dev_add_param_uint32_ro(&mtd->dev, "ecc.failed",
				&mtd->ecc_stats.failed, "%u");

	dev_info(dev, "ID %02x %02x %02x %02x %02x %02x, BCH40/1024 %s\n",
		 chip->id.data[0], chip->id.data[1], chip->id.data[2],
		 chip->id.data[3], chip->id.data[4], chip->id.data[5],
		 IS_ENABLED(CONFIG_MTD_WRITE) ? "read-write" : "read-only");
	return 0;

cleanup_nand:
	nand_cleanup(chip);
free_host:
	s5pv210_bch40_codec_free(host);
	free(host);
	return ret;
}

static struct driver s5pv210_nand_driver = {
	.name = "s5pv210-nand",
	.probe = s5pv210_nand_probe,
};
device_platform_driver(s5pv210_nand_driver);

#ifdef CONFIG_CMD_NAND_S5PV210_LLF
#define S5PV210_LLF_TOTAL_PEBS		4096U
#define S5PV210_LLF_PAGES_PER_PEB	128U
#define S5PV210_LLF_MAX_DATA_BF		16U
#define S5PV210_LLF_MAX_TAG_BF		6U

struct s5pv210_llf_stats {
	unsigned int tested;
	unsigned int good;
	unsigned int bad_preserved;
	unsigned int newly_marked_bad;
	unsigned int rehabilitated;
	unsigned int max_data_bf;
	unsigned int max_tag_bf;
	unsigned int bad_count;
	u16 bad_pebs[S5PV210_LLF_TOTAL_PEBS];
};

static const u8 s5pv210_llf_sample_pages[] = { 0, 1, 62, 65, 126, 127 };

static void s5pv210_llf_fill_pattern(unsigned int peb, unsigned int page,
				     u8 *data, u8 *tags)
{
	u32 state = 0x4C4C4600U ^ (peb * 0x9E3779B9U) ^ (page * 0x85EBCA6BU);
	unsigned int i;

	for (i = 0; i < S5PV210_NAND_PAGE_SIZE; i += 4) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		data[i + 0] = state & 0xff;
		data[i + 1] = (state >> 8) & 0xff;
		data[i + 2] = (state >> 16) & 0xff;
		data[i + 3] = (state >> 24) & 0xff;
	}
	for (i = 0; i < S5PV210_NAND_META_SIZE; i += 4) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		tags[i + 0] = state & 0xff;
		tags[i + 1] = (state >> 8) & 0xff;
		tags[i + 2] = (state >> 16) & 0xff;
		tags[i + 3] = (state >> 24) & 0xff;
	}
}

static int s5pv210_llf_erase_peb(struct nand_chip *chip, unsigned int peb)
{
	struct s5pv210_nand *host = chip->priv;
	u32 nfstat;
	u8 status;
	int ret;

	ret = nand_erase_op(chip, peb);
	if (ret)
		return ret;
	nfstat = readl(host->regs + S5PV210_NFSTAT);
	if (nfstat & S5PV210_NFSTAT_ILLEGAL_ACCESS)
		return -EACCES;
	ret = nand_status_op(chip, &status);
	if (ret)
		return ret;
	return (status & NAND_STATUS_FAIL) ? -EIO : 0;
}

static bool s5pv210_llf_buf_erased(const u8 *buf, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++)
		if (buf[i] != 0xff)
			return false;
	return true;
}

static int s5pv210_llf_check_erased_pages(struct nand_chip *chip,
					  unsigned int peb, bool full,
					  u8 *verify)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	unsigned int first_page = peb * S5PV210_LLF_PAGES_PER_PEB;
	unsigned int p, step = full ? 1 : (S5PV210_LLF_PAGES_PER_PEB - 1);
	int ret;

	for (p = 0; p < S5PV210_LLF_PAGES_PER_PEB; p += step) {
		ret = s5pv210_read_raw_page(chip, verify, 1, first_page + p);
		if (ret)
			return ret;
		if (!s5pv210_llf_buf_erased(verify, mtd->writesize) ||
		    !s5pv210_llf_buf_erased(chip->oob_poi, mtd->oobsize))
			return -EIO;
	}
	return 0;
}

static int s5pv210_llf_qualify_peb(struct nand_chip *chip, unsigned int peb,
				   bool scrub, bool full, u8 *data_buf,
				   u8 *verify_buf,
				   struct s5pv210_llf_stats *stats)
{
	struct mtd_info *mtd = nand_to_mtd(chip);
	u8 tags[S5PV210_NAND_META_SIZE];
	unsigned int first_page = peb * S5PV210_LLF_PAGES_PER_PEB;
	unsigned int i, count;
	bool was_bad, do_full;
	int ret;

	ret = s5pv210_block_bad(chip, (loff_t)peb * mtd->erasesize);
	if (ret < 0)
		return ret;
	was_bad = ret > 0;
	if (was_bad && !scrub) {
		stats->bad_preserved++;
		if (stats->bad_count < S5PV210_LLF_TOTAL_PEBS)
			stats->bad_pebs[stats->bad_count++] = peb;
		return 0;
	}

	stats->tested++;
	do_full = full || was_bad;

	/* Phase 1: erase + strict 0xFF check */
	ret = s5pv210_llf_erase_peb(chip, peb);
	if (ret)
		goto mark_bad;
	ret = s5pv210_llf_check_erased_pages(chip, peb, do_full, verify_buf);
	if (ret)
		goto mark_bad;

	/* Phase 2: program selected pages with BCH40/1KiB + BCH16-tags */
	count = do_full ? S5PV210_LLF_PAGES_PER_PEB :
			  ARRAY_SIZE(s5pv210_llf_sample_pages);
	for (i = 0; i < count; i++) {
		unsigned int p = do_full ? i : s5pv210_llf_sample_pages[i];

		s5pv210_llf_fill_pattern(peb, p, data_buf, tags);
		memset(chip->oob_poi, 0xff, mtd->oobsize);
		memcpy(chip->oob_poi + S5PV210_NAND_META_OFFSET, tags,
		       sizeof(tags));
		ret = s5pv210_write_page(chip, data_buf, 1, first_page + p);
		if (ret)
			goto mark_bad;
	}

	/* Read back after programming all selected pages (catches paired-page disturb) */
	for (i = 0; i < count; i++) {
		unsigned int p = do_full ? i : s5pv210_llf_sample_pages[i];
		unsigned int data_bf = 0, tag_bf = 0;

		s5pv210_llf_fill_pattern(peb, p, data_buf, tags);
		ret = s5pv210_verify_bch40_page(chip, first_page + p,
						data_buf, tags, verify_buf,
						&data_bf, &tag_bf);
		if (ret || data_bf > S5PV210_LLF_MAX_DATA_BF ||
		    tag_bf > S5PV210_LLF_MAX_TAG_BF)
			goto mark_bad;
		if (data_bf > stats->max_data_bf)
			stats->max_data_bf = data_bf;
		if (tag_bf > stats->max_tag_bf)
			stats->max_tag_bf = tag_bf;
	}

	/* Phase 3: final clean re-erase to leave block empty (0xFF) */
	ret = s5pv210_llf_erase_peb(chip, peb);
	if (ret)
		goto mark_bad;
	ret = s5pv210_llf_check_erased_pages(chip, peb, false, verify_buf);
	if (ret)
		goto mark_bad;

	stats->good++;
	if (was_bad) {
		stats->rehabilitated++;
		printf("LLF: PEB %u rehabilitated (passed 128-page BCH40 qualification)\n", peb);
	}
	return 0;

mark_bad:
	s5pv210_llf_erase_peb(chip, peb);
	s5pv210_block_markbad_raw(chip, peb);
	if (was_bad)
		stats->bad_preserved++;
	else
		stats->newly_marked_bad++;
	if (stats->bad_count < S5PV210_LLF_TOTAL_PEBS)
		stats->bad_pebs[stats->bad_count++] = peb;
	printf("LLF: PEB %u FAILED qualification -> marked bad (OOB[0..3]=0x00 on pages 0 & 127)\n",
	       peb);
	return 0;
}

static bool s5pv210_llf_confirm(unsigned int first, unsigned int count,
				bool scrub, bool full)
{
	char buf[8];
	int i = 0, ch;

	printf("WARNING: DESTRUCTIVE NAND Low Level Format on PEBs %u..%u (%u MiB)\n",
	       first, first + count - 1, count);
	printf("  Mode: %s, %s\n",
	       scrub ? "SCRUB (re-tests bad blocks with 128 pages; factory-bad risk!)" :
		       "normal (preserves existing bad blocks)",
	       full ? "FULL (128 pages/PEB)" : "sampled (6 pages/PEB, 128 on --scrub)");
	printf("Type YES and press Enter to proceed: ");
	while (i < (int)sizeof(buf) - 1) {
		ch = getchar();
		if (ch == '\r' || ch == '\n') {
			putchar('\n');
			break;
		}
		if (ch == 3) {
			printf("^C\n");
			return false;
		}
		if (ch >= 0x20 && ch < 0x7f) {
			putchar(ch);
			buf[i++] = ch;
		}
	}
	buf[i] = '\0';
	return strcmp(buf, "YES") == 0;
}

static int do_nand_s5pv210_llf(int argc, char *argv[])
{
	static const u8 expected_id[6] = { 0xec, 0xd7, 0x94, 0x7a, 0x54, 0x43 };
	struct cdev *cdev;
	struct mtd_info *mtd;
	struct nand_chip *chip;
	struct s5pv210_nand *host;
	struct s5pv210_llf_stats *stats;
	u8 *data_buf = NULL, *verify_buf = NULL;
	unsigned int first = 0, count = 0, i;
	bool scrub = false, full = false, have_count = false;
	u32 nfcont;
	int ret = 0;

	for (i = 1; i < (unsigned int)argc; i++) {
		if (!strcmp(argv[i], "--scrub") || !strcmp(argv[i], "-S")) {
			scrub = true;
		} else if (!strcmp(argv[i], "--full") || !strcmp(argv[i], "-F")) {
			full = true;
		} else if (!strcmp(argv[i], "-s") && i + 1 < (unsigned int)argc) {
			first = simple_strtoul(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "-c") && i + 1 < (unsigned int)argc) {
			count = simple_strtoul(argv[++i], NULL, 0);
			have_count = true;
		} else {
			return COMMAND_ERROR_USAGE;
		}
	}

	if (bootsource_get() != BOOTSOURCE_MMC || bootsource_get_instance() != 0) {
		printf("LLF refused: must boot from SD (mmc0) to format NAND safely.\n");
		return -EPERM;
	}

	if (first >= S5PV210_LLF_TOTAL_PEBS)
		return -EINVAL;
	if (!have_count)
		count = S5PV210_LLF_TOTAL_PEBS - first;
	if (!count || count > S5PV210_LLF_TOTAL_PEBS - first)
		return -EINVAL;

	cdev = cdev_by_name("nand0");
	if (!cdev || !cdev->mtd) {
		printf("LLF: /dev/nand0 not found\n");
		return -ENODEV;
	}
	mtd = cdev->mtd;
	chip = mtd_to_nand(mtd);
	host = chip->priv;

	if (memcmp(chip->id.data, expected_id, sizeof(expected_id)) ||
	    mtd->size != SZ_4G || mtd->erasesize != SZ_1M ||
	    mtd->writesize != S5PV210_NAND_PAGE_SIZE ||
	    mtd->oobsize != S5PV210_NAND_OOB_SIZE) {
		printf("LLF refused: unexpected NAND ID or geometry.\n");
		return -ENODEV;
	}

	nfcont = readl(host->regs + S5PV210_NFCONT);
	if (nfcont & S5PV210_NFCONT_LOCK_TIGHT) {
		printf("LLF refused: NAND LockTight is set.\n");
		return -EACCES;
	}
	if (nfcont & S5PV210_NFCONT_LOCK)
		writel(nfcont & ~S5PV210_NFCONT_LOCK, host->regs + S5PV210_NFCONT);

	if (!s5pv210_llf_confirm(first, count, scrub, full)) {
		printf("LLF aborted.\n");
		return -ECANCELED;
	}

	stats = xzalloc(sizeof(*stats));
	data_buf = malloc(mtd->writesize);
	verify_buf = malloc(mtd->writesize);
	if (!stats || !data_buf || !verify_buf) {
		ret = -ENOMEM;
		goto out_free;
	}

	nand_select_target(chip, 0);
	for (i = 0; i < count; i++) {
		unsigned int peb = first + i;

		if (ctrlc()) {
			printf("\nLLF interrupted cleanly before PEB %u.\n", peb);
			ret = -EINTR;
			break;
		}
		ret = s5pv210_llf_qualify_peb(chip, peb, scrub, full,
					      data_buf, verify_buf, stats);
		if (ret) {
			printf("LLF aborted on controller error at PEB %u: %d\n", peb, ret);
			break;
		}
		if ((i + 1) % 64 == 0 || i + 1 == count)
			printf("LLF progress: %u/%u (good=%u bad_kept=%u new_bad=%u rehab=%u)\n",
			       i + 1, count, stats->good, stats->bad_preserved,
			       stats->newly_marked_bad, stats->rehabilitated);
	}
	nand_deselect_target(chip);

	printf("LLF summary: tested=%u good=%u bad_preserved=%u newly_marked_bad=%u rehabilitated=%u\n",
	       stats->tested, stats->good, stats->bad_preserved,
	       stats->newly_marked_bad, stats->rehabilitated);
	printf("LLF max bitflips: data=%u/40 tags=%u/16; total bad PEBs in range=%u\n",
	       stats->max_data_bf, stats->max_tag_bf, stats->bad_count);
	if (stats->bad_count) {
		printf("Bad PEBs:");
		for (i = 0; i < stats->bad_count; i++)
			printf(" %u", stats->bad_pebs[i]);
		printf("\n");
	}

out_free:
	free(verify_buf);
	free(data_buf);
	free(stats);
	return ret;
}

BAREBOX_CMD_HELP_START(nand_s5pv210_llf)
BAREBOX_CMD_HELP_TEXT("Low Level Format with per-PEB erase, 0xFF and BCH40 qualification.")
BAREBOX_CMD_HELP_TEXT("Requires SD boot (mmc0) and interactive confirmation.")
BAREBOX_CMD_HELP_OPT("-s FIRST", "first PEB index (default 0)")
BAREBOX_CMD_HELP_OPT("-c COUNT", "number of PEBs (default to end of NAND)")
BAREBOX_CMD_HELP_OPT("--scrub / -S", "re-test already-bad PEBs (128-page qualification)")
BAREBOX_CMD_HELP_OPT("--full / -F", "test all 128 pages on every PEB")
BAREBOX_CMD_HELP_END

BAREBOX_CMD_START(nand_s5pv210_llf)
	.cmd = do_nand_s5pv210_llf,
	BAREBOX_CMD_DESC("S5PV210 MLC NAND Low Level Format and bad-block qualification")
	BAREBOX_CMD_OPTS("[-s FIRST] [-c COUNT] [--scrub] [--full]")
	BAREBOX_CMD_GROUP(CMD_GRP_HWMANIP)
	BAREBOX_CMD_HELP(cmd_nand_s5pv210_llf_help)
BAREBOX_CMD_END

static int do_nand_s5pv210_markbad(int argc, char *argv[])
{
	static const u8 expected_id[6] = { 0xec, 0xd7, 0x94, 0x7a, 0x54, 0x43 };
	struct cdev *cdev;
	struct mtd_info *mtd;
	struct nand_chip *chip;
	struct s5pv210_nand *host;
	unsigned int peb;
	u32 nfcont;
	int ret;

	if (argc != 2)
		return COMMAND_ERROR_USAGE;
	if (bootsource_get() != BOOTSOURCE_MMC || bootsource_get_instance() != 0) {
		printf("markbad refused: requires SD boot (mmc0).\n");
		return -EPERM;
	}
	peb = simple_strtoul(argv[1], NULL, 0);
	if (peb >= S5PV210_LLF_TOTAL_PEBS)
		return -EINVAL;

	cdev = cdev_by_name("nand0");
	if (!cdev || !cdev->mtd)
		return -ENODEV;
	mtd = cdev->mtd;
	chip = mtd_to_nand(mtd);
	host = chip->priv;
	if (memcmp(chip->id.data, expected_id, sizeof(expected_id)))
		return -ENODEV;

	nfcont = readl(host->regs + S5PV210_NFCONT);
	if (nfcont & S5PV210_NFCONT_LOCK_TIGHT)
		return -EACCES;
	if (nfcont & S5PV210_NFCONT_LOCK)
		writel(nfcont & ~S5PV210_NFCONT_LOCK, host->regs + S5PV210_NFCONT);

	nand_select_target(chip, 0);
	ret = s5pv210_block_markbad_raw(chip, peb);
	if (!ret)
		ret = s5pv210_block_bad(chip, (loff_t)peb * mtd->erasesize) > 0 ? 0 : -EIO;
	nand_deselect_target(chip);
	printf("PEB %u markbad: %s (%d)\n", peb, ret ? "FAILED" : "OK", ret);
	return ret;
}

BAREBOX_CMD_START(nand_s5pv210_markbad)
	.cmd = do_nand_s5pv210_markbad,
	BAREBOX_CMD_DESC("explicitly mark a S5PV210 NAND PEB as bad (SD boot only)")
	BAREBOX_CMD_OPTS("PEB")
	BAREBOX_CMD_GROUP(CMD_GRP_HWMANIP)
BAREBOX_CMD_END
#endif