/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef __MACH_S5PCXX_BOOT_H
#define __MACH_S5PCXX_BOOT_H

#include <bootsource.h>
#include <io.h>
#include <linux/compiler_types.h>
#include <linux/types.h>

#define S5PCXX_OM_STAT		0xE010E100
#define S5PCXX_IROM_SDMMC_BASE	0xD0037488
#define S5PCXX_SDMMC0_BASE	0xEB000000
#define S5PCXX_SDMMC2_BASE	0xED000000

static __always_inline void s5pcxx_irom_get_bootsource(
		enum bootsource *source, int *instance, u32 *om_stat,
		u32 *sdmmc_base)
{
	enum bootsource om_source = BOOTSOURCE_UNKNOWN;
	u32 om = readl(S5PCXX_OM_STAT) & 0x3f;
	u32 base = readl(S5PCXX_IROM_SDMMC_BASE);

	if (!(om & 0x30)) {
		switch (om & 0x0e) {
		case 0x02:
		case 0x04:
		case 0x06:
			om_source = BOOTSOURCE_NAND;
			break;
		case 0x0c:
		case 0x0e:
			om_source = BOOTSOURCE_MMC;
			break;
		case 0x08:
		case 0x0a:
			om_source = BOOTSOURCE_ONENAND;
			break;
		}
	}

	if (source)
		*source = om_source;
	if (instance)
		*instance = BOOTSOURCE_INSTANCE_UNKNOWN;

	if (base == S5PCXX_SDMMC2_BASE) {
		if (source)
			*source = BOOTSOURCE_MMC;
		if (instance)
			*instance = 2;
	} else if (base == S5PCXX_SDMMC0_BASE) {
		if (source && om_source == BOOTSOURCE_NAND) {
			*source = BOOTSOURCE_UNKNOWN;
		} else if (source) {
			*source = BOOTSOURCE_MMC;
		}
		if (instance && source && *source == BOOTSOURCE_MMC)
			*instance = 0;
	}

	if (om_stat)
		*om_stat = om;
	if (sdmmc_base)
		*sdmmc_base = base;
}

bool s5pcxx_nand_boot_load(void *dest, size_t total_size,
			  const void *first_stage, size_t first_stage_size);

#endif