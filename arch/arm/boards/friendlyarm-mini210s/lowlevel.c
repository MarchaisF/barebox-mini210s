// SPDX-License-Identifier: GPL-2.0-only

#include <config.h>
#include <common.h>
#include <init.h>
#include <io.h>
#include <linux/sizes.h>
#include <asm/barebox-arm.h>
#include <asm/barebox-arm-head.h>
#include <mach/s3c-clocks.h>
#include <mach/s3c-iomap.h>
#include <mach/s3c-generic.h>
#include <mach/s5pcxx-boot.h>

#define IRAM_CODE_BASE		0xD0020010
#define ARM_HEAD_TEXT_BASE	(IRAM_CODE_BASE + 0x28)
#define ARM_HEAD_IMAGE_SIZE	(IRAM_CODE_BASE + 0x2c)
#define GPD0CON			0xE02000A0
#define GPD0DAT			0xE02000A4
#define MP0_1CON		(S3C_GPIO_BASE + 0x2e0)
#define MP0_3CON		(S3C_GPIO_BASE + 0x320)
#define MP0_6CON		(S3C_GPIO_BASE + 0x380)

#define ADDR_V210_SDMMC_BASE	0xD0037488
#define ADDR_CopySDMMCtoMem	0xD0037F98

static inline void __bare_init mini210s_buzzer_off(void)
{
	uint32_t value;

	value = readl(GPD0DAT) & ~1;
	writel(value, GPD0DAT);

	value = readl(GPD0CON) & ~0xf;
	value |= 1;
	writel(value, GPD0CON);
}

static inline void __bare_init mini210s_nand_pins_init(void)
{
	uint32_t value;

	value = readl(MP0_1CON);
	value = (value & ~(0xf << 8)) | (0x3 << 8);
	writel(value, MP0_1CON);
	value = readl(MP0_3CON);
	value = (value & ~0xfffff) | 0x22222;
	writel(value, MP0_3CON);
	writel(0x22222222, MP0_6CON);
}

static int __bare_init s5p_irom_load_mmc(void *dest, uint32_t start_block,
					 uint16_t block_count)
{
	typedef uint32_t (*func_t)(int32_t, uint32_t, uint16_t, uint32_t *, int8_t);
	uint32_t chbase = readl(ADDR_V210_SDMMC_BASE);
	func_t func = (func_t)readl(ADDR_CopySDMMCtoMem);
	int chan = (chbase - 0xEB000000) >> 20;

	if (chan != 0 && chan != 2)
		return 0;

	chan = func(chan, start_block, block_count, (uint32_t *)dest, 0);

	return chan ? 1 : 0;
}

static __bare_init __naked void jump_sdram(unsigned long offset)
{
	__asm__ __volatile__("sub lr, lr, %0;"
			     "mov pc, lr;" : : "r"(offset));
}

static __bare_init bool load_stage2(void *dest, size_t size)
{
	enum bootsource source;
	const void *first_stage = (const void *)(IRAM_CODE_BASE - 16);
	size_t first_stage_size = readl(first_stage);

	s5pcxx_irom_get_bootsource(&source, NULL, NULL, NULL);
	if (source == BOOTSOURCE_NAND) {
		mini210s_nand_pins_init();
		return s5pcxx_nand_boot_load(dest, size, first_stage,
					     first_stage_size);
	}
	if (source != BOOTSOURCE_MMC)
		return false;

	return s5p_irom_load_mmc(dest, 1, (size + 511) / 512);
}

static void __bare_init mini210s_init_dram_ddr2(void)
{
	void __iomem *dmc0 = IOMEM(S5P_DMC0_BASE);
	uint32_t lock;
	int i;

	/* Set DDR2 pin drive strength (MP1_0..8DRV and MP2_0..8DRV) to max 4x */
	for (i = 0x3cc; i <= 0x4ac; i += 0x20)
		writel(0x0000ffff, IOMEM(S3C_GPIO_BASE + i));
	writel(0x00003fff, IOMEM(S3C_GPIO_BASE + 0x4cc));
	for (i = 0x4ec; i <= 0x5cc; i += 0x20)
		writel(0x0000ffff, IOMEM(S3C_GPIO_BASE + i));
	writel(0x00003fff, IOMEM(S3C_GPIO_BASE + 0x5ec));

	/* PHY DLL init and coarse lock (exact Mini210s 512 MiB DDR2 sequence) */
	writel(0x00101008, dmc0 + 0x18);
	writel(0x00000086, dmc0 + 0x1c);
	writel(0x0010100a, dmc0 + 0x18);
	writel(0x0010100b, dmc0 + 0x18);
	do {
		lock = readl(dmc0 + 0x40);
	} while ((lock & 0x7) != 0x7);
	lock = ((lock & 0x3fc0) << 18) | 0x0010100b;
	writel(lock, dmc0 + 0x18);

	writel(0x0fff20d0, dmc0 + 0x00);	/* CONCONTROL (aref off) */
	writel(0x00202400, dmc0 + 0x04);	/* MEMCONTROL: 1 chip, 32-bit DDR2 */
	writel(0x20e01323, dmc0 + 0x08);	/* MEMCONFIG0: 512 MiB @ 0x20000000, interleaved */
	writel(0x30f01313, dmc0 + 0x0c);	/* MEMCONFIG1 */
	writel(0xff000000, dmc0 + 0x14);	/* PRECHCONFIG */
	writel(0x00000618, dmc0 + 0x30);	/* TIMINGAREF */
	writel(0x1a233309, dmc0 + 0x34);	/* TIMINGROW */
	writel(0x23240304, dmc0 + 0x38);	/* TIMINGDATA (WL=3, RL=4, CL=4) */
	writel(0x09c80232, dmc0 + 0x3c);	/* TIMINGPOWER */

	/* JEDEC DDR2 init commands */
	writel(0x07000000, dmc0 + 0x10);	/* NOP */
	for (i = 0; i < 0x20000; i++)
		barrier();
	writel(0x01000000, dmc0 + 0x10);	/* PALL */
	writel(0x00020000, dmc0 + 0x10);	/* EMRS2 */
	writel(0x00030000, dmc0 + 0x10);	/* EMRS3 */
	writel(0x00010002, dmc0 + 0x10);	/* EMRS1: DQS# enabled, reduced drive */
	writel(0x00000742, dmc0 + 0x10);	/* MRS: WR=4, DLL reset, CL=4, BL=4 */
	writel(0x01000000, dmc0 + 0x10);	/* PALL */
	writel(0x05000000, dmc0 + 0x10);	/* REFA */
	writel(0x05000000, dmc0 + 0x10);	/* REFA */
	writel(0x00000642, dmc0 + 0x10);	/* MRS: WR=4, CL=4, BL=4 */
	for (i = 0; i < 200; i++)
		barrier();
	writel(0x00010382, dmc0 + 0x10);	/* EMRS1: OCD defaults */
	writel(0x00010002, dmc0 + 0x10);	/* EMRS1: OCD exit */

	writel(0x0fff20f0, dmc0 + 0x00);	/* CONCONTROL: rd_fetch=2, aref_en=1 */
	writel(0xffff00ff, dmc0 + 0x28);	/* PWRDNCONFIG */
	writel(0x00202400, dmc0 + 0x04);	/* MEMCONTROL */
}

void __bare_init barebox_arm_reset_vector(uint32_t r0, uint32_t r1, uint32_t r2)
{
	uint32_t image_base, image_size;

	mini210s_buzzer_off();
	arm_cpu_lowlevel_init();

#ifdef CONFIG_S3C_PLL_INIT
	s5p_init_pll();
#endif

	if (get_pc() < IRAM_CODE_BASE)
		goto boot;

	mini210s_init_dram_ddr2();

	image_base = readl(ARM_HEAD_TEXT_BASE);
	image_size = readl(ARM_HEAD_IMAGE_SIZE);

	if (!load_stage2((void *)(image_base - 16), image_size + 16)) {
		while (1)
			;
	}

	jump_sdram(IRAM_CODE_BASE - image_base);

boot:
	barebox_arm_entry(S3C_SDRAM_BASE, SZ_512M, NULL);
}