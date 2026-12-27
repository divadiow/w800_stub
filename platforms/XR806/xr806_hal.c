#include "../hal_generic.h"

static uint32_t devclk;

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(UART0->LINE_STATUS & BIT(0))
		{
			*out = UART0->RBR_THR_DLL.RX_BUF & 0xFF;
			return 1;
		}
	}
	return 0;
}

void uart_putc(uint8_t c)
{
	while(!(UART0->LINE_STATUS & BIT(6)));
	UART0->RBR_THR_DLL.TX_HOLD = c;
}

void uart_set_baud(uint32_t baud)
{
	uint32_t div16 = baud << 4;
	uint32_t div = (devclk + (div16 >> 1)) / div16;
	if(div == 0)
		div = 1;

	UART0->HALT |= XR_UART_HALT_TX_EN;
	UART0->HALT |= XR_UART_CHANGE_BUSY;
	UART0->LINE_CTRL |= XR_UART_DLAB;
	UART0->RBR_THR_DLL.DIV_LOW = div & 0xFF;
	UART0->DLH_IER.DIV_HIGH = (div >> 8) & 0xFF;
	UART0->LINE_CTRL &= ~XR_UART_DLAB;
	UART0->HALT |= XR_UART_CHANGE_UPD;
	while((UART0->HALT & XR_UART_CHANGE_UPD));
	UART0->HALT &= ~XR_UART_CHANGE_BUSY;
	UART0->HALT &= ~XR_UART_HALT_TX_EN;
}

static void xr806_pad_func(uint32_t pin, uint32_t func)
{
	uint32_t reg = ((pin + 0x40050000) & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 1) & 0xC);
	uint32_t sh = (pin << 2) & 0x1C;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(0xF << sh)) | ((func & 0xF) << sh));
}

static void xr806_pad_drive(uint32_t pin, uint32_t level)
{
	uint32_t reg = (pin & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 2) & 4) + 0x40050014;
	uint32_t sh = (pin << 1) & 0x1E;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(3 << sh)) | ((level & 3) << sh));
}

static void xr806_pad_pull(uint32_t pin, uint32_t sel)
{
	uint32_t reg = (pin & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 2) & 4) + 0x4005001C;
	uint32_t sh = (pin << 1) & 0x1E;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(3 << sh)) | ((sel & 3) << sh));
}

static void xr806_flash_pinmux(void)
{
	if((READ_REG32(0x40040214) >> 1) & 1)
	{
		xr806_pad_func(42, 3);
		xr806_pad_func(43, 3);
		xr806_pad_func(44, 3);
		xr806_pad_func(45, 3);
		xr806_pad_drive(42, 2);
		xr806_pad_drive(43, 2);
		xr806_pad_drive(44, 2);
		xr806_pad_drive(45, 2);
		xr806_pad_pull(42, 0);
		xr806_pad_pull(43, 0);
		xr806_pad_pull(44, 1);
		xr806_pad_pull(45, 0);
	}
	else
	{
		xr806_pad_func(36, 2);
		xr806_pad_func(37, 2);
		xr806_pad_func(38, 2);
		xr806_pad_func(39, 2);
		xr806_pad_drive(36, 2);
		xr806_pad_drive(37, 2);
		xr806_pad_drive(38, 2);
		xr806_pad_drive(39, 2);
		xr806_pad_pull(36, 0);
		xr806_pad_pull(37, 0);
		xr806_pad_pull(38, 1);
		xr806_pad_pull(39, 0);
	}
}

static inline uint32_t spi_rd(uint32_t off)
{ 
	return READ_REG32(XR_SPI0_BASE + off);
}

static inline void spi_wr(uint32_t off, uint32_t v)
{
	WRITE_REG32(XR_SPI0_BASE + off, v);
}

static void spi_manual_cs_init(void)
{
	uint32_t t = spi_rd(XR_SPI_TCTRL);
	t |= XR_TCTRL_SS_OWNER | XR_TCTRL_DHB;
	t &= ~XR_TCTRL_SS_SEL_MASK;
	t |= XR_TCTRL_SS_LEVEL;
	spi_wr(XR_SPI_TCTRL, t);
}

static void spi_cs_assert(void)
{
	spi_wr(XR_SPI_TCTRL, spi_rd(XR_SPI_TCTRL) & ~XR_TCTRL_SS_LEVEL);
}

static void spi_cs_deassert(void)
{
	spi_wr(XR_SPI_TCTRL, spi_rd(XR_SPI_TCTRL) | XR_TCTRL_SS_LEVEL);
}

static int spi_tx(const uint8_t* data, uint32_t size)
{
	uint32_t count = size;

	spi_wr(XR_SPI_FCTL, spi_rd(XR_SPI_FCTL) | XR_FCTL_TF_RST);
	while((spi_rd(XR_SPI_FCTL) & XR_FCTL_TF_RST));
	spi_wr(XR_SPI_BC, size);
	spi_wr(XR_SPI_TC, size);
	spi_wr(XR_SPI_BCC, size);
	spi_wr(XR_SPI_TCTRL, spi_rd(XR_SPI_TCTRL) | XR_TCTRL_XCH);
	while(count > 0)
	{
		if(((spi_rd(XR_SPI_FST) >> 16) & 0xFF) < XR_FIFO_SIZE)
		{
			XR_SPI_REG8(XR_SPI_TXD) = *data++;
			count--;
		}
	}
	while(!(spi_rd(XR_SPI_STA) & XR_STA_TC));
	spi_wr(XR_SPI_STA, XR_STA_TC);
	return 0;
}

static int spi_rx(uint8_t* data, uint32_t size)
{
	uint32_t count = size;

	spi_wr(XR_SPI_FCTL, spi_rd(XR_SPI_FCTL) | XR_FCTL_RF_RST);
	while((spi_rd(XR_SPI_FCTL) & XR_FCTL_RF_RST));
	spi_wr(XR_SPI_BC, size);
	spi_wr(XR_SPI_TC, 0);
	spi_wr(XR_SPI_BCC, 0);
	spi_wr(XR_SPI_TCTRL, spi_rd(XR_SPI_TCTRL) | XR_TCTRL_XCH);
	while(count > 0)
	{
		uint32_t len = spi_rd(XR_SPI_FST) & 0xFF;
		while(len-- && count > 0)
		{
			*data++ = XR_SPI_REG8(XR_SPI_RXD);
			count--;
		}
	}
	while(!(spi_rd(XR_SPI_STA) & XR_STA_TC));
	spi_wr(XR_SPI_STA, XR_STA_TC);
	return 0;
}

static void flash_revive(void)
{
	xr806_pad_func(42, 7);
	xr806_pad_func(43, 7);
	xr806_pad_func(44, 7);
	xr806_pad_func(45, 7);
	xr806_pad_pull(44, 0);
	xr806_pad_pull(40, 0);
	xr806_pad_pull(41, 0);
	xr806_pad_func(36, 2);
	xr806_pad_func(37, 2);
	xr806_pad_func(38, 2);
	xr806_pad_func(39, 2);
	xr806_pad_drive(36, 2);
	xr806_pad_drive(37, 2);
	xr806_pad_drive(38, 2);
	xr806_pad_drive(39, 2);
	xr806_pad_pull(38, 1);
	xr806_pad_pull(34, 1);
	xr806_pad_pull(35, 1);
	WRITE_REG32(0x40005004, 0);
	WRITE_REG32(0x40040420, 0);
	WRITE_REG32(0x40040404, READ_REG32(0x40040404) & ~1);
	WRITE_REG32(0x40040408, READ_REG32(0x40040408) & ~1);
	xr806_pad_func(36, 7); 
	xr806_pad_func(37, 7); 
	xr806_pad_func(38, 7); 
	xr806_pad_func(39, 7); 
	xr806_pad_pull(38, 0);
	xr806_pad_pull(34, 0);
	xr806_pad_pull(35, 0);
	WRITE_REG32(0x40040404, READ_REG32(0x40040404) & ~0x40);
	WRITE_REG32(0x40040408, READ_REG32(0x40040408) & ~0x40);

	WRITE_REG32(0x40005004, 0);
	WRITE_REG32(0x40040420, 0);
	WRITE_REG32(0x40040404, READ_REG32(0x40040404) & ~1);
	WRITE_REG32(0x40040408, READ_REG32(0x40040408) & ~1);
	WRITE_REG32(0x40040404, READ_REG32(0x40040404) | 0x41);
	WRITE_REG32(0x40040408, READ_REG32(0x40040408) | 0x41);
	xr806_flash_pinmux();
	WRITE_REG32(0x40040420, 0x80000000);
	WRITE_REG32(0x40005004, 0x80000000);
	WRITE_REG32(0x40005024, 0);
	WRITE_REG32(0x40040420, 0x80000000);
	WRITE_REG32(0x40040420, 0x80000000);
	WRITE_REG32(0x40005004, 0x83);
	WRITE_REG32(0x40005008, 0x184);
	WRITE_REG32(0x40005018, 0x80208008);
	WRITE_REG32(0x40005010, 0);
	WRITE_REG32(0x40005014, 0xFFFFFFFF);

	spi_wr(XR_SPI_FCTL, spi_rd(XR_SPI_FCTL) & ~(XR_FCTL_RX_DMA | XR_FCTL_TX_DMA));
}

static int flash_read(uint32_t off, uint32_t len, uint8_t* buf)
{
	uint8_t cmd[5];
	cmd[0] = 0x0B;
	cmd[1] = (off >> 16) & 0xFF;
	cmd[2] = (off >> 8) & 0xFF;
	cmd[3] = off & 0xFF;
	cmd[4] = 0;
	spi_cs_assert();
	int ret = spi_tx(cmd, 5);
	if(ret == 0) ret = spi_rx(buf, len);
	spi_cs_deassert();
	return ret;
}

static int flash_rdid(uint32_t* id)
{
	uint8_t cmd = 0x9F;
	uint8_t raw[3];
	spi_cs_assert();
	int ret = spi_tx(&cmd, 1);
	if(ret == 0) ret = spi_rx(raw, 3);
	spi_cs_deassert();
	if(ret != 0) return ret;
	*id = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) | ((uint32_t)raw[2] << 16);
	return 0;
}

static int flash_wren(void)
{
	uint8_t cmd = 0x06;
	spi_cs_assert();
	int ret = spi_tx(&cmd, 1);
	spi_cs_deassert();
	return ret;
}

static int flash_wait_busy(void)
{
	uint8_t cmd = 0x05;
	uint8_t sr = 0;
	uint32_t clear_runs = 0;
	delay_loops(4000);
	while(1)
	{
		spi_cs_assert();
		int ret = spi_tx(&cmd, 1);
		if(ret == 0) ret = spi_rx(&sr, 1);
		spi_cs_deassert();
		if(ret != 0) return ret;
		if((sr & 1) == 0u)
		{
			if(++clear_runs >= 4)
				return 0;
		}
		else
			clear_runs = 0;
	}
}

void flash_program_page(uint32_t off, const uint8_t* data)
{
	flash_revive();
	spi_manual_cs_init();
	uint8_t cmd[4];
	cmd[0] = 0x02;
	cmd[1] = (off >> 16) & 0xFF;
	cmd[2] = (off >> 8) & 0xFF;
	cmd[3] = off & 0xFF;
	int ret = flash_wren();
	if(ret == 0)
	{
		spi_cs_assert();
		ret = spi_tx(cmd, 4);
		if(ret == 0) ret = spi_tx(data, FLASH_PAGE_SIZE);
		spi_cs_deassert();
	}
	if(ret == 0) flash_wait_busy();
}

static int flash_erase_sector(uint32_t off, bool isBlock)
{
	uint8_t cmd[4];
	cmd[0] = isBlock ? 0xD8 : 0x20;
	cmd[1] = (off >> 16) & 0xFF;
	cmd[2] = (off >> 8) & 0xFF;
	cmd[3] = off & 0xFF;
	int ret = flash_wren();
	if(ret == 0)
	{
		spi_cs_assert();
		ret = spi_tx(cmd, 4);
		spi_cs_deassert();
	}
	if(ret == 0) ret = flash_wait_busy();
	return ret;
}

int flash_erase_range(uint32_t src, uint32_t len)
{
	uint32_t addr = src & ~(FLASH_SECTOR_SIZE - 1U);
	uint32_t end = src + len;
	if(end == 0) return 0;
	while(addr < end)
	{
		flash_revive();
		spi_manual_cs_init();
		if((addr % 0x10000U == 0) && (end - addr >= 0x10000U))
		{
			if(flash_erase_sector(addr, true) != 0) return 0;
			addr += FLASH_BLOCK_SIZE;
		}
		else
		{
			if(flash_erase_sector(addr, false) != 0) return 0;
			addr += FLASH_SECTOR_SIZE;
		}
	}
	return 1;
}

int flash_erase_chip()
{
	uint8_t cmd = 0xC7;
	flash_revive();
	spi_manual_cs_init();
	int ret = flash_wren();
	if(ret == 0)
	{
		spi_cs_assert();
		ret = spi_tx(&cmd, 1);
		spi_cs_deassert();
	}
	if(ret == 0) ret = flash_wait_busy();
	return ret == 0;
}

void flash_init(void)
{
	uint32_t id;
	flash_revive();
	spi_manual_cs_init();
	if(flash_rdid(&id) == 0)
		flash_id = id;
}

void stub_flash_read(void* dest, uint32_t off, size_t len)
{
	flash_revive();
	spi_manual_cs_init();
	flash_read(off, (uint32_t)len, (uint8_t*)dest);
}

int sha256_memory_hardware(uint32_t addr, uint32_t len)
{
	struct sha256_state state = { 0 };
	uint32_t remaining = len;

	sha256_init(&state);
	while(remaining > 0)
	{
		uint32_t chunk = remaining > sizeof(cmd_buf) ? sizeof(cmd_buf) : remaining;
		flash_revive();
		spi_manual_cs_init();
		flash_read(addr, chunk, cmd_buf);
		sha256_process(&state, cmd_buf, chunk);
		addr += chunk;
		remaining -= chunk;
	}
	sha256_done(&state, cmd_buf);
	return 1;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0x95C1A37C); // XR806
	WRITE_REG32(cmd_buf + 4, READ_REG32(0x40040214)); // SIP or not (XR806A or B)
	return 8;
}

uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	uint32_t out_offset = 0;
	for(uint32_t blk = 0; blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(remain > 0)
		{
			uint32_t len = remain > 256 ? 256 : remain;
			if(otp_mode)
				flash_read(addr, len, cmd_buf + out_offset);
			else
			{
				uint8_t cmd[5];
				cmd[0] = 0x48;
				cmd[1] = (addr >> 16) & 0xFF;
				cmd[2] = (addr >> 8) & 0xFF;
				cmd[3] = addr & 0xFF;
				cmd[4] = 0;
				spi_cs_assert();
				spi_tx(cmd, 5);
				spi_rx(cmd_buf + out_offset, len);
				spi_cs_deassert();
			}
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	return out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	spi_cs_assert();
	spi_tx(&cmd, 1);
	spi_cs_deassert();
}

int read_efuse(void)
{
	for(uint32_t i = 0; i < 32; i++) WRITE_REG32(cmd_buf + i * 4, READ_REG32(XR_EFUSE_BASE + 0x100 + i * 4));
	return 128;
}

void xr806_clock_init(void)
{
	uint32_t pll = READ_REG32(XR_PRCM_SYS_PLL_CTRL);
	uint32_t hosc = READ_REG32(XR_PRCM_SYS_HOSC_CTRL);
	uint32_t dev = READ_REG32(XR_PRCM_DEV_CLK_CTRL);
	if((pll & (1 << 31)) == 0)
		return;
	uint32_t mval = (dev >> 8) & 7;
	uint32_t n = (dev & 0xF) + 1;
	uint32_t m;
	switch(mval)
	{
		case 0: m = 4; break;
		case 1: m = 5; break;
		case 2: m = 6; break;
		case 3: m = 7; break;
		case 4: m = 9; break;
		default: return;
	}
	devclk = XR_SYS_PLL_CLOCK / (m * n);

	WRITE_REG32(XR_CCM_APBS_CLKCFG, XR_APBS_SRC_DEVCLK);
	while(READ_REG32(XR_CCM_APBS_CLKCFG) != XR_APBS_SRC_DEVCLK);
}

extern int main(void);

__attribute__((section(".Reset_Handler"), used, naked))
void Reset_Handler(void)
{
	__asm volatile("cpsid i");
	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];
	extern uint8_t __StackTop[];
	__asm volatile ("msr msp, %0\n" :: "r" (__StackTop));
	memset((void*)__bss_start__, 0, (__bss_end__ - __bss_start__));
	xr806_clock_init();
	main();
}
