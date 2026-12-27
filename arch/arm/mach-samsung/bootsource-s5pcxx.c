// SPDX-License-Identifier: GPL-2.0-only

#include <common.h>
#include <bootsource.h>
#include <init.h>
#include <mach/s5pcxx-boot.h>

static int s5pcxx_bootsource_init(void)
{
	enum bootsource source;
	int instance;

	s5pcxx_irom_get_bootsource(&source, &instance, NULL, NULL);

	bootsource_set_raw(source, instance);
	pr_info("iROM boot source: %s/%d\n", bootsource_to_string(source), instance);

	return 0;
}
core_initcall(s5pcxx_bootsource_init);