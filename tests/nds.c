// Exercise the actual NDS32 command sequencing with simulated status registers.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"
#undef READ_REG32
#undef WRITE_REG32
#define WRITE_REG32(a, v) write_reg(a, v)
#define READ_REG32(a) read_reg(a)

static E_SPI_MODE spi_mode;
static uint32_t opcode, address, page, sr1, sr2, enc, fifo, writes, programs;
static int fail_bus, fail_rx, ignore_wren;
uint32_t flash_id, flash_size = 0x200000;
uint8_t cmd_buf[BUF_SIZE];
int spi_bus_ready(unsigned base) { return !fail_bus; }
int spi_fifo_reset(unsigned base) { return 0; }
int spi_rx_ready(unsigned base) { return !fail_rx; }
static void nds32_dcache_invalidate(void) {}
static void write_reg(uint32_t reg, uint32_t value)
{
#if PLATFORM_ECR6600
	if(reg == SOC_PD_APB_ENCRYPT_EN) { enc = value; return; }
#endif
	switch(reg - SOC_SPI0_BASE)
	{
		case 0x20: break;
		case 0x28: address = value; break;
		case 0x24:
			opcode = value;
			if(opcode == SPIFLASH_CMD_WREN && !ignore_wren) sr1 |= 2;
			if(opcode == SPIFLASH_CMD_QUAD_INPUT_PP || opcode == SPIFLASH_CMD_PP)
			{
				page = address;
				++programs;
			}
			break;
		case 0x2c:
			if(opcode == SPIFLASH_CMD_WRSR || opcode == SPIFLASH_CMD_WRSR_2)
			{
				assert(sr1 & 2);
				++writes;
				if(opcode == SPIFLASH_CMD_WRSR)
				{
					sr1 = value & 0xfc;
					sr2 = value >> 8;
				}
				else sr2 = value;
			}
			break;
		default: assert(0);
	}
}
static uint32_t read_reg(uint32_t reg)
{
#if PLATFORM_ECR6600
	if(reg == SOC_PD_APB_ENCRYPT_EN) return enc;
#endif
	if(reg == SOC_SPI0_BASE + 0x34) return fifo;
	assert(reg == SOC_SPI0_BASE + 0x2c);
	return opcode == SPIFLASH_CMD_RDSR_1 ? sr1 : sr2;
}
#include "nds.inc"

int main(void)
{
	uint32_t data[64] = {0};
	enc = 0x1234;
	flash_id = 0x1560eb;
	sr1 = 0x98;
	sr2 = 0x40;
	assert(flash_configure(0) && sr1 == 0x98 && sr2 == 0x42 && writes == 1);
	assert(flash_configure(0) && writes == 1 && enc == 0x1234);
	assert(flash_configure(1) && sr1 == 0x80 && sr2 == 0x42 && writes == 2);
	for(int i = 0; i < 2; ++i)
	{
		address = 0;
		spi_mode = i ? SPI_MODE_QUAD : SPI_MODE_STANDARD;
		assert(flash_program_page(0x3100, (uint8_t*)data) && page == 0x3100);
	}
	assert(programs == 2);
	assert(!flash_program_page(3, (const uint8_t*)data));
	assert(!flash_program_page(flash_size, (const uint8_t*)data));
	assert(!flash_erase_range(4,4096) && !flash_erase_range(4096,1));
	assert(!flash_erase_range(0xfffff000U,8192));
	sr1 = 3;
	assert(!flash_write_enable());
	sr1 = 0;
	fail_rx = 1;
	assert(!flash_wait_busy() && !flash_write_enable() && !flash_erase_chip());
	assert(enc == 0x1234);
	fail_rx = 0;
	fail_bus = 1;
	assert(!flash_erase_range(0, 65536) && !flash_erase_range(4096, 4096));
	fail_bus = 0;
	sr1 = 0;
	ignore_wren = 1;
	assert(!flash_write_enable() && !flash_program_page(0, (uint8_t*)data));
	ignore_wren = 0;
	fifo = SPI_STATUS_TXFULL | SPI_STATUS_RXENPTY;
	assert(!flash_program_page(0, (uint8_t*)data));
	assert(hal_read_otp(256, 1, 4096, 0, 0) == UINT32_MAX);
	fifo = 0;
	assert(hal_read_otp(256, 1, 4096, 0, 0) == 256);
	assert(flash_erase_range(0, 65536 + 4096) && flash_erase_chip());
	fail_bus = 1;
	hal_spi_cmd(SPIFLASH_CMD_OTP_ENTRY);
	assert(!flash_size && hal_read_otp(256, 1, 4096, 0, 0) == UINT32_MAX);
	puts("NDS32 flash command and timeout tests passed");
}
