/* Run the production W800 driver with register writes captured in RAM. */
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"
#include "density.inc"

uint32_t flash_id, flash_size;
uint8_t cmd_buf[BUF_SIZE] __attribute__((aligned(4)));
static uint32_t baud_reg;
static uint32_t scratch[64], opcode, address, start, erasing, erase_end;
static unsigned accesses, pages, sectors, blocks;
static bool enabled;

static uint32_t* reg_ptr(uint32_t reg)
{
	++accesses;
	if(reg == HR_UART0_BAUD_RATE_CTRL) return &baud_reg;
	if(reg >= W800_RSA_SCRATCH_BASE && reg < W800_RSA_SCRATCH_BASE + sizeof(scratch))
		return &scratch[(reg - W800_RSA_SCRATCH_BASE) / 4U];
	if(reg == W800_FLASH_CMD_ADDR) return &opcode;
	if(reg == W800_FLASH_ADDR_REG) return &address;
	assert(reg == W800_FLASH_CMD_START);
	if(opcode == 0x0002C09F) return &start;
	if(opcode == 6) { assert(!enabled); enabled = true; return &start; }
	assert(enabled && address >= FLASH_WRITE_MIN_OFFSET && address < flash_size);
	enabled = false;
	if(opcode == 0x80FF9002)
	{
		assert(!(address % FLASH_PAGE_SIZE));
		++pages;
	}
	else
	{
		assert(address == erasing);
		if(opcode == 0x80000820) { ++sectors; erasing += FLASH_SECTOR_SIZE; }
		else
		{
			assert(opcode == 0x800008D8 && !(address % FLASH_BLOCK_SIZE));
			++blocks;
			erasing += FLASH_BLOCK_SIZE;
		}
		assert(erasing <= erase_end);
	}
	return &start;
}

#undef REG32
#define REG32(reg) (*reg_ptr(reg))
#include "../platforms/W800/w800_hal.c"

int main(void)
{
	assert(uart_try_set_baud(2500000) && baud_reg == 0);
	assert(!uart_try_set_baud(3000000) && !uart_try_set_baud(0) && !uart_try_set_baud(2));
	assert(baud_reg == 0);
	for(unsigned b = 9600; b < 2500000; b += 1019)
	{
		assert(uart_try_set_baud(b));
		assert(16U * ((baud_reg & 65535U) + 1U) + (baud_reg >> 16) == (APB_CLK + b/2U)/b);
	}
	uint8_t buf[257] __attribute__((aligned(4)));
	for(unsigned i = 0; i < sizeof(buf); ++i) buf[i] = i;
	for(unsigned d = 0x13; d <= 0x1B; ++d) for(unsigned alt = 0; alt <= 0x20; alt += 0x20)
	{
		scratch[0] = ((d + alt) << 16) | 0x40EF;
		flash_init();
		flash_size = flash_size_from_jedec(flash_id);
		assert(flash_size == (d <= 0x19 ? 1U << d : 0U));
		if(!flash_size) continue;
		accesses = 0;
		assert(!flash_program_page(0, buf) && !flash_program_page(0x1F00, buf));
		assert(!flash_program_page(0x2001, buf) && !flash_program_page(0x2000, NULL));
		assert(!flash_program_page(flash_size, buf));
		assert(!flash_erase_range(0x1000, 4096) && !flash_erase_range(0x2001, 4096));
		assert(!flash_erase_range(0x2000, 0) && !flash_erase_range(0x2000, 4095));
		assert(!flash_erase_range(flash_size - 4096, 8192));
		assert(!flash_erase_range(0xFFFFF000, 0x2000));
		assert(!accesses);
		pages = sectors = blocks = 0;
		assert(flash_program_page(0x2000, buf + 1));
		assert(!memcmp(scratch, buf + 1, 256) && address == 0x2000);
		assert(flash_program_page(flash_size - 256, buf) && pages == 2);
		erasing = FLASH_WRITE_MIN_OFFSET;
		erase_end = flash_size;
		assert(flash_erase_chip() && erasing == erase_end);
		assert(sectors == 14 && blocks == flash_size / FLASH_BLOCK_SIZE - 1);
	}
	accesses = 0;
	flash_size = 0x04000000;  // Unsupported part must not alias an address into the prefix.
	assert(!flash_program_page(0x02000000, buf));
	assert(!flash_erase_range(0x02000000, 4096) && !flash_erase_chip());
	flash_size = 0;
	assert(!flash_erase_chip());
	const uint32_t unsupported[] = {0x15701c, 0x16701c, 0x16301c, 0x1720c2, 0x1820c2, 0};
	for(unsigned i = 0; i < sizeof(unsupported) / sizeof(*unsupported); ++i)
	{
		flash_id = unsupported[i];
		assert(!read_otp());
	}
	assert(!hal_read_otp(4, 1, 0, 0, 1));
	assert(hal_read_otp(4, 1, 0, UINT32_MAX, 0) == UINT32_MAX);
	assert(hal_read_otp(4, 2, UINT32_MAX, 0, 0) == UINT32_MAX);
	assert(hal_read_otp(BUF_SIZE, 2, 0, 0, 0) == UINT32_MAX);
	assert(!accesses);
	puts("W800 page, erase coverage, reserved prefix, density and OTP refusal passed");
}
