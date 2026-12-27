#include "../hal_generic.h"

/* XR872 (Skylark v2). The BROM enters with PB0/1 on UART0 and the baud
 * already negotiated. There is no SDK callback table in this RAM image. */
#define XR872_HOSC       0x4004000CU
#define XR872_PLL        0x40040020U
#define XR872_DEV_CLK    0x40040034U
#define XR872_BONDING    0x40040214U
#define XR872_BUS_GATE   0x40040404U
#define XR872_BUS_RESET  0x40040408U
#define XR872_SPI_CLOCK  0x40040420U
#define XR872_APBS       0x4004045CU
#define XR872_UART0      0x40040C00U
#define XR872_TEST_MAP   0x4000A044U
#define XR872_PB_MODE0   0x40050024U
#define XR872_PB_MODE1   0x40050028U
#define XR872_PB_DRIVE   0x40050038U
#define XR872_PB_PULL    0x40050040U

#define UART_DATA        (XR872_UART0 + 0x00U)
#define UART_DLH         (XR872_UART0 + 0x04U)
#define UART_LCR         (XR872_UART0 + 0x0CU)
#define UART_LSR         (XR872_UART0 + 0x14U)
#define UART_HALT        (XR872_UART0 + 0xA4U)
#define UART_DLAB        (1U << 7)
#define UART_TX_EMPTY    (1U << 6)
#define UART_HALT_TX     (1U << 0)
#define UART_BUSY_CHANGE (1U << 1)
#define UART_UPDATE      (1U << 2)
#define UART_WAIT        1000000U

void uart_init(void)
{
	/* Preserve the BROM UART, including any bytes queued after the jump. */
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(REG32(UART_LSR) & 1U)
		{
			*out = (uint8_t)REG32(UART_DATA);
			return 1;
		}
	}
	return 0;
}

void uart_putc(uint8_t b)
{
	uint32_t loops = UART_WAIT;
	while(!(REG32(UART_LSR) & UART_TX_EMPTY))
		if(!--loops) return;
	REG32(UART_DATA) = b;
}

static uint32_t xr872_dev_hz(void)
{
	/* v2 uses a 1920 MHz PLL with M = 5..9 and N = 1..16. */
	uint32_t dev = REG32(XR872_DEV_CLK);
	uint32_t m = 5U + ((dev >> 8) & 7U);
	if(m > 9U || !(REG32(XR872_PLL) & (1U << 31))) return 0;
	return 1920000000U / (m * (1U + (dev & 15U)));
}

static uint32_t uart_divisor(uint32_t hz, uint32_t baud)
{
	if(!baud || baud > hz / 16U) return 0;
	uint32_t scale = baud * 16U;
	uint32_t div = (hz + scale / 2U) / scale;
	if(div > 0xFFFFU) return 0;
	uint32_t expected = div * scale;
	uint32_t error = expected > hz ? expected - hz : hz - expected;
	return error <= expected / 50U ? div : 0; /* within 2% */
}

static uint32_t uart_plan(uint32_t baud, uint32_t* apbs)
{
	static const uint32_t hosc[] = {26000000, 40000000, 24000000, 52000000};
	uint32_t dev = xr872_dev_hz();
	uint32_t src = (*apbs >> 24) & 3U;
	uint32_t hz = src == 0 ? hosc[REG32(XR872_HOSC) & 3U] : src == 1 ? dev : 0;
	hz >>= (*apbs >> 16) & 3U;
	hz /= (*apbs & 15U) + 1U;
	uint32_t div = uart_divisor(hz, baud);
	if(div) return div;

	/* When the existing clock cannot approximate this baud, try the APBS
	 * factors used by the v2 BROM. For example DEVCLK/13 gives 921600
	 * within 0.2% at the standard 192 MHz device clock. */
	static const uint8_t factors[] = {4, 6, 8, 13};
	for(unsigned i = 0; i < sizeof(factors); ++i)
	{
		hz = dev / factors[i];
		if(hz > 48000000U) continue;
		div = uart_divisor(hz, baud);
		if(div)
		{
			*apbs = (*apbs & ~0x0303000FU) | (1U << 24) | (factors[i] - 1U);
			return div;
		}
	}
	return 0;
}

int uart_try_set_baud(uint32_t baud)
{
	uint32_t old_clock = REG32(XR872_APBS), clock = old_clock;
	uint32_t div = uart_plan(baud, &clock);
	if(!div) return 0;

	uint32_t loops = UART_WAIT;
	while(!(REG32(UART_LSR) & UART_TX_EMPTY))
		if(!--loops) return 0;
	uint32_t halt = REG32(UART_HALT), lcr = REG32(UART_LCR);
	if((lcr & UART_DLAB) || (halt & (UART_UPDATE | UART_BUSY_CHANGE | UART_HALT_TX))) return 0;
	if(clock != old_clock)
	{
		REG32(XR872_APBS) = clock;
		if(REG32(XR872_APBS) != clock)
		{
			REG32(XR872_APBS) = old_clock;
			return 0;
		}
	}
	REG32(UART_HALT) = halt | UART_HALT_TX | UART_BUSY_CHANGE;
	REG32(UART_LCR) = lcr | UART_DLAB;
	if(!(REG32(UART_LCR) & UART_DLAB))
	{
		REG32(UART_HALT) = halt;
		REG32(XR872_APBS) = old_clock;
		return 0;
	}
	REG32(UART_DATA) = div & 255U;
	REG32(UART_DLH) = div >> 8;
	REG32(UART_LCR) = lcr;
	REG32(UART_HALT) = halt | UART_HALT_TX | UART_BUSY_CHANGE | UART_UPDATE;
	loops = UART_WAIT;
	while((REG32(UART_HALT) & UART_UPDATE) && --loops) { }
	REG32(UART_HALT) = halt;
	if(!loops) REG32(XR872_APBS) = old_clock;
	return loops != 0;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

static void set_bits(uint32_t addr, uint32_t mask, uint32_t value)
{
	REG32(addr) = (REG32(addr) & ~mask) | value;
}

void xr_spi_setup(void)
{
	bool sip = (REG32(XR872_BONDING) & 2U) != 0;
	REG32(XR872_BUS_GATE) |= 1U << 27; /* GPIO clock, no reset bit */
	if(sip)
	{
		/* BROM command dispatch enables SiP test mapping while idle.
		 * Its RAM jump leaves it enabled. Follow its flash handler's
		 * keyed disable and disconnect both routes, preserving UART0. */
		REG32(XR872_TEST_MAP) = 0x429D0000U;
		set_bits(XR872_PB_MODE0, 0xFFFFFF00U, 0x77777700U);
		set_bits(XR872_PB_MODE1, 0x00FFFFFFU, 0x00777777U);
	}

	/* SPI0 alone. The polled driver doesn't need to reset the DMA block.
	 * Reset via CCM, then use HOSC/4 to keep SCLK at 6..13 MHz. */
	REG32(XR872_BUS_RESET) &= ~1U;
	REG32(XR872_BUS_GATE) |= 1U;
	REG32(XR872_BUS_RESET) |= 1U;
	REG32(XR872_SPI_CLOCK) = 0x80000003U;
	REG32(XR_SPI0_BASE + 0x24U) = 0; /* CCTR, no further division */
	REG32(XR_SPI0_BASE + XR_SPI_CTRL) = 0x83U; /* pause on full FIFO, master, enable */
	REG32(XR_SPI0_BASE + XR_SPI_TCTRL) = XR_TCTRL_DHB | XR_TCTRL_SS_LEVEL | 4U;
	REG32(XR_SPI0_BASE + XR_SPI_FCTL) = XR_FCTL_TF_RST | XR_FCTL_RF_RST | 0x00200008U;
	REG32(XR_SPI0_BASE + 0x10U) = 0; /* interrupt enable */
	REG32(XR_SPI0_BASE + XR_SPI_STA) = UINT32_MAX;

	/* Both pin groups use SPI0 CS0. Pull WP#, HOLD# and CS# high
	 * before switching the pads to SPI. Each drive/pull field is two bits. */
	if(sip)
	{
		set_bits(XR872_PB_PULL, 0x0FFF0000U, 0x01050000U);
		set_bits(XR872_PB_DRIVE, 0x0FF00000U, 0x0AA00000U);
		set_bits(XR872_PB_MODE1, 0x00FFFF00U, 0x00333300U); /* PB10..13 */
	}
	else
	{
		set_bits(XR872_PB_PULL, 0x0000FFF0U, 0x00001050U);
		set_bits(XR872_PB_DRIVE, 0x0000FF00U, 0x0000AA00U);
		set_bits(XR872_PB_MODE0, 0xFFFF0000U, 0x22220000U); /* PB4..7 */
	}
}

uint8_t get_chip_data(void)
{
	uint32_t info[] = {0xDDEDF1A2U, REG32(XR872_BONDING)}; /* CRC32("XR872"), bonding */
	memcpy(cmd_buf, info, sizeof(info));
	return sizeof(info);
}
