/* FMC setup adapted from the GD32VW55x SDK. See LICENSE.GigaDevice. */
#include "../hal_generic.h"

typedef int (*gd32_rom_flash_erase_fn)(uint32_t offset, int len);

static int gd32_fmc_wait_ready(void)
{
	uint32_t timeout = GD32_FMC_TIMEOUT;

	do
	{
		uint32_t status = GD32_FMC_STAT;
		if((status & GD32_FMC_BUSY) == 0)
			return (status & GD32_FMC_WPERR) == 0;
	} while(--timeout != 0);

	return 0;
}

static void gd32_fmc_unlock(void)
{
	if((GD32_FMC_CTL & GD32_FMC_LOCK) != 0)
	{
		GD32_FMC_KEY = GD32_FMC_UNLOCK_KEY0;
		GD32_FMC_KEY = GD32_FMC_UNLOCK_KEY1;
	}
}

static void gd32_fmc_lock(void)
{
	GD32_FMC_CTL |= GD32_FMC_LOCK;
}

static void gd32_fmc_clear_operation_flags(void)
{
	GD32_FMC_STAT = GD32_FMC_END | GD32_FMC_WPERR;
}

void flash_init(void)
{
	flash_id = 0x00160000u;
}

void flash_program_page(uint32_t off, const uint8_t* data)
{
	gd32_fmc_unlock();
	gd32_fmc_clear_operation_flags();

	if(gd32_fmc_wait_ready())
	{
		GD32_FMC_CTL |= GD32_FMC_PG;
		volatile uint32_t* dst = (volatile uint32_t*)(uintptr_t)(FLASH_BASE + off);

		// The shared protocol programs 256 bytes at a time within a 4 KiB sector.
		for(uint32_t i = 0; i < FLASH_PAGE_SIZE / 4u; ++i)
		{
			uint32_t word = (uint32_t)data[i * 4u]
				| ((uint32_t)data[i * 4u + 1u] << 8)
				| ((uint32_t)data[i * 4u + 2u] << 16)
				| ((uint32_t)data[i * 4u + 3u] << 24);
			dst[i] = word;
		}

		GD32_FMC_CTL &= ~GD32_FMC_PG;
	}

	gd32_fmc_lock();
}

int flash_erase_range(uint32_t src, uint32_t len)
{
	// The loader ROM takes a flash offset, using this fixed API table entry.
	gd32_rom_flash_erase_fn erase = *(gd32_rom_flash_erase_fn*)(uintptr_t)GD32_ROM_FLASH_ERASE_SLOT;
	(void)erase(src, (int)len);
	return 1;
}

int flash_erase_chip(void)
{
	gd32_fmc_unlock();
	gd32_fmc_clear_operation_flags();

	if(gd32_fmc_wait_ready())
	{
		GD32_FMC_CTL |= GD32_FMC_MER;
		GD32_FMC_CTL |= GD32_FMC_START;
		(void)gd32_fmc_wait_ready();
		GD32_FMC_CTL &= ~GD32_FMC_MER;
	}

	gd32_fmc_lock();
	return 1;
}