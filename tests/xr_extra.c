// Synthetic register model for the three real XR chip HALs.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"

#define BASE 0x40000000U
#define RAW(addr) regs[((addr)-BASE)/4]
#define DATA RAW(0x40040c00U)
#define DLH RAW(0x40040c04U)
#define LCR RAW(0x40040c0cU)
#define LSR RAW(0x40040c14U)
#define HALT_REG RAW(0x40040ca4U)
#define APBS RAW(0x4004045cU)
#define BOND RAW(0x40040214U)
#define MODE0 RAW(0x40050024U)
#define MODE1 RAW(0x40050028U)
#define PULL RAW(0x40050040U)
#define DRIVE RAW(0x40050038U)
#define MAP RAW(0x4000a044U)

_Alignas(4) uint8_t cmd_buf[BUF_SIZE];
static volatile uint32_t regs[0x50100 / 4], measured;
static unsigned no_update, no_latch, no_clock, no_reset;

static void uart_tick(void)
{
	if(!no_update) HALT_REG &= ~4U;
	if(no_latch) LCR &= ~0x80U;
}

static volatile uint32_t* mmio_ptr(uintptr_t addr)
{
	if(addr == 0x7e090 || addr == 0x252008) return &measured;
	if(addr >= (uintptr_t)cmd_buf && addr <= (uintptr_t)cmd_buf + BUF_SIZE - 4)
	{
		assert(!(addr & 3U));
		return (volatile uint32_t*)addr;
	}
	assert(addr >= BASE && addr < BASE + sizeof(regs) && !(addr & 3U));
	if(addr == 0x4004045cU && no_clock) APBS &= ~(1U << 24);
	if(addr == 0x40005004U && !no_reset) RAW(addr) &= ~(1U << 31);
	if(addr >= 0x40040c00U && addr <= 0x40040ca4U) uart_tick();
	return &RAW(addr);
}
#undef REG32
#undef READ_REG32
#undef WRITE_REG32
#define REG32(a) (*mmio_ptr((uintptr_t)(a)))
#define READ_REG32(a) REG32(a)
#define WRITE_REG32(a,v) (REG32(a) = (v))

#if PLATFORM_XR806
#undef UART0
static volatile UART_T* mock_uart(void)
{
	uart_tick();
	return (volatile UART_T*)&DATA;
}
#define UART0 mock_uart()
#include "../platforms/XR806/xr806_hal.c"
#define PRODUCT 0x95c1a37cU
#elif PLATFORM_XR809
#include "../platforms/XR809/xr809_hal.c"
#define PRODUCT 0x057ebeedU
#else
#include "../platforms/XR872/xr872_hal.c"
#define PRODUCT 0xddedf1a2U
#endif

static void route(uint32_t package)
{
	BOND = package;
	MODE0 = 0x55555522U;
	MODE1 = 0xab222222U;
	MAP = 0x429d0003U;
	DRIVE = PULL = UINT32_MAX;
	RAW(0x40040404U) = RAW(0x40040408U) = 1U << 18;
	unsigned sip = package & 2U, first = sip ? 10 : 4;
	unsigned wp = first - 2, drive = 2;
	uint32_t mode0 = sip ? 0x77777722U : 0x22225522U;
	uint32_t mode1 = sip ? 0xab333377U : 0xab222222U;
	uint32_t map = sip ? 0x429d0000U : MAP;
#if PLATFORM_XR809
	map = MAP;
	drive = 1;
	if(sip)
	{
		mode0 = MODE0;
		mode1 = 0xab333322U;
		if(package & 4) wp = 14;
	}
#elif PLATFORM_XR806
	map |= 2U;
#endif
	for(unsigned repeat = 0; repeat < 2; ++repeat)
	{
		xr_spi_setup();
		assert(MODE0 == mode0 && MODE1 == mode1 && MAP == map);
		assert(RAW(0x40040404U) == 0x08040001U);
		assert(RAW(0x40040408U) == 0x00040001U);
		assert((REG32(0x40005004U) & 0x83U) == 0x83U);
		for(unsigned i = 0; i < 16; ++i)
		{
			int active = i >= first && i < first + 4;
			unsigned pull = (i == wp || i == wp+1 || i == first+2) ? 1U : active ? 0U : 3U;
			assert(((PULL >> (2*i)) & 3U) == pull);
			assert(((DRIVE >> (2*i)) & 3U) == (active ? drive : 3U));
		}
		assert(get_chip_data() == 8 && load_le32(cmd_buf) == PRODUCT);
		assert(load_le32(cmd_buf + 4) == package);
	}
}

#if PLATFORM_XR806
static void xr806_rates(void)
{
	static const uint32_t xtal[] = {26000000, 40000000, 24000000, 32000000};
	static const unsigned initial[] = {14, 22, 13, 17};
	static const unsigned rate[] = {115200, 230400, 460800, 576000, 921600,
		1000000, 1200000, 1500000, 2000000, 2500000, 3000000, 6000000};
	// V3 SDK presets plus the encoded M=4 case, which the ROM treats as /8.
	static const struct { uint32_t reg, hz; } dev[] = {
		{0, 240000000}, {0x100, 192000000}, {0x200, 160000000},
		{1, 120000000}, {0x101, 96000000}, {0x201, 80000000},
		{0x102, 64000000}, {3, 60000000}, {4, 48000000}, {9, 24000000},
		{0x400, 120000000}
	};
	for(unsigned i = 0; i < 4; ++i)
	{
		RAW(0x4004000cU) = i;
		RAW(0x40040020U) = 0;
		APBS = 0x4103000fU;
		uart_init();
		assert(APBS == 0x40000000U && DATA == initial[i] && DLH == 0);
		RAW(0x40040020U) = 1U << 31;
		for(unsigned j = 0; j < sizeof(dev)/sizeof(dev[0]); ++j)
		{
			RAW(0x40040034U) = dev[j].reg;
			APBS = 0x4003000fU;
			uart_init();
			assert(APBS == 0x41000000U && DATA == (dev[j].hz + 921600)/1843200 && DLH == 0);
			for(unsigned k = 0; k < sizeof(rate)/sizeof(rate[0]); ++k)
			{
				unsigned prev = APBS, last = DATA;
				int ok = uart_try_set_baud(rate[k]);
				// Prefer the undivided device clock whenever it meets the
				// tolerance. Check the resulting rate by cross-multiplication.
				unsigned hz = dev[j].hz;
				for(unsigned src = 0; src < 2; ++src, hz = xtal[i])
				{
					unsigned scale = 16 * rate[k];
					unsigned div = (hz + scale / 2) / scale;
					unsigned expected = scale * div;
					unsigned delta = expected > hz ? expected - hz : hz - expected;
					if(hz >= scale && delta * 33ULL <= expected)
					{
						assert(ok && DATA == div && !DLH);
						assert(APBS == (src ? 0x40000000U : 0x41000000U));
						break;
					}
					if(src) assert(!ok && APBS == prev && DATA == last && !DLH);
				}
			}
		}
	}
}
#endif

static void serial(void)
{
	measured = 24000000U;
	RAW(0x4004000cU) = 2;
	RAW(0x40040020U) = 0;
	LCR = 3;
	DATA = 0x55;
	DLH = 0x12;
	uint8_t byte = 0xa5;
	uart_init();
	assert(DATA == 0x55 && DLH == 0x12 && LCR == 3);
	assert(!uart_try_set_baud(115200)); // TX busy
	uart_putc(0x42);
	assert(DATA == 0x55 && !uart_getc_timeout(&byte, 2) && byte == 0xa5);
	LSR = 65;
	DATA = 0x137;
	assert(uart_getc_timeout(&byte, 1) && byte == 0x37);
	uart_putc(0x7e);
	assert(DATA == 0x7e);
	assert(!uart_try_set_baud(0) && !uart_try_set_baud(1));
	assert(!uart_try_set_baud(UINT32_MAX) && !uart_try_set_baud(1200000));
	for(unsigned i = 1; i <= 4; i *= 2)
	{
		no_update = 1;
		HALT_REG = 0x10 | i;
		assert(!uart_try_set_baud(115200) && HALT_REG == (0x10U | i));
		assert(DATA == 0x7e && DLH == 0x12 && LCR == 3);
	}
	no_update = 0;
	HALT_REG = 0x10;
	LCR = 0x83;
	assert(!uart_try_set_baud(115200) && LCR == 0x83);
	LCR = 3;
	no_latch = 1;
	assert(!uart_try_set_baud(115200));
	no_latch = 0;
	assert(DATA == 0x7e && DLH == 0x12 && LCR == 3 && HALT_REG == 0x10);
	no_update = 1;
	assert(!uart_try_set_baud(115200));
	assert(HALT_REG == 0x10 && LCR == 3);
	no_update = 0;
	uart_set_baud(115200);
	assert(DATA == 13 && !DLH && LCR == 3 && HALT_REG == 0x10);
	assert(uart_try_set_baud(300) && DATA == (5000U & 255) && DLH == (5000U >> 8));

#if PLATFORM_XR809
	measured = 0;
	static const unsigned hosc[] = {26000000U, 40000000U, 52000000U, 24000000U};
	for(unsigned i = 0; i < 4; ++i)
	{
		PRCM_HOSC = i;
		assert(apb_hz() == hosc[i]);
	}
	for(unsigned i = 0; i < 16; ++i)
	{
		PRCM_SYSCLK = 0x20000U | i;
		CCM_BUS_CFG = 0x221U;
		assert(apb_hz() == 960000000U / (1+i) / 3 / 2);
	}
	PRCM_SYSCLK = 0x10000U;
	assert(!uart_try_set_baud(115200));
	CCM_BUS_CFG = 0x10;
	assert(!uart_try_set_baud(115200));
#else
	// Request a baud that requires switching away from the 24 MHz oscillator.
	RAW(0x40040020U) = 1U << 31;
#if PLATFORM_XR806
	RAW(0x40040034U) = 0x109;  // 960 MHz / 5 / 10 = 19.2 MHz
	const unsigned rate = 1200000;
#else
	RAW(0x40040034U) = 1;
	const unsigned rate = 921600;
#endif
	unsigned old = APBS = 0x40000000U;
	no_clock = 1;
	assert(!uart_try_set_baud(rate) && APBS == old);
	no_clock = 0;
	no_latch = 1;
	assert(!uart_try_set_baud(rate) && APBS == old);
	no_latch = 0;
	no_update = 1;
	assert(!uart_try_set_baud(rate) && APBS == old);
	no_update = 0;
	assert(uart_try_set_baud(rate) && (APBS & 0x41000000U) == 0x41000000U);
	assert(DATA == 1 && !DLH && HALT_REG == 0x10 && LCR == 3);
#if PLATFORM_XR806
	xr806_rates();
#endif
#endif
}

int main(void)
{
	for(unsigned i = 0; i < 8; ++i) route(i);
	serial();
#if PLATFORM_XR806
	no_reset = 1;
	xr_spi_setup();
	assert(RAW(0x40005004U) == 0);
	for(unsigned i = 0; i < 32; ++i) RAW(0x40043d00U + i*4) = 0xa55a5500U + i;
	cmd_buf[128] = 0xfe;
	assert(read_efuse() == 128 && cmd_buf[128] == 0xfe);
	for(unsigned i = 0; i < 32; ++i) assert(load_le32(cmd_buf + i*4) == 0xa55a5500U + i);
#endif
}
