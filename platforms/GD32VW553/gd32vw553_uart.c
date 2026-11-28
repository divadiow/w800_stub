/* Clock and UART setup adapted from the GD32VW55x SDK. See LICENSE.GigaDevice. */
#include "../hal_generic.h"

uint32_t stub_uart = GD32_USART0;

/* Match the active vendor ASIC configuration: 40 MHz HXTAL, 480 MHz PLLDIG,
 * divided by three for a 160 MHz system clock. APB1 is divided by two.
 */
void SystemInit(void)
{
	GD32_RCU_CTL |= GD32_RCU_IRC16MEN;
	GD32_RCU_CFG0 &= ~GD32_RCU_CFG0_SCS;
	GD32_RCU_CFG0 = 0u;
	GD32_RCU_CFG1 &= ~(GD32_RCU_RFPLLCALEN | GD32_RCU_RFPLLPU);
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
	while((GD32_RCU_CTL & GD32_RCU_PLLDIGSTB) == 0u)
		;
	GD32_RCU_CFG0 &= ~GD32_RCU_CFG0_SCS;
	GD32_RCU_CFG0 |= GD32_RCU_SCS_PLLDIG;
	while((GD32_RCU_CFG0 & GD32_RCU_CFG0_SCSS) != (GD32_RCU_SCS_PLLDIG << 2))
		;

	/* Vendor selects system clock for mtime and invalidates instruction cache. */
	GD32_MTIME_CONTROL |= GD32_MTIME_USE_SYSCLK;
	__asm__ volatile ("csrw 0x7cc, %0" :: "r" (13u)); /* CCM_IC_INVAL_ALL */
}

static void gpio_uart_pin(uint32_t port, unsigned pin, unsigned af)
{
	volatile uint32_t *afsel = pin < 8u ? &GD32_GPIO_AFSEL0(port) : &GD32_GPIO_AFSEL1(port);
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
	static const uint8_t ahb_shift[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 7, 8, 9};
	static const uint8_t apb_shift[] = {0, 0, 0, 0, 1, 2, 3, 4};
	static const uint32_t pll_hz[] = {192000000u, 240000000u, 320000000u, 480000000u};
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

static void usart_baudrate_set(uint32_t uart, uint32_t baud)
{
	uint32_t clock = uart_clock(uart);
	uint32_t div;

	if(GD32_USART_CTL0(uart) & GD32_USART_CTL0_OVSMOD)
	{
		div = (2u * clock + baud / 2u) / baud;
		div = (div & 0xfff0u) | ((div >> 1) & 7u);
	}
	else
		div = (clock + baud / 2u) / baud;

	GD32_USART_BAUD(uart) = div & GD32_USART_BAUD_MASK;
}

void uart_putc(uint8_t b)
{
	GD32_USART_TDATA(stub_uart) = b;
	while((GD32_USART_STAT(stub_uart) & GD32_USART_STAT_TBE) == 0u)
		;
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(GD32_USART_STAT(stub_uart) & GD32_USART_STAT_ORERR)
			GD32_USART_INTC(stub_uart) = GD32_USART_INTC_OREC;
		if(GD32_USART_STAT(stub_uart) & GD32_USART_STAT_RBNE)
		{
			*out = (uint8_t)GD32_USART_RDATA(stub_uart);
			return 1;
		}
	}
	return 0;
}

void uart_set_baud(uint32_t baud)
{
	GD32_USART_CTL0(stub_uart) &= ~GD32_USART_CTL0_UEN;
	usart_baudrate_set(stub_uart, baud);
	GD32_USART_CTL0(stub_uart) |= GD32_USART_CTL0_UEN;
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
	usart_baudrate_set(uart, 115200u);
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_REN;
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_TEN;
	GD32_USART_RFCS(uart) |= GD32_USART_RFCS_RFEN;
	GD32_USART_CTL0(uart) |= GD32_USART_CTL0_UEN;
}

void uart_init(void)
{
	uint8_t ch;
	uart_init_gd(GD32_USART0);
	uart_init_gd(GD32_UART1);
	uart_init_gd(GD32_UART2);
	for(;;)
	{
		stub_uart = GD32_USART0;
		if(uart_getc_timeout(&ch, 1000u) == 0)
			break;
		stub_uart = GD32_UART1;
		if(uart_getc_timeout(&ch, 1000u) == 0)
			break;
		stub_uart = GD32_UART2;
		if(uart_getc_timeout(&ch, 1000u) == 0)
			break;
	}
}
