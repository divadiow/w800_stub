/* Exercise GD32 programming and ROM invocation boundaries against RAM. */
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"
#include "density.inc"

uint32_t flash_id, flash_size;
static uint32_t flash[0x400000 / 4];
static unsigned pid, control, hw_status, unlocks, locks, erases;
static uint32_t erased_at, erased_len;
static int mock_erase(uint32_t off, int len)
{
	++erases;
	erased_at = off;
	erased_len = len;
	return 0;
}
static gd32_rom_flash_erase_fn erase_slot = mock_erase;

#undef GD32_FMC_PID0
#undef GD32_FMC_STAT
#undef GD32_FMC_CTL
#undef GD32_FMC_TIMEOUT
#undef GD32_ROM_FLASH_ERASE_SLOT
#undef FLASH_BASE
#define GD32_FMC_PID0 pid
#define GD32_FMC_STAT hw_status
#define GD32_FMC_CTL control
#define GD32_FMC_TIMEOUT 10
#define GD32_ROM_FLASH_ERASE_SLOT ((uintptr_t)&erase_slot)
#define FLASH_BASE ((uintptr_t)flash)
#define gd32_fmc_unlock() (++unlocks)
#define gd32_fmc_lock() (++locks)
#define gd32_fmc_clear_operation_flags() ((void)0)
static uint32_t hau[0x330 / 4], reset;
uint8_t cmd_buf[BUF_SIZE];
#undef GD32_RCU_AHB2RST
#define GD32_RCU_AHB2RST reset
#undef REG32
#define REG32(addr) hau[((addr) - GD32_HAU_BASE) / 4]
#undef GD32_HAU_TIMEOUT
#define GD32_HAU_TIMEOUT 10
#include "gd_flash.inc"

int main(void)
{
	uint8_t page[257];
	flash[0] = 0x04030201;
	GD32_HAU_STATUS = GD32_HAU_BUSY;
	memset(cmd_buf, 0x55, 32);
	assert(sha256_memory_hardware((uintptr_t)flash, 3) == -1);
	for(unsigned i = 0; i < 32; i++) assert(cmd_buf[i] == 0x55);
	assert(GD32_HAU_INPUT == 0x030201 && (GD32_HAU_CONFIG & 31) == 24);
	GD32_HAU_STATUS = 0;
	GD32_HAU_DIGEST(0) = 0x89abcdef;
	GD32_HAU_DIGEST_EXT(2) = 0x12345678;
	assert(sha256_memory_hardware((uintptr_t)flash, 4) == 1);
	assert(cmd_buf[0] == 0x89 && cmd_buf[3] == 0xef && cmd_buf[28] == 0x12 && cmd_buf[31] == 0x78);
	flash[0] = 0;
	for(unsigned i = 0; i < sizeof(page); ++i) page[i] = (uint8_t)(i + 27);
	for(unsigned i = 0; i < 2; ++i)
	{
		pid = (i ? 'M' : 'I') << 16;
		flash_init();
		flash_size = flash_size_from_jedec(flash_id);
		assert(flash_size == (0x200000U << i));
		unlocks = locks = erases = 0;
		assert(!flash_program_page(0, NULL));
		assert(!flash_program_page(4, page) && !flash_program_page(flash_size, page));
		assert(!flash_program_page(UINT32_MAX - 255U, page));
		assert(!flash_erase_range(0, 0) && !flash_erase_range(1, 4096));
		assert(!flash_erase_range(0, 4095) && !flash_erase_range(flash_size - 4096, 8192));
		assert(!flash_erase_range(0xFFFFF000, 8192));
		assert(!unlocks && !locks && !erases);
		hw_status = 0;
		assert(flash_program_page(flash_size - 256, page + 1));
		assert(!memcmp((uint8_t*)flash + flash_size - 256, page + 1, 256));
		assert(unlocks == 1 && locks == 1 && !(control & GD32_FMC_PG));
		hw_status = GD32_FMC_BUSY;
		assert(!flash_program_page(0, page) && locks == 2 && flash[0] == 0);
		hw_status = 0;
		assert(flash_erase_range(flash_size - 4096, 4096) && erases == 1);
		assert(erased_at == flash_size - 4096 && erased_len == 4096);
	}
	erase_slot = NULL;
	assert(!flash_erase_range(0, 4096));
	pid = 0;
	flash_init();
	flash_size = flash_size_from_jedec(flash_id);
	assert(!flash_program_page(0, page) && !flash_erase_range(0, 4096) && !flash_erase_chip());
	puts("GD32 page, range, controller and ROM geometry checks passed");
}
