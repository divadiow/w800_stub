#include "../hal_generic.h"

uint32_t stub_uart = GD32_USART0;

static void gpio_uart_pin(uint32_t port, unsigned pin, unsigned af)
{
	volatile uint32_t* afsel = pin < 8u ? &GD32_GPIO_AFSEL0(port) : &GD32_GPIO_AFSEL1(port);
	unsigned af_shift = (pin & 7u) * 4u;
	unsigned pin_shift = pin * 2u;

	*afsel = (*afsel & ~(0xFU << af_shift)) | ((uint32_t)af << af_shift);
	GD32_GPIO_CTL(port) = (GD32_GPIO_CTL(port) & ~(3u << pin_shift)) | (2u << pin_shift);
	GD32_GPIO_PUD(port) &= ~(3u << pin_shift);
	GD32_GPIO_OMODE(port) &= ~(1u << pin);
	GD32_GPIO_OSPD(port) = (GD32_GPIO_OSPD(port) & ~(3u << pin_shift)) | (2u << pin_shift);
}

static uint32_t uart_clock(uint32_t uart)
{
	static const uint8_t ahb_shift[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 7, 8, 9 };
	static const uint8_t apb_shift[] = { 0, 0, 0, 0, 1, 2, 3, 4 };
	static const uint32_t pll_hz[] = { 192000000u, 240000000u, 320000000u, 480000000u };
	uint32_t cfg = GD32_RCU_CFG0;
	unsigned clock = (cfg >> 2) & 3u;
	uint32_t sysclk = GD32_RCU_IRC16M_HZ;

	if(clock == 1u)
		sysclk = GD32_RCU_HXTAL_HZ;
	else if(clock == GD32_RCU_SCS_PLLDIG)
	{
		uint32_t pll = GD32_RCU_PLLDIGCFG0;
		sysclk = pll_hz[(pll >> 24) & 3u] / ((pll >> 26) + 1u);
	}

	if(uart == GD32_USART0)
	{
		switch(GD32_RCU_CFG1 >> 30)
		{
			case 1: return sysclk;
			case 2: return GD32_RCU_LXTAL_HZ;
			case 3: return GD32_RCU_IRC16M_HZ;
		}
	}

	unsigned apb = uart == GD32_UART2 ? (cfg >> 13) & 7u : (cfg >> 10) & 7u;
	return sysclk >> (ahb_shift[(cfg >> 4) & 0xFu] + apb_shift[apb]);
}

static uint32_t uart_divisor(uint32_t uart, uint32_t baud)
{
	uint32_t clock = uart_clock(uart);
	bool over8 = (GD32_USART_CTL0(uart) & GD32_USART_CTL0_OVSMOD) != 0;
	if(!baud || baud > clock / (over8 ? 8U : 16U)) return 0;
	// The low nibble holds four fractional bits, or just three at 8x.
	// Round the effective divisor before packing it and never truncate it.
	uint32_t div = (clock + baud / 2U) / baud;
	if(div > (GD32_USART_BAUD_MASK >> over8)) return 0;
	return over8 ? ((div & ~7U) << 1) | (div & 7U) : div;
}

void uart_putc(uint8_t b)
{
	GD32_USART_TDATA(stub_uart) = b;
	while((GD32_USART_STAT(stub_uart) & GD32_USART_STAT_TBE) == 0u);
}

static bool uart_selected;

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	static const uint32_t ports[] = { GD32_USART0, GD32_UART1, GD32_UART2 };
	while(loops--)
	{
		if(!uart_selected)
		{
			for(unsigned i = 0; i < sizeof(ports)/sizeof(*ports); ++i)
			{
				uint32_t port = ports[i];
				if(GD32_USART_STAT(port) & GD32_USART_STAT_ORERR)
					GD32_USART_INTC(port) = GD32_USART_INTC_OREC;
				if((GD32_USART_STAT(port) & GD32_USART_STAT_RBNE) &&
					(uint8_t)GD32_USART_RDATA(port) == OBK_STUB_MAGIC)
				{
					stub_uart = port;
					uart_selected = true;
					*out = OBK_STUB_MAGIC;
					return 1;
				}
			}
			continue;
		}
		if(GD32_USART_STAT(stub_uart) & GD32_USART_STAT_ORERR) GD32_USART_INTC(stub_uart) = GD32_USART_INTC_OREC;
		if(GD32_USART_STAT(stub_uart) & GD32_USART_STAT_RBNE)
		{
			*out = (uint8_t)GD32_USART_RDATA(stub_uart);
			return 1;
		}
	}
	return 0;
}

int uart_try_set_baud(uint32_t baud)
{
	uint32_t div = uart_divisor(stub_uart, baud);
	if(!div) return 0;
	GD32_USART_CTL0(stub_uart) &= ~GD32_USART_CTL0_UEN;
	GD32_USART_BAUD(stub_uart) = div;
	GD32_USART_CTL0(stub_uart) |= GD32_USART_CTL0_UEN;
	return 1;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

static void uart_init_gd(uint32_t uart)
{
	uint32_t gpioa = GD32_GPIOA;
	uint32_t gpiob = GD32_GPIOB;
	if(uart == GD32_UART2)
	{
		GD32_RCU_APB2EN |= 1u << 4;
		GD32_RCU_AHB1EN |= 1u << 0;
		gpio_uart_pin(gpioa, 6, 10);
		gpio_uart_pin(gpioa, 7, 8);
	}
	else if(uart == GD32_UART1)
	{
		GD32_RCU_AHB1EN |= 1u << 0;
		GD32_RCU_APB1EN |= 1u << 17;
		gpio_uart_pin(gpioa, 4, 0);
		gpio_uart_pin(gpioa, 5, 0);
	}
	else if(uart == GD32_USART0)
	{
		GD32_RCU_APB1EN |= 1u << 18;
		GD32_RCU_AHB1EN |= (1u << 0) | (1u << 1);
		gpio_uart_pin(gpioa, 8, 2);
		gpio_uart_pin(gpiob, 15, 8);
	}
	else
	{
		return;
	}

	/* Reset the selected peripheral before programming its format and baud. */
	if(uart == GD32_UART2)
	{
		GD32_RCU_APB2RST |= 1u << 4;
		GD32_RCU_APB2RST &= ~(1u << 4);
	}
	else
	{
		unsigned reset_bit = uart == GD32_UART1 ? 17u : 18u;
		GD32_RCU_APB1RST |= 1u << reset_bit;
		GD32_RCU_APB1RST &= ~(1u << reset_bit);
	}
	GD32_USART_BAUD(uart) = uart_divisor(uart, 115200u);
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_REN;
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_TEN;
	GD32_USART_RFCS(uart) |= GD32_USART_RFCS_RFEN;
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_UEN;
}

void uart_init(void)
{
	uart_selected = false;
	uart_init_gd(GD32_USART0);
	uart_init_gd(GD32_UART1);
	uart_init_gd(GD32_UART2);
}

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

void flash_init(void)
{
	// PID0 is returned little-endian by get_chip_data. Its third character
	// distinguishes 2 MiB (I) and 4 MiB (M) products.
	switch((GD32_FMC_PID0 >> 16) & 0xffu)
	{
		case 'I': flash_id = 0x00150000u; break;
		case 'M': flash_id = 0x00160000u; break;
		default: flash_id = 0; break;
	}
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(!data || off % FLASH_PAGE_SIZE ||
		!range_is_within(off, FLASH_PAGE_SIZE, 0, flash_size)) return 0;
	gd32_fmc_unlock();
	gd32_fmc_clear_operation_flags();

	int ok = gd32_fmc_wait_ready();
	if(ok)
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

		ok = gd32_fmc_wait_ready();
		GD32_FMC_CTL &= ~GD32_FMC_PG;
	}

	gd32_fmc_lock();
	return ok;
}

int flash_erase_range(uint32_t src, uint32_t len)
{
	if(src % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE ||
		!range_is_within(src, len, 0, flash_size)) return 0;
	// The loader ROM takes a flash offset, using this fixed API table entry.
	gd32_rom_flash_erase_fn erase = *(gd32_rom_flash_erase_fn*)(uintptr_t)GD32_ROM_FLASH_ERASE_SLOT;
	if(!erase) return 0;
	// The shared erase path verifies the result against the array.
	(void)erase(src, (int)len);
	return 1;
}

int flash_erase_chip(void)
{
	if(!flash_size) return 0;
	gd32_fmc_unlock();
	gd32_fmc_clear_operation_flags();

	int ok = gd32_fmc_wait_ready();
	if(ok)
	{
		GD32_FMC_CTL |= GD32_FMC_MER;
		GD32_FMC_CTL |= GD32_FMC_START;
		ok = gd32_fmc_wait_ready();
		GD32_FMC_CTL &= ~GD32_FMC_MER;
	}

	gd32_fmc_lock();
	return ok;
}

int sha256_memory_hardware(uint32_t addr, uint32_t len)
{
	const uint8_t* input = (const uint8_t*)(uintptr_t)addr;
	uint32_t tail = len % 4;

	GD32_RCU_AHB2RST |= GD32_RCU_HAU;
	GD32_RCU_AHB2RST &= ~GD32_RCU_HAU;
	GD32_HAU_CONTROL = GD32_HAU_SHA256 | GD32_HAU_BYTE_SWAP;
	GD32_HAU_CONTROL |= GD32_HAU_START;
	GD32_HAU_CONFIG = tail * 8;

	for(uint32_t words = len / 4; words != 0; --words)
	{
		uint32_t word;
		memcpy(&word, input, sizeof(word));
		GD32_HAU_INPUT = word;
		input += sizeof(word);
	}
	if(tail)
	{
		uint32_t word = 0;
		memcpy(&word, input, tail);
		GD32_HAU_INPUT = word;
	}

	GD32_HAU_CONFIG |= GD32_HAU_CALCULATE;
	uint32_t remaining = GD32_HAU_TIMEOUT;
	while(GD32_HAU_STATUS & GD32_HAU_BUSY)
	{
		if(--remaining == 0)
			return -1;
	}

	// Digest registers 5 through 7 live in the extended output bank.
	for(unsigned i = 0; i < 8; ++i)
	{
		uint32_t value = i < 5 ? GD32_HAU_DIGEST(i) : GD32_HAU_DIGEST_EXT(i - 5);
		cmd_buf[4 * i + 0] = value >> 24;
		cmd_buf[4 * i + 1] = value >> 16;
		cmd_buf[4 * i + 2] = value >> 8;
		cmd_buf[4 * i + 3] = value;
	}
	return 1;
}

int rf_efuse_map_get(uint8_t map[64])
{
	uint8_t raw[64];

	for(int i = 0; i < 64; i++)
		raw[i] = RF_EFUSE_BASE[i];

	memset(map, 0, 64);

	int pos = 0;

	while(pos < 64)
	{
		uint8_t hdr = raw[pos++];

		if(hdr == 0xFF)
			break;

		uint8_t block = hdr >> 4;
		uint8_t bitmap = hdr & 0x0F;

		for(int i = 0; i < 4; i++)
		{
			if(bitmap & (1U << i))
			{
				if(pos >= 64) return 0;

				uint8_t index = block * 4 + i;

				if(index < 64)
					map[index] = raw[pos++];
			}
		}
	}
	return 1;
}

int read_efuse(void)
{
	return rf_efuse_map_get(cmd_buf) ? 64 : -1;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0xFFDC26B5); // GD32VW553
	WRITE_REG32(cmd_buf + 4, GD32_FMC_PID0);
	WRITE_REG32(cmd_buf + 8, GD32_FMC_PID1);
	return 12;
}

extern int main(void);

__attribute__((section(".init"), used, naked, noreturn))
void Reset_Handler(void)
{
	__asm volatile ("csrci mstatus, 8");
	__asm volatile (
		".option push\n"
		".option norelax\n"
		"la gp, __global_pointer$\n"
		".option pop\n"
	);
	__asm volatile ("la sp, _sp");
	__asm volatile ("csrci 0x320, 5");
	__asm volatile ("tail gd32_start");
}

// Enter ordinary C only after the stack and global pointer are valid.
__attribute__((used, noreturn))
static void gd32_start(void)
{
	GD32_RCU_CTL |= GD32_RCU_IRC16MEN;
	GD32_RCU_CFG0 &= ~GD32_RCU_CFG0_SCS;
	GD32_RCU_CFG0 = 0u;
	// Select the APB clock for USART0 even after a low-speed loader handoff.
	GD32_RCU_CFG1 &= ~(GD32_RCU_RFPLLCALEN | GD32_RCU_RFPLLPU | (3U << 30));
	GD32_RCU_CTL &= ~(GD32_RCU_PLLDIGEN | GD32_RCU_PLLDIGPU | GD32_RCU_RFCKMEN | GD32_RCU_HXTALEN);
	GD32_RCU_PLL = 0u;
	GD32_RCU_PLLDIGCFG0 = 0u;
	GD32_RCU_PLLDIGCFG1 = 0x07800000u;
	GD32_RCU_INT = 0u;

	GD32_RCU_CTL |= GD32_RCU_HXTALPU;
	GD32_RCU_CTL |= GD32_RCU_HXTALEN;
	GD32_RCU_CTL |= GD32_RCU_HXTALREADY;
	GD32_RCU_CFG0 |= 4u << 10; /* APB1 = AHB / 2 */
	GD32_RCU_PLL |= GD32_RCU_PLLSRC_HXTAL;
	GD32_RCU_PLLDIGCFG1 = ((960u << 21) / (GD32_RCU_HXTAL_HZ / 1000000u)) & 0x7FFFFFFFU;
	GD32_RCU_PLLDIGCFG0 |= 3u << 24; /* 480 MHz PLLDIG output */
	GD32_RCU_PLLDIGCFG0 |= 2u << 26; /* PLLDIG / 3 */
	GD32_RCU_CFG1 |= GD32_RCU_RFPLLCALEN | GD32_RCU_BGPU;
	GD32_RCU_CTL |= GD32_RCU_PLLDIGEN | GD32_RCU_PLLDIGPU;
	while((GD32_RCU_CTL & GD32_RCU_PLLDIGSTB) == 0u);
	GD32_RCU_CFG0 &= ~GD32_RCU_CFG0_SCS;
	GD32_RCU_CFG0 |= GD32_RCU_SCS_PLLDIG;
	while((GD32_RCU_CFG0 & GD32_RCU_CFG0_SCSS) != (GD32_RCU_SCS_PLLDIG << 2));

	__asm volatile ("csrw 0x7cc, %0" :: "r" (13u)); /* CCM_IC_INVAL_ALL */

	GD32_RCU_AHB2EN |= GD32_RCU_HAU;
	GD32_RCU_AHB1EN |= GD32_RCU_CRC | GD32_RCU_DMA;

	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];
	memset((void*)__bss_start__, 0, (__bss_end__ - __bss_start__));

	main();
	for(;;) {}
}
