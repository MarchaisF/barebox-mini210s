/*
 * Copyright (C) 2012 Alexey Galakhov
 *
 * Based on code from u-boot found somewhere on the web
 * that seems to originate from Samsung
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <config.h>
#include <common.h>
#include <errno.h>
#include <io.h>
#include <init.h>
#include <linux/bitops.h>
#include <linux/sizes.h>
#include <mach/s3c-iomap.h>
#include <mach/s3c-clocks.h>
#include <mach/s3c-generic.h>
#include <mach/s5pcxx-boot.h>

#define S5PCXX_NFCONF		0x00000
#define S5PCXX_NFCONT		0x00004
#define S5PCXX_NFCMD		0x00008
#define S5PCXX_NFADDR		0x0000c
#define S5PCXX_NFDATA		0x00010
#define S5PCXX_NFSTAT		0x00028
#define S5PCXX_NFECCCONF	0x20000
#define S5PCXX_NFECCCONT	0x20020
#define S5PCXX_NFECCSTAT	0x20030
#define S5PCXX_NFECCSECSTAT	0x20040
#define S5PCXX_NFECCERL		0x200c0
#define S5PCXX_NFECCERP		0x200f0
#define S5PCXX_NFCONT_ENABLE	BIT(0)
#define S5PCXX_NFCONT_CS0	BIT(1)
#define S5PCXX_NFCONT_CS_MASK	(BIT(1) | BIT(2) | BIT(22) | BIT(23))
#define S5PCXX_NFCONT_ECC_LOCK	BIT(7)
#define S5PCXX_NFCONF_ADDR_CYCLE	BIT(1)
#define S5PCXX_NFCONF_MLC	BIT(3)
#define S5PCXX_NFCONF_PAGE_2K	BIT(2)
#define S5PCXX_NFCONF_EXT_ECC	(BIT(23) | BIT(24))
#define S5PCXX_NFSTAT_READY	BIT(0)
#define S5PCXX_NFSTAT_CLEAR	(BIT(4) | BIT(5))
#define S5PCXX_NFECCCONT_INIT	BIT(2)
#define S5PCXX_NFECCCONT_ENCODE	BIT(16)
#define S5PCXX_NFECCSTAT_FREE	BIT(8)
#define S5PCXX_NFECCSTAT_DECODE_DONE BIT(24)
#define S5PCXX_NFECCSTAT_ENCODE_DONE BIT(25)
#define S5PCXX_NFECCSTAT_BUSY	BIT(31)
#define S5PCXX_NAND_CLOCK_GATE	(BIT(28) | BIT(24))
#define S5PCXX_NAND_TIMING_MASK	0xfff0
#define S5PCXX_NAND_TIMING_SLOW	0xfff0
#define S5PCXX_NAND_ECC_STEP	512
#define S5PCXX_NAND_ECC_BYTES	26
#define S5PCXX_NAND_ECC_SLOT	28
#define S5PCXX_NAND_ECC_OFFSET	36
#define S5PCXX_NAND_ECC_STRENGTH 16
#define S5PCXX_NAND_ROM_PAGES	4
#define S5PCXX_NAND_MAX_PAGE_SIZE SZ_8K
#define S5PCXX_NAND_MAX_OOB_SIZE 640

struct s5pcxx_nand_geometry {
    u32 page_size;
    u32 oob_size;
    u32 erase_size;
    u32 pages_per_block;
    u32 pages_per_block_shift;
};

static int __bare_init s5pcxx_nand_wait_ready(void __iomem *regs)
{
    unsigned int timeout;

    for (timeout = 0; timeout < 1000000; timeout++) {
        if (readl(regs + S5PCXX_NFSTAT) & S5PCXX_NFSTAT_READY)
            return 0;
        barrier();
    }

    return -ETIMEDOUT;
}

static int __bare_init s5pcxx_nand_read_id(void __iomem *regs, u8 *id)
{
    unsigned int index;
    int ret;

    writeb(0xff, regs + S5PCXX_NFCMD);
    ret = s5pcxx_nand_wait_ready(regs);
    if (ret)
        return ret;

    writeb(0x90, regs + S5PCXX_NFCMD);
    writeb(0x00, regs + S5PCXX_NFADDR);
    for (index = 0; index < 6; index++)
        id[index] = readb(regs + S5PCXX_NFDATA);

    return 0;
}

static int __bare_init s5pcxx_nand_decode_id(const u8 *id,
                          struct s5pcxx_nand_geometry *geometry)
{
    u8 extid;
    unsigned int oob_code, erase_code, page_code;

    if (id[0] != 0xec || !id[5] || !(id[2] & 0x0c))
        return -ENODEV;

    if (id[0] == 0xec && id[1] == 0xd7 && id[2] == 0x94 &&
        id[3] == 0x7a && id[4] == 0x54 && id[5] == 0x43) {
        geometry->page_size = SZ_8K;
        geometry->oob_size = 640;
        geometry->erase_size = SZ_1M;
        geometry->pages_per_block_shift = 7;
        geometry->pages_per_block = 1U << geometry->pages_per_block_shift;
        return 0;
    }

    extid = id[3];
    page_code = extid & 0x03;
    geometry->page_size = 2048 << page_code;
    extid >>= 2;
    oob_code = ((extid >> 2) & 0x04) | (extid & 0x03);
    if (oob_code == 1) {
        geometry->oob_size = 128;
    } else if (oob_code == 2) {
        geometry->oob_size = 218;
    } else if (oob_code == 3) {
        geometry->oob_size = 400;
    } else if (oob_code == 4) {
        geometry->oob_size = 436;
    } else if (oob_code == 5) {
        geometry->oob_size = 512;
    } else if (oob_code == 6) {
        geometry->oob_size = 640;
    } else {
        return -ENODEV;
    }
    extid >>= 2;
    erase_code = ((extid >> 1) & 0x04) | (extid & 0x03);
    geometry->erase_size = SZ_128K << erase_code;
    if (geometry->page_size > S5PCXX_NAND_MAX_PAGE_SIZE ||
        geometry->oob_size > S5PCXX_NAND_MAX_OOB_SIZE ||
        geometry->erase_size < geometry->page_size ||
        (geometry->erase_size & (geometry->page_size - 1)))
        return -EOPNOTSUPP;

    geometry->pages_per_block_shift = 6 + erase_code - page_code;
    geometry->pages_per_block = 1U << geometry->pages_per_block_shift;
    return 0;
}

static int __bare_init s5pcxx_nand_issue_read(void __iomem *regs, u32 page,
                          u32 column)
{
    writeb(0x00, regs + S5PCXX_NFCMD);
    writeb(column, regs + S5PCXX_NFADDR);
    writeb(column >> 8, regs + S5PCXX_NFADDR);
    writeb(page, regs + S5PCXX_NFADDR);
    writeb(page >> 8, regs + S5PCXX_NFADDR);
    writeb(page >> 16, regs + S5PCXX_NFADDR);
    writeb(0x30, regs + S5PCXX_NFCMD);

    return s5pcxx_nand_wait_ready(regs);
}

static int __bare_init s5pcxx_nand_read_oob(void __iomem *regs,
                         const struct s5pcxx_nand_geometry *geometry,
                         u32 page, u32 offset, u8 *data,
                         unsigned int length)
{
    unsigned int index;
    int ret;

    if (offset + length > geometry->oob_size)
        return -EINVAL;

    ret = s5pcxx_nand_issue_read(regs, page, geometry->page_size + offset);
    if (ret)
        return ret;

    for (index = 0; index < length; index++)
        data[index] = readb(regs + S5PCXX_NFDATA);

    return 0;
}

static bool __bare_init s5pcxx_nand_all_ff(const u8 *data,
                       unsigned int length)
{
    while (length--)
        if (*data++ != 0xff)
            return false;

    return true;
}

static int __bare_init s5pcxx_nand_read_ecc_sector(
        void __iomem *regs, u32 page, u32 column, u8 *data,
        const u8 *parity)
{
    u32 locations[8], patterns[4];
    u32 value, status, count;
    unsigned int index;
    int ret;

    writel(S5PCXX_NFSTAT_CLEAR, regs + S5PCXX_NFSTAT);
    writel(S5PCXX_NFECCSTAT_DECODE_DONE | S5PCXX_NFECCSTAT_ENCODE_DONE,
           regs + S5PCXX_NFECCSTAT);
    writel(((S5PCXX_NAND_ECC_STEP - 1) << 16) | 5,
           regs + S5PCXX_NFECCCONF);

    value = readl(regs + S5PCXX_NFCONF) | S5PCXX_NFCONF_EXT_ECC;
    writel(value, regs + S5PCXX_NFCONF);
    value = readl(regs + S5PCXX_NFECCCONT) & ~S5PCXX_NFECCCONT_ENCODE;
    writel(value | S5PCXX_NFECCCONT_INIT, regs + S5PCXX_NFECCCONT);
    value = readl(regs + S5PCXX_NFCONT) & ~S5PCXX_NFCONT_ECC_LOCK;
    writel(value, regs + S5PCXX_NFCONT);

    ret = s5pcxx_nand_issue_read(regs, page, column);
    if (ret)
        return ret;

    for (index = 0; index < S5PCXX_NAND_ECC_STEP; index++)
        data[index] = readb(regs + S5PCXX_NFDATA);
    for (index = 0; index < S5PCXX_NAND_ECC_BYTES; index++)
        writeb(parity[index], regs + S5PCXX_NFDATA);

    value = readl(regs + S5PCXX_NFCONT) | S5PCXX_NFCONT_ECC_LOCK;
    writel(value, regs + S5PCXX_NFCONT);

    for (index = 0; index < 1000000; index++) {
        status = readl(regs + S5PCXX_NFECCSTAT);
        if ((status & S5PCXX_NFECCSTAT_DECODE_DONE) &&
            !(status & S5PCXX_NFECCSTAT_BUSY))
            break;
        barrier();
    }
    if (!(status & S5PCXX_NFECCSTAT_DECODE_DONE) ||
        (status & S5PCXX_NFECCSTAT_BUSY))
        return -ETIMEDOUT;

    writel(S5PCXX_NFECCSTAT_DECODE_DONE, regs + S5PCXX_NFECCSTAT);
    count = readl(regs + S5PCXX_NFECCSECSTAT) & 0x1f;
    if ((status & S5PCXX_NFECCSTAT_FREE) ||
        count > S5PCXX_NAND_ECC_STRENGTH) {
        if (s5pcxx_nand_all_ff(data, S5PCXX_NAND_ECC_STEP) &&
            s5pcxx_nand_all_ff(parity, S5PCXX_NAND_ECC_BYTES))
            return 0;
    }
    if (count > S5PCXX_NAND_ECC_STRENGTH)
        return -EBADMSG;

    for (index = 0; index < (count + 1) / 2; index++)
        locations[index] = readl(regs + S5PCXX_NFECCERL + index * 4);
    for (index = 0; index < (count + 3) / 4; index++)
        patterns[index] = readl(regs + S5PCXX_NFECCERP + index * 4);
    for (index = 0; index < count; index++) {
        unsigned int position;
        u8 pattern;

        position = (locations[index / 2] >> ((index % 2) * 16)) & 0x3ff;
        pattern = patterns[index / 4] >> ((index % 4) * 8);
        if (position < S5PCXX_NAND_ECC_STEP)
            data[position] ^= pattern;
    }

    return count;
}

static int __bare_init s5pcxx_nand_read_page(void __iomem *regs,
                         const struct s5pcxx_nand_geometry *geometry,
                         u32 page, u8 *dest, u8 *sector_buffer,
                         unsigned int length)
{
        u8 parity[S5PCXX_NAND_ECC_OFFSET +
            S5PCXX_NAND_MAX_PAGE_SIZE / S5PCXX_NAND_ECC_STEP *
            S5PCXX_NAND_ECC_SLOT];
    unsigned int sectors, oob_length, sector, copied = 0;
    int ret;

    if (length > geometry->page_size || geometry->page_size %
        S5PCXX_NAND_ECC_STEP)
        return -EINVAL;

    sectors = geometry->page_size / S5PCXX_NAND_ECC_STEP;
    oob_length = S5PCXX_NAND_ECC_OFFSET +
             sectors * S5PCXX_NAND_ECC_SLOT;
    ret = s5pcxx_nand_read_oob(regs, geometry, page, 0, parity, oob_length);
    if (ret)
        return ret;

    for (sector = 0; sector < sectors && copied < length; sector++) {
        unsigned int count = min_t(unsigned int, S5PCXX_NAND_ECC_STEP,
                       length - copied);
        unsigned int index;

        ret = s5pcxx_nand_read_ecc_sector(regs, page,
                         sector * S5PCXX_NAND_ECC_STEP,
                         sector_buffer,
                         parity + S5PCXX_NAND_ECC_OFFSET +
                         sector * S5PCXX_NAND_ECC_SLOT);
        if (ret < 0)
            return ret;
        for (index = 0; index < count; index++)
            *dest++ = sector_buffer[index];
        copied += count;
    }

    return 0;
}

static int __bare_init s5pcxx_nand_block_bad(
        void __iomem *regs, const struct s5pcxx_nand_geometry *geometry,
        u32 block)
{
    u8 marker;
    u32 page = block * geometry->pages_per_block;
    unsigned int bits = 0;
    int ret, index;

    ret = s5pcxx_nand_read_oob(regs, geometry, page, 0, &marker, 1);
    if (ret)
        return ret;
    for (index = 0; index < 8; index++)
        bits += (marker >> index) & 1;
    if (bits < 4)
        return 1;

    page += geometry->pages_per_block - 1;
    ret = s5pcxx_nand_read_oob(regs, geometry, page, 0, &marker, 1);
    if (ret)
        return ret;
    bits = 0;
    for (index = 0; index < 8; index++)
        bits += (marker >> index) & 1;

    return bits < 4;
}

bool __bare_init s5pcxx_nand_boot_load(void *dest, size_t total_size,
                           const void *first_stage,
                           size_t first_stage_size)
{
    u8 id[6];
    struct s5pcxx_nand_geometry geometry;
    void __iomem *regs = (void __iomem *)S3C_NAND_BASE;
    u32 value, page, checked_block = ~0U;
    uintptr_t dest_start, scratch_start, ram_end;
    u8 *page_buffer;
    size_t remaining;
    int ret, bad;
    u8 *output = dest;
    const u8 *boot = first_stage;
    unsigned int index;

    if (!dest || !first_stage || !first_stage_size ||
        first_stage_size > total_size)
        return false;

    value = readl(S5P_CLK_GATE_IP1) | S5PCXX_NAND_CLOCK_GATE;
    writel(value, S5P_CLK_GATE_IP1);
    value = readl(regs + S5PCXX_NFCONF);
    value &= ~S5PCXX_NAND_TIMING_MASK;
    value |= S5PCXX_NAND_TIMING_SLOW | S5PCXX_NFCONF_ADDR_CYCLE |
         S5PCXX_NFCONF_MLC | S5PCXX_NFCONF_EXT_ECC;
    value &= ~S5PCXX_NFCONF_PAGE_2K;
    writel(value, regs + S5PCXX_NFCONF);
    value = readl(regs + S5PCXX_NFCONT) | S5PCXX_NFCONT_CS_MASK |
        S5PCXX_NFCONT_ECC_LOCK | S5PCXX_NFCONT_ENABLE;
    value &= ~S5PCXX_NFCONT_CS0;
    writel(value, regs + S5PCXX_NFCONT);

    ret = s5pcxx_nand_read_id(regs, id);
    if (ret)
        return false;
    if (s5pcxx_nand_decode_id(id, &geometry))
        return false;
    if (first_stage_size != SZ_16K || geometry.page_size != SZ_8K ||
        geometry.oob_size < S5PCXX_NAND_ECC_OFFSET +
                geometry.page_size / S5PCXX_NAND_ECC_STEP *
                S5PCXX_NAND_ECC_SLOT)
        return false;

    dest_start = (uintptr_t)dest;
    ram_end = S3C_SDRAM_BASE + SZ_512M;
    if (dest_start < S3C_SDRAM_BASE || dest_start > ram_end ||
        total_size > ram_end - dest_start)
        return false;

    scratch_start = ALIGN(dest_start + total_size, geometry.page_size);
    if (scratch_start > ram_end ||
        geometry.page_size > ram_end - scratch_start)
        return false;
    page_buffer = (u8 *)scratch_start;

    ret = s5pcxx_nand_block_bad(regs, &geometry, 0);
    if (ret)
        return false;
    for (index = 0; index < first_stage_size; index++)
        output[index] = boot[index];

    remaining = total_size - first_stage_size;
    page = S5PCXX_NAND_ROM_PAGES;
    output += first_stage_size;
    while (remaining) {
        u32 block = page >> geometry.pages_per_block_shift;
        unsigned int count;

        if (block != checked_block) {
            bad = s5pcxx_nand_block_bad(regs, &geometry, block);
            if (bad < 0)
                return false;
            if (bad) {
                if (!block)
                    return false;
                page = (block + 1) * geometry.pages_per_block;
                continue;
            }
            checked_block = block;
        }

        count = min_t(size_t, geometry.page_size, remaining);
        ret = s5pcxx_nand_read_page(regs, &geometry, page,
                       output, page_buffer, count);
        if (ret)
            return false;
        output += count;
        remaining -= count;
        page++;
    }

    return true;
}

#ifdef CONFIG_S3C_PLL_INIT
void  __bare_init s5p_init_pll(void)
{
    uint32_t reg;
    int i;

    /* Set Mux to FIN */
    writel(0, S5P_CLK_SRC0);

    writel(BOARD_APLL_LOCKTIME, S5P_xPLL_LOCK + S5P_APLL);

    /* Disable PLL */
    writel(0, S5P_xPLL_CON + S5P_APLL);
    writel(0, S5P_xPLL_CON + S5P_MPLL);

    /* Set up dividers */
    reg = readl(S5P_CLK_DIV0);
    reg &= ~(BOARD_CLK_DIV0_MASK);
    reg |= (BOARD_CLK_DIV0_VAL);
    writel(reg, S5P_CLK_DIV0);

    /* Set up PLLs */
    writel(BOARD_APLL_VAL, S5P_xPLL_CON + S5P_APLL);
    writel(BOARD_MPLL_VAL, S5P_xPLL_CON + S5P_MPLL);
    writel(BOARD_EPLL_VAL, S5P_xPLL_CON + S5P_EPLL);
    writel(BOARD_VPLL_VAL, S5P_xPLL_CON + S5P_VPLL);

    /* Wait for sync */
    for (i = 0; i < 0x10000; ++i)
        barrier();

    reg = readl(S5P_CLK_SRC0);
    reg |= 0x1111; /* switch MUX to PLL outputs */
    writel(reg, S5P_CLK_SRC0);
}
#endif /* CONFIG_S3C_PLL_INIT */
