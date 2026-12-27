// GD32 register access using the real offsets, with synthetic UART and map data.
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"

static uint32_t regs[0x24000 / 4];
static uint8_t fake_map[64];
uint8_t cmd_buf[BUF_SIZE] __attribute__((aligned(4)));
#undef REG32
#define REG32(a) regs[((a)-0x40000000U) / 4]
#undef RF_EFUSE_BASE
#define RF_EFUSE_BASE fake_map
#include "gd_uart.inc"

static void verify_pin(uint32_t port, unsigned pin, unsigned af)
{
	unsigned bits = 2*pin;
	assert((GD32_GPIO_CTL(port) >> bits & 3) == 2);
	assert((GD32_GPIO_OSPD(port) >> bits & 3) == 2);
	assert(!(GD32_GPIO_PUD(port) >> bits & 3));
	assert(!(GD32_GPIO_OMODE(port) >> pin & 1));
	unsigned mux = pin < 8 ? GD32_GPIO_AFSEL0(port) : GD32_GPIO_AFSEL1(port);
	assert((mux >> (4*(pin%8)) & 15) == af);
}

static void test_map(void)
{
	memset(fake_map, 255, 64);
	memset(cmd_buf, 0x77, 65);
	assert(read_efuse() == 64);
	for(int i=0; i<64; i++) assert(!cmd_buf[i]);
	uint8_t entries[] = {0x05, 31, 42, 0x25, 7, 9, 0x01, 99, 0xf8, 21};
	memcpy(fake_map, entries, sizeof(entries));
	assert(read_efuse() == 64 && cmd_buf[64] == 0x77);
	assert(cmd_buf[0] == 99 && cmd_buf[2] == 42 && cmd_buf[8] == 7);
	assert(cmd_buf[10] == 9 && cmd_buf[63] == 21);
	memset(fake_map, 0, 64);
	fake_map[62] = 0x18;
	fake_map[63] = 0x37;
	assert(read_efuse() == 64 && cmd_buf[7] == 0x37);
	fake_map[62] = 0x1c; // two bytes promised, only one left
	assert(read_efuse() < 0);
	GD32_FMC_PID0 = 0x41494243;
	GD32_FMC_PID1 = 0x31323334;
	assert(get_chip_data() == 12 && load_le32(cmd_buf) == 0xffdc26b5);
	assert(load_le32(cmd_buf+4) == GD32_FMC_PID0 && load_le32(cmd_buf+8) == GD32_FMC_PID1);
}

int main(int argc, char** argv)
{
	if(argc > 1) { test_map(); return 0; }
	assert(uart_clock(GD32_USART0) == 16000000);
	GD32_RCU_CFG0 = 4;
	assert(uart_clock(GD32_UART1) == 40000000);
	GD32_RCU_CFG0 = 8 | (4u << 10);
	GD32_RCU_PLLDIGCFG0 = (3u << 24) | (2u << 26);
	const uint32_t sources[] = {80000000,160000000,32768,16000000};
	for(unsigned s = 0; s < 4; ++s)
	{
		GD32_RCU_CFG1 = s << 30;
		assert(uart_clock(GD32_USART0) == sources[s]);
	}
	GD32_RCU_CFG1 = 0;
	GD32_GPIO_PUD(GD32_GPIOA) = UINT32_MAX;
	GD32_GPIO_OMODE(GD32_GPIOB) = UINT32_MAX;
	uart_init();
	verify_pin(GD32_GPIOA, 6, 10);
	verify_pin(GD32_GPIOA, 7, 8);
	verify_pin(GD32_GPIOA, 4, 0);
	verify_pin(GD32_GPIOA, 5, 0);
	verify_pin(GD32_GPIOA, 8, 2);
	verify_pin(GD32_GPIOB, 15, 8);
	const uint32_t ports[] = {GD32_USART0, GD32_UART1, GD32_UART2};
	for(int p=0; p<3; ++p)
	{
		uint32_t clock = p==2 ? 160000000 : 80000000;
		stub_uart = ports[p];
		assert(GD32_USART_BAUD(stub_uart) == (clock+57600)/115200);
		GD32_USART_STAT(stub_uart) = GD32_USART_STAT_TBE;
		uart_putc(0x7e);
		assert(GD32_USART_TDATA(stub_uart) == 0x7e);
		for(unsigned mode=0; mode<2; mode++)
		{
			uint32_t control = 13U | (mode << 15);
			GD32_USART_CTL0(stub_uart) = control;
			uart_set_baud(1000000);
			assert(GD32_USART_BAUD(stub_uart) == (clock/1000000 << mode));
			uint32_t old = GD32_USART_BAUD(stub_uart);
			assert(!uart_try_set_baud(2));
			assert(!uart_try_set_baud(0) && !uart_try_set_baud(UINT32_MAX));
			assert(!uart_try_set_baud(clock/(mode ? 8 : 16) + 1));
			assert(GD32_USART_CTL0(stub_uart) == control && GD32_USART_BAUD(stub_uart)==old);
			assert(uart_try_set_baud(921600));
			uint32_t div = GD32_USART_BAUD(stub_uart);
			if(mode) { assert(!(div & 8)); div = ((div & ~15u) >> 1) + (div & 7); }
			assert(div == (clock + 460800)/921600);
		}
	}
	test_map();
	puts("GD32 GPIO, clocks, UART bounds and synthetic map reads passed");
}
