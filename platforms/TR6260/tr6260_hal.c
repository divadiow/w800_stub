#include "../hal_generic.h"

E_SPI_MODE spi_mode = SPI_MODE_STANDARD;

static int spi_cmd_none(uint8_t cmd)
{
	if(!spi_bus_ready(SOC_SPI0_BASE)) return -1;
	if(spi_fifo_reset(SOC_SPI0_BASE)) return -2;

	WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_TRAMODE_NONE);
	WRITE_REG32(SOC_SPI0_BASE + 0x24, cmd);

	return 0;
}

static uint32_t spi_read_cmd(uint8_t cmd, uint32_t len)
{
	if(!spi_bus_ready(SOC_SPI0_BASE)) goto fail;
	if(spi_fifo_reset(SOC_SPI0_BASE)) goto fail;
	WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_TRAMODE_RO | SPI_TRANSCTRL_RCNT(len - 1));
	WRITE_REG32(SOC_SPI0_BASE + 0x24, cmd);
	if(!spi_rx_ready(SOC_SPI0_BASE))  goto fail;
	return READ_REG32(SOC_SPI0_BASE + 0x2c);
fail:
	return -1;
}

static int flash_write_enable(void)
{
	for(unsigned retry = 0; retry < 1000; ++retry)
	{
		if(spi_cmd_none(SPIFLASH_CMD_WREN)) return 0;
		uint32_t sr = spi_read_cmd(SPIFLASH_CMD_RDSR_1, 1);
		if(sr == UINT32_MAX) return 0;
		if((sr & (SPIFLASH_STATUS_WEL | SPIFLASH_STATUS_WIP)) == SPIFLASH_STATUS_WEL) return 1;
	}
	return 0;
}

static int flash_wait_busy(void)
{
	// Chip erase can take many seconds. Bound the number of SPI transactions.
	for(uint32_t polls = 0; polls < 64000000U; ++polls)
	{
		uint32_t sr = spi_read_cmd(SPIFLASH_CMD_RDSR_1, 1);
		if(sr == UINT32_MAX) return 0;
		if(!(sr & SPIFLASH_STATUS_WIP)) return 1;
	}
	return 0;
}

static int flash_write_status(uint32_t cmd, uint32_t value, int len)
{
	if(!flash_write_enable()) return 0;
	WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_TRAMODE_WO | SPI_TRANSCTRL_WCNT(len - 1));
	WRITE_REG32(SOC_SPI0_BASE + 0x24, cmd);
	WRITE_REG32(SOC_SPI0_BASE + 0x2c, value);
	return flash_wait_busy();
}

// XIP needs quad reads. Preserve existing protection on reads and only
// unprotect parts that already used a two-byte status write, on explicit erase.
static int flash_configure(int writing)
{
	uint32_t sr1, sr2, value;
	switch(flash_id)
	{
		case 0x16701c:
		case 0x16301c:
		case 0x15701c:
			return 1;
		case 0x1820c2:
		case 0x1720c2:
			// Macronix uses bit 6 of SR1 for QE.
			sr1 = spi_read_cmd(SPIFLASH_CMD_RDSR_1, 1);
			if(sr1 == UINT32_MAX) return 0;
			value = (sr1 & 0xffU) | 0x40U;
			if(writing) value &= ~0x3cU;
			return value == (sr1 & 0xffU) || flash_write_status(SPIFLASH_CMD_WRSR, value, 1);
		case 0x146085:
		case 0x1440c8:
		case 0x1540c8:
		case 0x15400b:
		case 0x14400b:
		case 0x1560eb:
		case 0x156085:
			sr1 = spi_read_cmd(SPIFLASH_CMD_RDSR_1, 1);
			sr2 = spi_read_cmd(SPIFLASH_CMD_RDSR_2, 1);
			if(sr1 == UINT32_MAX || sr2 == UINT32_MAX) return 0;
			sr1 = (sr1 & 0xffU) | ((sr2 & 0xffU) << 8);
			value = sr1 | SPIFLASH_STATUS_QE;
			if(writing) value &= ~SPIFLASH_STATUS_BPX;
			if(value == sr1) return 1;
			if(!flash_write_status(SPIFLASH_CMD_WRSR, value, 2)) return 0;
			if(flash_id != 0x156085) return 1;
			// Some PUYA revisions require a separate status-2 write.
			// fall through
		default:
			sr2 = spi_read_cmd(SPIFLASH_CMD_RDSR_2, 1);
			if(sr2 == UINT32_MAX) return 0;
			return (sr2 & SPIFLASH_STATUS_2_QE) ||
				flash_write_status(SPIFLASH_CMD_WRSR_2, (sr2 & 0xffU) | SPIFLASH_STATUS_2_QE, 1);
	}
}

static int flash_erase_cmd(uint32_t addr, uint8_t cmd)
{
	if(!flash_write_enable()) return -1;
	if(!spi_bus_ready(SOC_SPI0_BASE)) return -1;
	if(spi_fifo_reset(SOC_SPI0_BASE)) return -2;
	WRITE_REG32(SOC_SPI0_BASE + 0x28, addr);
	WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_ADDR_EN | SPI_TRANSCTRL_TRAMODE_NONE);
	WRITE_REG32(SOC_SPI0_BASE + 0x24, cmd);
	return flash_wait_busy() ? 0 : -1;
}

static int spi_otp_read_region(uint32_t cmd, uint32_t addr, uint32_t len, uint8_t* pdata)
{
	if(!spi_bus_ready(SOC_SPI0_BASE))
		return -1;

	if(spi_fifo_reset(SOC_SPI0_BASE))
		return -2;

	WRITE_REG32(SOC_SPI0_BASE + 0x20,
		SPI_TRANSCTRL_CMD_EN |
		SPI_TRANSCTRL_ADDR_EN |
		SPI_TRANSCTRL_TRAMODE_RO |
		SPI_TRANSCTRL_DUALQUAD_REGULAR |
		SPI_TRANSCTRL_RCNT(len - 1));

	WRITE_REG32(SOC_SPI0_BASE + 0x28, addr);
	WRITE_REG32(SOC_SPI0_BASE + 0x24, cmd);

	uint32_t words = len / 4;
	uint32_t* dst = (uint32_t*)pdata;

	for(uint32_t i = 0; i < words; i++)
	{
		uint32_t timeout = 1000000U;
		while(READ_REG32(SOC_SPI0_BASE + 0x34) & SPI_STATUS_RXENPTY)
			if(!--timeout) return -1;

		dst[i] = READ_REG32(SOC_SPI0_BASE + 0x2c);
	}

	return 0;
}

int uart_try_set_baud(uint32_t baud)
{
	uint32_t uclk;
	uint32_t value = READ_REG32(UART0_BASE + 0x2c);

	uclk = 40000000;

	// Bound the product in the divisor search. DLL and DLM hold 16 bits.
	if(baud < (uclk + 32U * 65535U - 1U) / (32U * 65535U) || baud > uclk)
		return 0;

	uint32_t bestOsc = 0;
	uint32_t bestDiv = 0;

	for(uint32_t osc = 32; osc > 0; osc--)
	{
		uint32_t div = uclk / (osc * baud);

		if(div == 0) continue;

		for(int32_t d = -1; d <= 1; d++)
		{
			uint32_t testDiv = div + d;
			if(testDiv == 0 || testDiv > 65535U) continue;

			uint32_t actual = uclk / (osc * testDiv);
			uint32_t err = (actual > baud) ? actual - baud : baud - actual;

			if(err <= (baud - 1U) / 20U)
			{
				bestOsc = osc;
				bestDiv = testDiv;
				goto done;
			}
		}
	}

done:
	if(!bestDiv) return 0;
	WRITE_REG32(UART0_BASE + 0x14, bestOsc);
	WRITE_REG32(UART0_BASE + 0x2c, value | 0x80);
	WRITE_REG32(UART0_BASE + 0x20, bestDiv & 0xff);
	WRITE_REG32(UART0_BASE + 0x24, (bestDiv >> 8) & 0xff);
	WRITE_REG32(UART0_BASE + 0x2c, value & ~0x80);
	return 1;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

void uart_putc(uint8_t b)
{
	WRITE_REG32(UART0_BASE + 0x20, b);
	while(!(READ_REG32(UART0_BASE + 0x34) & 0x40));
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(uart_data_tstc(UART0_BASE))
		{
			*out = uart_data_getc(UART0_BASE);
			return 1;
		}
	}
	return 0;
}

void nds32_dcache_invalidate(void)
{
	__nds32__cctl_l1d_invalall();
	__nds32__msync_store();
	__nds32__dsb();
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(!data || off % FLASH_PAGE_SIZE ||
		!range_is_within(off, FLASH_PAGE_SIZE, 0, flash_size)) return 0;
	if(!flash_write_enable()) return 0;

	if(!spi_bus_ready(SOC_SPI0_BASE)) return 0;
	if(spi_fifo_reset(SOC_SPI0_BASE)) return 0;

	// The command register starts the transaction. Latch the address first.
	WRITE_REG32(SOC_SPI0_BASE + 0x28, off);
	if(spi_mode == SPI_MODE_QUAD)
	{
		WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_ADDR_EN | SPI_TRANSCTRL_TRAMODE_WO | SPI_TRANSCTRL_DUALQUAD_QUAD | SPI_TRANSCTRL_WCNT(FLASH_PAGE_SIZE - 1));
		WRITE_REG32(SOC_SPI0_BASE + 0x24, SPIFLASH_CMD_QUAD_INPUT_PP);
	}
	else
	{
		WRITE_REG32(SOC_SPI0_BASE + 0x20, SPI_TRANSCTRL_CMD_EN | SPI_TRANSCTRL_ADDR_EN | SPI_TRANSCTRL_TRAMODE_WO | SPI_TRANSCTRL_WCNT(FLASH_PAGE_SIZE - 1));
		WRITE_REG32(SOC_SPI0_BASE + 0x24, SPIFLASH_CMD_PP);
	}

	uint32_t words = (FLASH_PAGE_SIZE + 3) / 4;

	for(uint32_t i = 0; i < words; i++)
	{
		uint32_t timeout = 1000000U;
		while(READ_REG32(SOC_SPI0_BASE + 0x34) & SPI_STATUS_TXFULL)
			if(!--timeout) return 0;
		WRITE_REG32(SOC_SPI0_BASE + 0x2c, load_le32(data + 4U * i));
	}

	if(!flash_wait_busy()) return 0;
	nds32_dcache_invalidate();
	return 1;
}

int flash_erase_range(uint32_t src, uint32_t len)
{
	if(src % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE ||
		!range_is_within(src, len, 0, flash_size)) return 0;

	if(!flash_configure(1)) return 0;
	uint32_t cur = src;
	uint32_t end = src + len;

	while(cur < end)
	{
		if((cur % 0x10000U == 0) && (end - cur >= 0x10000U))
		{
			if(flash_erase_cmd(cur, SPIFLASH_CMD_BE) != 0) return 0;
			cur += 0x10000U;
		}
		else
		{
			if(flash_erase_cmd(cur, SPIFLASH_CMD_SE) != 0) return 0;
			cur += 0x1000U;
		}
	}

	nds32_dcache_invalidate();

	return 1;
}

int flash_erase_chip()
{
	if(!flash_configure(1)) return 0;
	if(!flash_write_enable()) return 0;
	if(spi_cmd_none(SPIFLASH_CMD_CE) != 0) return 0;
	if(!flash_wait_busy()) return 0;
	nds32_dcache_invalidate();
	return 1;
}

void flash_init(void)
{
	spiFlash_init(0xFF, 5);

	spi_cmd_none(SPIFLASH_STATUS_RSTEN);
	spi_cmd_none(SPIFLASH_STATUS_RST);
	delay_loops(400000);
	WRITE_REG32(SOC_SPI0_BASE + 0x40, (READ_REG32(SOC_SPI0_BASE + 0x40) & 0xffffff00) | 0xFF);
	WRITE_REG32(SOC_SPI0_BASE + 0x50, (READ_REG32(SOC_SPI0_BASE + 0x50) & 0xf) | SPIFLASH_READ_CMD_EB);

	flash_id = spi_read_cmd(SPIFLASH_CMD_RDID, 3) & 0xFFFFFF;

	if(!(flash_id & 0xffU) || (flash_id & 0xffU) == 0xffU || !flash_size_from_jedec(flash_id) || !flash_configure(0))
	{
		flash_id = 0;
		spi_mode = SPI_MODE_STANDARD;
		return;
	}
	spi_mode = SPI_MODE_QUAD;
}

int crc32_memory(uint32_t addr, uint32_t len, uint32_t* result)
{
	*result = crc32(0, (void*)addr, len);
	return 1;
}

int read_efuse(void)
{
	for(int i = 0; i < 8; i++)
	{
		WRITE_REG32(SOC_EFUSE_BASE, 1 | (i << 4));
		delay_loops(10000);
		uint32_t timeout = 1000000U;
		while(READ_REG32(SOC_EFUSE_BASE + 0x04) & 1U)
			if(!--timeout) return -1;
		WRITE_REG32(cmd_buf + i * 4, READ_REG32(SOC_EFUSE_BASE + 0x08));
	}
	return 32;
}

uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	if(!flash_size) return UINT32_MAX;
	uint32_t out_offset = 0;
	for(uint32_t blk = 0; blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(remain > 0)
		{
			uint32_t len = remain > 256 ? 256 : remain;
			if(spi_otp_read_region(otp_mode ? 0xEB : SPIFLASH_CMD_OTP_RD,
				addr, len, cmd_buf + out_offset)) return UINT32_MAX;
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	return out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	if(flash_size && (spi_cmd_none(cmd) || !spi_bus_ready(SOC_SPI0_BASE)))
		flash_size = 0;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0x396440B3);
	return 4;
}

extern int main(void);

int boot_main(void)
{
	uart_putc(0); // simulate bootrom last packet ack
	WRITE_REG32(CLK_EN_BASE, 0xFFFFFFFF);
	WRITE_REG32(CLK_DBB, (READ_REG32(CLK_DBB) & (~(1 << 2))) | (1 << 2));
	WRITE_REG32(CLK_MUX_BASE, 0x11);
	__builtin_nds32_setgie_dis();
	__nds32__enable_unaligned();
	_nds32_enable_dcache(1);
	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];
	memset((void*)__bss_start__, 0, (__bss_end__ - __bss_start__));
	main();
}
