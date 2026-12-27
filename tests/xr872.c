/* Exercise the production v2 register code, with no hardware access. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static volatile uint32_t mmio[0x50100 / 4];
static int update_stuck;
static volatile uint32_t* reg(uint32_t addr)
{
	assert(addr >= 0x40000000U && addr < 0x40050100U && !(addr & 3U));
	volatile uint32_t* p = mmio + ((addr - 0x40000000U) >> 2);
	if(addr == 0x40040CA4U && !update_stuck) *p &= ~4U; /* self-clearing UPDATE */
	return p;
}
#define REG32(addr) (*reg(addr))
#define PLATFORM_XR872 1
#include "../platforms/XR872/xr872_hal.c"

uint8_t cmd_buf[BUF_SIZE];

static void check_route(unsigned sip)
{
	REG32(XR872_BONDING) = sip ? 6U : 4U;
	REG32(XR872_TEST_MAP) = 0x429D0001U;
	REG32(XR872_PB_MODE0) = 0x55555522U;
	REG32(XR872_PB_MODE1) = 0xAB222222U;
	REG32(XR872_PB_PULL) = 0xFFFFFFFFU;
	REG32(XR872_PB_DRIVE) = 0xFFFFFFFFU;
	REG32(XR872_BUS_GATE) = 1U << 16;
	REG32(XR872_BUS_RESET) = 1U << 16;
	xr_spi_setup();
	assert(REG32(XR872_TEST_MAP) == (sip ? 0x429D0000U : 0x429D0001U));
	assert(REG32(XR872_PB_MODE0) == (sip ? 0x77777722U : 0x22225522U));
	assert(REG32(XR872_PB_MODE1) == (sip ? 0xAB333377U : 0xAB222222U));
	assert(REG32(XR872_PB_PULL) == (sip ? 0xF105FFFFU : 0xFFFF105FU));
	assert(REG32(XR872_PB_DRIVE) == (sip ? 0xFAAFFFFFU : 0xFFFFAAFFU));
	assert(REG32(XR872_BUS_GATE) == 0x08010001U);
	assert(REG32(XR872_BUS_RESET) == 0x00010001U);
	assert(REG32(XR872_SPI_CLOCK) == 0x80000003U);
	assert(REG32(0x40005004U) == 0x83U && REG32(0x40005008U) == 0x184U);
	assert(REG32(0x40005018U) == 0x80208008U);
	assert(REG32(0x40005010U) == 0 && REG32(0x40005014U) == UINT32_MAX);
	assert(get_chip_data() == 8 && load_le32(cmd_buf) == 0xDDEDF1A2U);
	assert(load_le32(cmd_buf + 4) == REG32(XR872_BONDING));
}

int main(void)
{
	check_route(0);
	check_route(1);
	REG32(XR872_PLL) = 1U << 31;
	REG32(XR872_DEV_CLK) = 1U;
	REG32(XR872_HOSC) = 2U; /* 24 MHz */
	REG32(XR872_APBS) = 0;
	REG32(UART_LCR) = 3;
	REG32(UART_DATA) = 13;
	uart_init();
	assert(REG32(UART_DATA) == 13 && !REG32(XR872_APBS));
	assert(xr872_dev_hz() == 192000000U);
	assert(!uart_try_set_baud(921600U)); /* not idle */
	assert(REG32(UART_DATA) == 13 && !REG32(XR872_APBS));
	REG32(UART_LSR) = 64;
	assert(!uart_try_set_baud(0U) && !uart_try_set_baud(UINT32_MAX));
	assert(uart_try_set_baud(921600U));
	assert(REG32(XR872_APBS) == 0x0100000CU && REG32(UART_DATA) == 1);
	assert(REG32(UART_LCR) == 3U && !REG32(UART_HALT));
	assert(uart_try_set_baud(460800U) && REG32(UART_DATA) == 2);
	assert(uart_try_set_baud(3000000U) && REG32(UART_DATA) == 1);
	assert(REG32(XR872_APBS) == 0x01000003U);
	assert(uart_try_set_baud(9600U) && REG32(UART_DLH) == 1U);
	REG32(XR872_DEV_CLK) = 0x101U;
	assert(xr872_dev_hz() == 160000000U);
	REG32(XR872_PLL) = 0;
	REG32(XR872_APBS) = 0;
	assert(!uart_try_set_baud(921600U));
	assert(uart_try_set_baud(115200U) && REG32(UART_DATA) == 13);
	update_stuck = 1;
	assert(!uart_try_set_baud(115200U));
	assert(!REG32(UART_HALT) && REG32(UART_LCR) == 3U);
	uint8_t c;
	assert(!uart_getc_timeout(&c, 2));
	REG32(UART_LSR) |= 1;
	REG32(UART_DATA) = 0x1BC;
	assert(uart_getc_timeout(&c, 2) && c == 0xBC);
	uart_putc(0xA5);
	assert(REG32(UART_DATA) == 0xA5);
	puts("XR872 SiP and external SPI, product, UART handoff, clocks and timeouts passed");
}
