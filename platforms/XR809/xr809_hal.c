#include "../hal_generic.h"

#define PRCM_HOSC        REG32(0x4004000CU)
#define PRCM_SYSCLK      REG32(0x40040024U)
#define PRCM_PACKAGE     REG32(0x40040214U)
#define CCM_BUS_CFG      REG32(0x40040400U)
#define CCM_BUS_GATE     REG32(0x40040404U)
#define CCM_BUS_RESET    REG32(0x40040408U)
#define CCM_SPI0_CLK     REG32(0x40040420U)
#define CCM_SPI0         (1U << 0)
#define CCM_GPIO         (1U << 27)
#define PB_CFG(n)        REG32(0x40050024U + (n) * 4U)
#define PB_DRIVE         REG32(0x40050038U)
#define PB_PULL          REG32(0x40050040U)

#define UART_DATA        REG32(0x40040C00U)
#define UART_DLH         REG32(0x40040C04U)
#define UART_LCR         REG32(0x40040C0CU)
#define UART_LSR         REG32(0x40040C14U)
#define UART_HALT        REG32(0x40040CA4U)
#define UART_DLAB        (1U << 7)
#define UART_DRAINED     (1U << 6)
#define UART_UPDATE      (1U << 2)
#define UART_CHANGE_BUSY (1U << 1)
#define UART_TX_HALT     (1U << 0)
#define UART_TIMEOUT     1000000U

/* v1 SetPC drains UART0 before branching. Keep its live divisor, clock
 * and pinmux until the host asks the custom stub for a baud change. */
void uart_init(void)
{
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(UART_LSR & 1U)
		{
			*out = (uint8_t)UART_DATA;
			return 1;
		}
	}
	return 0;
}

static bool uart_drained(void)
{
	for(uint32_t i = 0; i < UART_TIMEOUT; ++i)
		if(UART_LSR & UART_DRAINED) return true;
	return false;
}

void uart_putc(uint8_t b)
{
	if(uart_drained()) UART_DATA = b;
}

static uint32_t apb_hz(void)
{
	/* BROM 0x1e90 records the detected oscillator in high SRAM.
	 * Its table at 0x4344 swaps the SDK's 24 and 52 MHz indices. */
	uint32_t hz = REG32(0x7E090U);
	if(hz != 24000000U && hz != 26000000U && hz != 40000000U &&
	   hz != 52000000U && hz != 60000000U)
	{
		static const uint32_t v1_hosc[] = {26000000U, 40000000U, 52000000U, 24000000U};
		hz = v1_hosc[PRCM_HOSC & 3U];
	}
	uint32_t bus = CCM_BUS_CFG;
	switch((bus >> 4) & 3U)
	{
		case 0: break;
		case 2:
		{
			uint32_t cpu = PRCM_SYSCLK;
			uint32_t source = (cpu >> 16) & 3U;
			if(source == 2U) hz = 960000000U / (1U + (cpu & 15U));
			else if(source != 0U) return 0;
			hz /= 1U + ((bus >> 8) & 3U);
			break;
		}
		default: return 0;
	}
	return hz >> (bus & 3U);
}

int uart_try_set_baud(uint32_t baud)
{
	uint32_t clk = apb_hz();
	if(!baud || baud > clk / 16U) return 0;
	uint32_t unit = baud * 16U;
	uint32_t div = (clk + unit / 2U) / unit;
	if(!div || div > 65535U) return 0;
	/* Reject an unachievable rate while the existing link is usable. */
	uint32_t actual = clk / (16U * div);
	uint32_t error = actual > baud ? actual - baud : baud - actual;
	if(error > baud / 33U || !uart_drained()) return 0;

	uint32_t halt = UART_HALT, line = UART_LCR;
	if((line & UART_DLAB) || (halt & (UART_TX_HALT | UART_CHANGE_BUSY | UART_UPDATE))) return 0;
	UART_HALT = halt | UART_TX_HALT | UART_CHANGE_BUSY;
	UART_LCR = line | UART_DLAB;
	// Without DLAB the divisor addresses alias transmit data and interrupt enable.
	if(!(UART_LCR & UART_DLAB))
	{
		UART_HALT = halt;
		return 0;
	}
	UART_DATA = div & 255U;
	UART_DLH = div >> 8;
	UART_LCR = line;
	UART_HALT |= UART_UPDATE;
	for(uint32_t i = 0; i < UART_TIMEOUT; ++i)
	{
		if(!(UART_HALT & UART_UPDATE))
		{
			UART_HALT = halt;
			return 1;
		}
	}
	UART_HALT = halt;
	return 0;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

static void flash_pins(void)
{
	/* BROM 0x2770 and factory loader 0x10bca use SPI0 on PB10..13
	 * function 3 for SiP. Function 2 there belongs to FLASHC. */
	uint32_t package = PRCM_PACKAGE;
	bool sip = (package & 2U) != 0;
	unsigned first = sip ? 10U : 4U;
	unsigned wp = sip ? ((package & 4U) ? 14U : 8U) : 2U;
	unsigned drive_shift = first * 2U;
	unsigned mux_shift = (first & 7U) * 4U;
	unsigned cfg = first >> 3;
	uint32_t func = sip ? 0x3333U : 0x2222U;
	/* Level 1 drive and pull-ups on CS, WP and HOLD only. */
	PB_DRIVE = (PB_DRIVE & ~(0xFFU << drive_shift)) | (0x55U << drive_shift);
	uint32_t mask = (0xFFU << drive_shift) | (0xFU << (wp * 2U));
	PB_PULL = (PB_PULL & ~mask) | (0x10U << drive_shift) | (5U << (wp * 2U));
	PB_CFG(cfg) = (PB_CFG(cfg) & ~(0xFFFFU << mux_shift)) | (func << mux_shift);
}

void xr_spi_setup(void)
{
	/* v1 BROM 0x2656. Only SPI0 and GPIO need their clocks enabled.
	 * No APBS register and no XR806 FLASHC reset sequence on this chip. */
	CCM_BUS_GATE |= CCM_GPIO | CCM_SPI0;
	CCM_BUS_RESET &= ~CCM_SPI0;
	CCM_BUS_RESET |= CCM_SPI0;
	CCM_SPI0_CLK = 1U << 31;                      /* HOSC, N = M = 1 */
	REG32(XR_SPI0_BASE + 0x24U) = 0;              /* no extra divider */
	REG32(XR_SPI0_BASE + XR_SPI_CTRL) = 0x80000083U; /* reset, pause, master, enable */
	REG32(XR_SPI0_BASE + XR_SPI_TCTRL) = XR_TCTRL_DHB | XR_TCTRL_SS_LEVEL | 4U;
	REG32(XR_SPI0_BASE + XR_SPI_FCTL) = XR_FCTL_TF_RST | XR_FCTL_RF_RST | 0x00200020U;
	REG32(XR_SPI0_BASE + 0x10U) = 0;
	REG32(XR_SPI0_BASE + XR_SPI_STA) = UINT32_MAX;
	flash_pins();
	/* The shared driver checks both self-clearing reset bits before use. */
}

uint8_t get_chip_data(void)
{
	uint32_t product[2] = { 0x057EBEEDU, PRCM_PACKAGE }; /* CRC32("XR809"), package bits */
	memcpy(cmd_buf, product, sizeof(product));
	return sizeof(product);
}

#ifdef PLATFORM_SUPPORTS_SHA256
/* Restrict the inferred ABI to the captured v1 code and constants.
 * UART and flash operations remain available on an unknown revision. */
static bool verified_rom;

void sha256_init(struct sha256_state* state)
{
	if(!verified_rom)
	{
		uint32_t crc = UINT32_MAX;
		for(uint32_t a = 0x100U; a < 0x4000U; ++a)
			crc = crc32_update_wire(crc, REG8(a));
		if((~crc) != 0x457EA349U) return;
		verified_rom = true;
	}
	typedef void (*init_t)(struct sha256_state*, const uint32_t*);
	((init_t)0x0897U)(state, NULL);
}

int sha256_process(struct sha256_state* state, const uint8_t* data, uint32_t len)
{
	if(!verified_rom) return -1;
	typedef void (*update_t)(struct sha256_state*, const uint8_t*, uint32_t);
	((update_t)0x08D1U)(state, data, len);
	return 0;
}

int sha256_done(struct sha256_state* state, uint8_t* out)
{
	if(!verified_rom) return -1;
	typedef void (*finish_t)(struct sha256_state*, uint8_t*);
	((finish_t)0x093DU)(state, out);
	return 0;
}
#endif
