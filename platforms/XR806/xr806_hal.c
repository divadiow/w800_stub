#include "../hal_generic.h"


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
	for(uint32_t polls = 1000000; !(UART0->LINE_STATUS & BIT(6)); )
		if(!--polls) return;
	UART0->RBR_THR_DLL.TX_HOLD = c;
}

// Keep the host's handoff baud until BAUD_CHANGE. APBS changes only on request.
void uart_init(void) {}

static uint32_t baud_divisor(uint32_t hz, uint32_t baud)
{
	if(!baud || baud > hz / 16U) return 0;
	uint32_t div = (hz + baud * 8U) / (baud * 16U);
	if(!div || div > 65535U) return 0;
	uint32_t actual = hz / (div * 16U);
	uint32_t error = actual > baud ? actual - baud : baud - actual;
	return error <= baud / 33U ? div : 0;
}

int uart_try_set_baud(uint32_t baud)
{
	// BROM 0x3316 computes APBS from the current source and both dividers.
	uint32_t dev = READ_REG32(XR_PRCM_DEV_CLK_CTRL);
	uint32_t m = ((dev >> 8) & 7U) + 4U;
	uint32_t n = (dev & 15U) + 1U;
	uint32_t devclk = (READ_REG32(XR_PRCM_SYS_PLL_CTRL) & (1U << 31)) ?
		XR_SYS_PLL_CLOCK / (m * n) : 0;
	uint32_t old = READ_REG32(XR_CCM_APBS_CLKCFG), clock = old;
	uint32_t source = (old >> 24) & 3U;
	uint32_t hz = source == 1 ? devclk : 0;
	if(!source)
	{
		// Oscillator measurement saved by the BROM above this image's stack.
		hz = READ_REG32(0x252008U);
		if(hz != 24000000U && hz != 26000000U && hz != 40000000U && hz != 52000000U)
			hz = 0;
	}
	hz >>= (old >> 16) & 3U;
	uint32_t div = baud_divisor(hz / ((old & 15U) + 1U), baud);
	if(!div)
	{
		div = baud_divisor(devclk, baud);
		if(!div) return 0;
		clock = (old & ~0x0303000fU) | XR_APBS_SRC_DEVCLK;
	}
	for(uint32_t polls = 1000000; !(UART0->LINE_STATUS & BIT(6)); )
		if(!--polls) return 0;
	uint32_t halt = UART0->HALT, line = UART0->LINE_CTRL;
	if((line & XR_UART_DLAB) || (halt & (XR_UART_HALT_TX_EN | XR_UART_CHANGE_BUSY | XR_UART_CHANGE_UPD))) return 0;
	if(clock != old)
	{
		WRITE_REG32(XR_CCM_APBS_CLKCFG, clock);
		if(READ_REG32(XR_CCM_APBS_CLKCFG) != clock)
		{
			WRITE_REG32(XR_CCM_APBS_CLKCFG, old);
			return 0;
		}
	}
	UART0->HALT = halt | XR_UART_HALT_TX_EN | XR_UART_CHANGE_BUSY;
	UART0->LINE_CTRL = line | XR_UART_DLAB;
	if(!(UART0->LINE_CTRL & XR_UART_DLAB))
	{
		UART0->HALT = halt;
		WRITE_REG32(XR_CCM_APBS_CLKCFG, old);
		return 0;
	}
	UART0->RBR_THR_DLL.DIV_LOW = div & 0xffU;
	UART0->DLH_IER.DIV_HIGH = div >> 8;
	UART0->LINE_CTRL = line;
	UART0->HALT |= XR_UART_CHANGE_UPD;
	uint32_t polls = 1000000;
	while((UART0->HALT & XR_UART_CHANGE_UPD) && --polls) {}
	UART0->HALT = halt;
	if(!polls) WRITE_REG32(XR_CCM_APBS_CLKCFG, old);
	return polls != 0;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

static void xr806_pad_func(uint32_t pin, uint32_t func)
{
	uint32_t reg = ((pin + 0x40050000) & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 1) & 0xC);
	uint32_t sh = (pin << 2) & 0x1C;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(0xFU << sh)) | ((func & 0xF) << sh));
}

static void xr806_pad_drive(uint32_t pin, uint32_t level)
{
	uint32_t reg = (pin & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 2) & 4) + 0x40050014;
	uint32_t sh = (pin << 1) & 0x1E;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(3U << sh)) | ((level & 3) << sh));
}

static void xr806_pad_pull(uint32_t pin, uint32_t sel)
{
	uint32_t reg = (pin & 0xFFFFFFE0) + ((pin >> 5) * 4) + ((pin >> 2) & 4) + 0x4005001C;
	uint32_t sh = (pin << 1) & 0x1E;
	uint32_t v = READ_REG32(reg);
	WRITE_REG32(reg, (v & ~(3U << sh)) | ((sel & 3) << sh));
}

void xr_spi_setup(void)
{
	// v3 BROM 0x32BC and 0x287A. The UART jump can leave SiP test routing on.
	bool sip = (READ_REG32(0x40040214) & 2U) != 0;
	uint32_t first = sip ? 42 : 36;
	const uint32_t gate = 0x40040404, reset = 0x40040408;
	WRITE_REG32(gate, READ_REG32(gate) | (1U << 27));
	if(sip)
	{
		// Keep the independent PSRAM test-map bit.
		WRITE_REG32(0x4000A044, 0x429D0000U | (READ_REG32(0x4000A044) & 2U));
		for(unsigned i = 34; i <= 45; i++) xr806_pad_func(i, 7);
	}
	else
	{
		for(unsigned i = first; i < first + 4; i++) xr806_pad_func(i, 7);
	}
	xr806_pad_pull(first - 2, 1);
	xr806_pad_pull(first - 1, 1);
	xr806_pad_pull(first + 2, 1);

	// Only reset SPI0. This stub uses polling, with no DMA channels.
	WRITE_REG32(0x40040420, 0);
	WRITE_REG32(reset, READ_REG32(reset) & ~1U);
	WRITE_REG32(gate, READ_REG32(gate) | 1U);
	WRITE_REG32(reset, READ_REG32(reset) | 1U);
	WRITE_REG32(0x40040420, 0x80000000U);
	WRITE_REG32(XR_SPI0_BASE + 0x24, 0);
	WRITE_REG32(XR_SPI0_BASE + XR_SPI_CTRL, 0x80000083U);
	for(uint32_t polls = 1000000; READ_REG32(XR_SPI0_BASE + XR_SPI_CTRL) & (1U << 31); )
		if(!--polls) { WRITE_REG32(XR_SPI0_BASE + XR_SPI_CTRL, 0); return; }
	WRITE_REG32(XR_SPI0_BASE + XR_SPI_TCTRL, 0x184U | XR_TCTRL_SS_OWNER);
	WRITE_REG32(XR_SPI0_BASE + XR_SPI_FCTL, 0x80208008U);
	WRITE_REG32(XR_SPI0_BASE + 0x10, 0);
	WRITE_REG32(XR_SPI0_BASE + XR_SPI_STA, UINT32_MAX);
	for(unsigned i = first; i < first + 4; i++)
	{
		xr806_pad_drive(i, 2);
		xr806_pad_pull(i, i == first + 2);
		xr806_pad_func(i, sip ? 3 : 2);
	}
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0x95C1A37C); // XR806
	WRITE_REG32(cmd_buf + 4, READ_REG32(0x40040214)); // SIP or not (XR806A or B)
	return 8;
}

int read_efuse(void)
{
	for(uint32_t i = 0; i < 32; i++) WRITE_REG32(cmd_buf + i * 4, READ_REG32(XR_EFUSE_BASE + 0x100 + i * 4));
	return 128;
}
