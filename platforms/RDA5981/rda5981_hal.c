#include "../hal_generic.h"

#define CRC_CHUNK_SIZE   (sizeof(cmd_buf) / 2)
#define CRC_CHUNK_WORDS  (CRC_CHUNK_SIZE / sizeof(uint32_t))

uint32_t SystemCoreClock = RDA_SYS_CLK_FREQUENCY_160M;
uint32_t AHBBusClock = RDA_BUS_CLK_FREQUENCY_80M;

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(RDA_UART0->LSR & RXFIFO_EMPTY_MASK)
		{
			*out = RDA_UART0->RBR & 0xFF;
			return 1;
		}
	}
	return 0;
}

void uart_set_baud(uint32_t baud)
{
	uint32_t baud_divisor;
	uint32_t baud_mod;
	uint32_t ier_temp;

	baud_divisor = (AHBBusClock / baud) >> 4;
	baud_mod = (AHBBusClock / baud) & 0x0F;

	ier_temp = RDA_UART0->IER;
	RDA_UART0->LCR |= (1 << 7); //enable load devisor register
	RDA_UART0->DLL = (baud_divisor >> 0) & 0xFF;
	RDA_UART0->DLH = (baud_divisor >> 8) & 0xFF;
	RDA_UART0->LCR &= ~(1 << 7);// after loading, disable load devisor register
	RDA_UART0->IER = ier_temp;
	RDA_UART0->LCR |= (1 << 7); //enable load devisor register
	RDA_UART0->DL2 = (baud_mod >> 1) + ((baud_mod - (baud_mod >> 1)) << 4);
	RDA_UART0->LCR &= ~(1 << 7);// after loading, disable load devisor register
}

static inline void wr_rf_usb_reg(unsigned char a, unsigned short d, int isusb)
{
	while(RF_SPI_REG & (0x01UL << 31));
	while(RF_SPI_REG & (0x01UL << 31));
	RF_SPI_REG = (unsigned int)d | ((unsigned int)a << 16) | (0x01UL << 25) | ((isusb) ? (0x01UL << 27) : 0x00UL);
}

static inline void rd_rf_usb_reg(unsigned char a, unsigned short* d, int isusb)
{
	while(RF_SPI_REG & (0x01UL << 31));
	while(RF_SPI_REG & (0x01UL << 31));
	RF_SPI_REG = ((unsigned int)a << 16) | (0x01UL << 24) | (0x01UL << 25) | ((isusb) ? (0x01UL << 27) : 0x00UL);
	__asm volatile ("nop");
	while(RF_SPI_REG & (0x01UL << 31));
	while(RF_SPI_REG & (0x01UL << 31));
	*d = (unsigned short)(RF_SPI_REG & 0xFFFFUL);
}
void rda_ccfg_ck(void)
{
	unsigned short val = 0U, cfg = 0U;
	cfg = (RDA_SCU->CORECFG >> 11) & 0x07U;
	rd_rf_usb_reg(0xA4, &val, 0);
	if(((CLK_FREQ_40M << 1) | CLK_FREQ_40M) == cfg)
	{
		val |= (0x01U << 12);
	}
	cfg ^= (((SYS_CPU_CLK << 1) | AHB_BUS_CLK) & 0x07U);
	val &= ~(0x07U << 9);
	val |= (cfg << 9);
	val &= ~(0x01U);
	wr_rf_usb_reg(0xA4, val, 0);
}

/* Poll counts are upper bounds, not calibrated times. Whole-chip erase can
 * take minutes, so its WIP budget is separate from page and block commands. */
#ifndef RDA_CTL_POLLS
#define RDA_CTL_POLLS          1000000U
#define RDA_WEL_POLLS          10000U
#define RDA_WIP_POLLS          20000000U
#define RDA_CHIP_POLLS         500000000U
#endif

#define RDA_STATUS_WIP 1U
#define RDA_STATUS_WEL 2U

static int flash_fault(void)
{
	// A timeout may leave the array busy or cached data stale. Require reinitialization.
	flash_size = 0;
	return 0;
}

static int wait_busy_down(void)
{
	for(uint32_t n = RDA_CTL_POLLS; n; --n)
		if(!(READ_REG32(FLASH_CTL_STATUS_REG) & 1U)) return 1;
	return flash_fault();
}

static int spi_wait_status(uint32_t mask, uint32_t expected, uint32_t polls)
{
	while(polls--)
	{
		WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, CMD_READ_STATUS_REGISTER);
		if(!wait_busy_down()) return 0;
		if((READ_REG32(FLASH_CTL_RX_FIFO_DATA_REG) & mask) == expected) return 1;
	}
	return flash_fault();
}

static int spi_wip_reset(void)
{
	return spi_wait_status(RDA_STATUS_WIP, 0, RDA_WIP_POLLS);
}

static int spi_write_enable(void)
{
	if(!wait_busy_down() || !spi_wip_reset()) return 0;
	WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, CMD_WRITE_ENABLE);
	// The ROM polls WEL (0x1ddc). WIP clear alone cannot confirm WREN.
	return wait_busy_down() &&
		spi_wait_status(RDA_STATUS_WIP | RDA_STATUS_WEL, RDA_STATUS_WEL, RDA_WEL_POLLS);
}

static int spi_flash_flush_cache(void)
{
	WRITE_REG32(0x40014004U, 1U);
	delay_loops(8);
	for(uint32_t n = RDA_CTL_POLLS; n; --n)
		if(!(READ_REG32(0x40014004U) & 0x80000000U)) return 1;
	return flash_fault();
}

static int flash_valid(uint32_t off, uint32_t len)
{
	return range_is_within(off, len, 0, MIN(flash_size, 1U << 24));
}

static int flash_write_page(uint32_t off, const uint8_t* data)
{
	if(!spi_write_enable()) return 0;
	for(unsigned i = 0; i < FLASH_PAGE_SIZE; ++i)
		WRITE_REG8(FLASH_CTL_TX_FIFO_DATA_REG, data[i]);
	WRITE_REG32(FLASH_CTL_TX_BLOCK_SIZE_REG, FLASH_PAGE_SIZE << 8);
	WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, CMD_PAGE_PROGRAM | (off << 8));
	return wait_busy_down() && spi_wip_reset();
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(!data || off % FLASH_PAGE_SIZE || !flash_valid(off, FLASH_PAGE_SIZE)) return 0;
	return flash_write_page(off, data) && spi_flash_flush_cache();
}

int flash_erase_range(uint32_t off, uint32_t len)
{
	if(off % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE || !flash_valid(off, len)) return 0;
	while(len)
	{
		bool block = !(off % FLASH_BLOCK_SIZE) && len >= FLASH_BLOCK_SIZE;
		uint32_t size = block ? FLASH_BLOCK_SIZE : FLASH_SECTOR_SIZE;
		uint32_t cmd = block ? CMD_64KB_BLOCK_ERASE : CMD_4KB_SECTOR_ERASE;
		if(!spi_write_enable()) return 0;
		WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, cmd | (off << 8));
		if(!wait_busy_down() || !spi_wip_reset()) return 0;
		off += size;
		len -= size;
	}
	return spi_flash_flush_cache();
}

int flash_erase_chip(void)
{
	// The ROM boot partitions occupy sector zero. Take a fresh snapshot
	// and verify the entire sector after restoring it through the controller.
	if(flash_size <= FLASH_SECTOR_SIZE || flash_size > (1U << 24)) return 0;
	if(!wait_busy_down() || !spi_wip_reset() || !spi_flash_flush_cache()) return 0;
	memcpy(cmd_buf, (const void*)FLASH_BASE, FLASH_SECTOR_SIZE);
	if(!spi_write_enable()) return 0;
	WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, CMD_CHIP_ERASE);
	if(!wait_busy_down() || !spi_wait_status(RDA_STATUS_WIP, 0, RDA_CHIP_POLLS)) return 0;
	for(uint32_t i = 0; i < FLASH_SECTOR_SIZE; i += FLASH_PAGE_SIZE)
		if(!flash_write_page(i, cmd_buf + i)) return 0;
	if(!spi_flash_flush_cache()) return 0;
	const volatile uint8_t* restored = (const volatile uint8_t*)FLASH_BASE;
	for(uint32_t i = 0; i < FLASH_SECTOR_SIZE; ++i)
		if(restored[i] != cmd_buf[i]) return flash_fault();
	return 1;
}

void flash_init(void)
{
	flash_id = 0;
	if(!wait_busy_down() || !spi_wip_reset()) return;
	WRITE_REG32(FLASH_CTL_TX_BLOCK_SIZE_REG, 3 << 8);
	if(!wait_busy_down() || !spi_wip_reset()) return;
	WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, CMD_READ_FLASH_ID);
	if(!wait_busy_down()) return;
	uint32_t status3 = READ_REG32(FLASH_CTL_RX_FIFO_DATA_REG);
	uint32_t status4 = READ_REG32(FLASH_CTL_RX_FIFO_DATA_REG);
	uint32_t status5 = READ_REG32(FLASH_CTL_RX_FIFO_DATA_REG);
	flash_id = ((status5 & 0xFF) << 16) | ((status4 & 0xFF) << 8) | (status3 & 0xFF);
}

static void rda_crc_start(uint32_t src, uint32_t len)
{
	RDA_DMACFG->dma_src = src;
	RDA_DMACFG->dma_len = len;
	RDA_DMACFG->dma_int_out &= ~AHB_DMA_DONE;
	RDA_DMACFG->dma_ctrl = 0x08 | (TX_CRC_MODE << 28);
}

static int dma_wait(void)
{
	for(uint32_t polls = 10000000U; polls; --polls)
		if(RDA_DMACFG->dma_int_out & AHB_DMA_DONE) return 1;
	// The DMA source lives in the shared command buffer. Do not start another CRC.
	return flash_fault();
}

int crc32_memory(uint32_t addr, uint32_t len, uint32_t* result)
{
	uint8_t* src = (uint8_t*)addr;

	uint32_t chunks = len / CRC_CHUNK_SIZE;
	uint32_t tail = len % CRC_CHUNK_SIZE;

	uint32_t* buf[2] = { (uint32_t*)cmd_buf, (uint32_t*)(cmd_buf + CRC_CHUNK_SIZE) };

	uint32_t cur = 0;
	bool dma_active = false;

	RDA_DMACFG->dma_func_ctrl = 0x000F0003;
	RDA_DMACFG->crc_gen = 0x04C11DB7;
	RDA_DMACFG->crc_init_val = 0xFFFFFFFF;
	RDA_DMACFG->crc_out_xorval = 0;

	if(chunks)
	{
		memcpy(buf[0], src, CRC_CHUNK_SIZE);
		src += CRC_CHUNK_SIZE;

		rda_crc_start((uint32_t)buf[0], CRC_CHUNK_WORDS);
		dma_active = true;
		cur = 1;

		while(--chunks)
		{
			memcpy(buf[cur], src, CRC_CHUNK_SIZE);
			src += CRC_CHUNK_SIZE;

			if(!dma_wait()) return 0;
			rda_crc_start((uint32_t)buf[cur], CRC_CHUNK_WORDS);

			cur ^= 1;
		}
	}

	uint32_t tail_words = tail >> 2;
	if(tail) memcpy(buf[cur], src, tail);
	if(dma_active && !dma_wait()) return 0;
	if(tail_words)
	{
		rda_crc_start((uint32_t)buf[cur], tail_words);
		if(!dma_wait()) return 0;
	}

	// A byte-only tail still continues the CRC of all completed chunks.
	uint32_t crc = (dma_active || tail_words) ? RDA_DMACFG->crc_out_val : 0xFFFFFFFFU;
	uint8_t* p = (uint8_t*)buf[cur];
	for(uint32_t i = tail_words << 2; i < tail; ++i) crc = crc32_update_wire(crc, p[i]);
	if(result) *result = crc ^ 0xFFFFFFFFU;
	return 1;
}

uint16_t efuse_read_page(uint8_t page)
{
	volatile uint32_t* reg = (volatile uint32_t*)0x4001301C;

	while(*reg & BIT31);

	*reg = 0x03B80000;
	delay_loops(2000);

	while(*reg & BIT31);

	uint32_t base = (*reg & 0x0000FF00) | ((page << 4) & 0xFF);

	*reg = 0x02B80000 | base | 0x0E;
	delay_loops(2000);

	while(*reg & BIT31);

	*reg = 0x02B80000 | base | 0x0F;
	delay_loops(2000);

	while(*reg & BIT31);

	*reg = 0x02B80000 | base | 0x0E;
	delay_loops(2000);

	while(*reg & BIT31);

	*reg = 0x02B80000 | base;
	delay_loops(2000);

	while(*reg & BIT31);

	*reg = 0x03BF0000;
	delay_loops(2000);

	while(*reg & BIT31);

	return (uint16_t)(*reg);
}

int read_efuse(void)
{
	for(uint8_t page = 0; page < 16; page++)
	{
		uint16_t value = efuse_read_page(page);

		cmd_buf[(page * 2 + 0)] = (uint8_t)(value & 0xFF);
		cmd_buf[(page * 2 + 1)] = (uint8_t)(value >> 8);
	}
	return 32;
}

uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	if(!flash_size || !wait_busy_down()) return 0;
	uint32_t out_offset = 0;
	for(uint32_t blk = 0; blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(remain > 0)
		{
			uint32_t len = remain > 16 ? 16 : remain;
			if(!spi_wip_reset()) return 0;
			WRITE_REG32(FLASH_CTL_TX_BLOCK_SIZE_REG, len << 8);
			if(!wait_busy_down()) return 0;
			if(!spi_wip_reset()) return 0;
			WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, (otp_mode ? 0x03 : 0x48) | (addr << 8));
			if(!wait_busy_down()) return 0;
			for(uint32_t i = 0; i < len; i++)
				(cmd_buf + out_offset)[i] = READ_REG32(FLASH_CTL_RX_FIFO_DATA_REG) & 0xFF;
			if(!spi_wip_reset()) return 0;
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	return out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	if(!wait_busy_down() || !spi_wip_reset()) return;
	WRITE_REG32(FLASH_CTL_TX_CMD_ADDR_REG, cmd);
	if(wait_busy_down()) spi_wip_reset();
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0x7272742E); // RDA5981
	WRITE_REG32(cmd_buf + 4, RDA_GPIO->REVID);
	return 8;
}

extern int main(void);

// The compiler may spill locals before a C statement that changes MSP.
// Set the stack before entering any ordinary C code.
__attribute__((section(".Reset_Handler"), used, naked, noreturn))
void Reset_Handler(void)
{
	__asm volatile ("cpsid i\n"
	                "ldr r0, =__StackTop\n"
	                "msr msp, r0\n"
	                "b stub_start\n"
	                ".ltorg");
}

__attribute__((used, noinline, noreturn))
static void stub_start(void)
{
#ifdef __ARM_FP
	OR_REG32(0xE000ED88, 0xF << 20);
#endif
	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];
	memset((void*)__bss_start__, 0, (__bss_end__ - __bss_start__));
	void rda_ccfg_ck(void);
	rda_ccfg_ck();
	// enable dma clock
	RDA_SCU->CLKGATE0 |= (1 << 18);
	main();
	for(;;) {}
}
