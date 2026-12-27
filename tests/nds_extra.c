// Exercise production startup, UART and CRC wrappers using synthetic registers.
#include <assert.h>
#include <stdio.h>
#include "platforms/hal_generic.h"

#if PLATFORM_ECR6600
#define UART0_BASE SOC_UART0_BASE
#define UCLK 80000000U
#define PRODUCT 0x4c7959c9U
#else
#define UCLK 40000000U
#define PRODUCT 0x396440b3U
#endif

uint8_t cmd_buf[BUF_SIZE];
uint32_t flash_id;
static E_SPI_MODE spi_mode;
static unsigned polls, tx_polls, writes, transmitted;
static uint32_t lcr, osc, dll, dlm, spi40, spi50;
#if PLATFORM_ECR6600
static uint32_t smu[16];
#endif

static uint32_t read_reg(uintptr_t addr)
{
	if(addr == SOC_SPI0_BASE + 0x40) return spi40;
	if(addr == SOC_SPI0_BASE + 0x50) return spi50;
	if(addr == UART0_BASE + 0x34) return ++tx_polls == 3 ? 0x40 : 0;
	if(addr == UART0_BASE + 0x2c) return lcr;
#if PLATFORM_ECR6600
	if(addr >= SOC_PD_SMU_BASE && addr < SOC_PD_SMU_BASE + sizeof(smu))
		return smu[(addr - SOC_PD_SMU_BASE)/4];
#endif
	assert(0);
	return 0;
}

static void write_reg(uintptr_t addr, uint32_t data)
{
	if(addr == (uintptr_t)cmd_buf) { memcpy(cmd_buf, &data, 4); return; }
	if(addr == SOC_SPI0_BASE + 0x40) { spi40 = data; return; }
	if(addr == SOC_SPI0_BASE + 0x50) { spi50 = data; return; }
#if PLATFORM_ECR6600
	if(addr >= SOC_PD_SMU_BASE && addr < SOC_PD_SMU_BASE + sizeof(smu))
	{
		smu[(addr - SOC_PD_SMU_BASE)/4] = data;
		return;
	}
#endif
	writes++;
	switch(addr - UART0_BASE)
	{
		case 0x14: osc = data; break;
		case 0x20:
			if(lcr & 0x80) dll = data;
			else transmitted = data;
			break;
		case 0x24: assert(lcr & 0x80); dlm = data; break;
		case 0x2c: lcr = data; break;
		default: assert(0);
	}
}

#undef REG32
#undef WRITE_REG32
#undef READ_REG32
#undef OR_REG32
#define REG32(a) read_reg((uintptr_t)(a))
#define READ_REG32(a) REG32(a)
#define WRITE_REG32(a,v) write_reg((uintptr_t)(a), (v))
#define OR_REG32(a,v) WRITE_REG32(a, REG32(a) | (v))

int uart_data_tstc(unsigned base)
{
	assert(base == UART0_BASE);
	return ++polls >= 7;
}
#if PLATFORM_ECR6600
int uart_getc(unsigned base, unsigned char* out, unsigned timeout)
{
	assert(base == UART0_BASE && timeout == 1);
	*out = 0x9e;
	return 1;
}
void udelay(unsigned us) { assert(us == 4000); }
#else
unsigned char uart_data_getc(unsigned base)
{
	assert(base == UART0_BASE);
	return 0x9e;
}
void spiFlash_init(unsigned timing, unsigned cmd) { assert(timing == 255 && cmd == 5); }
#define delay_loops(n) assert((n) == 400000)
#endif
static uint32_t id, commands, configured, config_ok;
static int spi_cmd_none(uint8_t cmd)
{
	assert(cmd == (commands ? 0x99 : 0x66));
	commands++;
	return 0;
}
static uint32_t spi_read_cmd(uint8_t cmd, uint32_t len)
{
	assert(commands == 2 && cmd == 0x9f && len == 3);
	return id;
}
static int flash_configure(int writing)
{
	assert(!writing && flash_id == (id & 0xffffff));
	configured++;
	return config_ok;
}

// Stub response checks address, length, seed and result forwarding only.
static uint32_t expected_length;
#if PLATFORM_ECR6600
uint32_t crc32(uint32_t seed, const void* addr, unsigned len)
#else
uint32_t crc32(uint32_t seed, const void* addr, size_t len)
#endif
{
	assert(!seed && addr == cmd_buf + 3 && len == expected_length);
	return 0xd6a102fa;
}

#include "nds_extra.inc"

static void check_rate(uint32_t baud)
{
	writes = 0;
	assert(uart_try_set_baud(baud));
	assert(writes == 5 && lcr == 0x1b && osc && osc <= 32 && dll <= 255 && dlm <= 255);
	unsigned div = dll | (dlm << 8);
	assert(div);
	unsigned actual = UCLK / (osc * div);
	unsigned error = actual > baud ? actual - baud : baud - actual;
	assert((uint64_t)error * 100 < (uint64_t)baud * 5);
}

int main(void)
{
	lcr = 0x1b;
	uart_set_baud(115200);
	assert(lcr == 0x1b && osc && dll);
#if PLATFORM_ECR6600
	assert(osc == 8 && dll == 87 && !dlm);
#endif
	const uint32_t floor = (UCLK + 32*65535 - 1) / (32*65535);
	const uint32_t rates[] = {floor,300,1200,9600,57600,115200,230400,460800,921600,
		1000000,1500000,2000000,2500000,3000000,UCLK/2,UCLK};
	for(unsigned i = 0; i < sizeof(rates)/sizeof(*rates); i++) check_rate(rates[i]);
	const uint32_t invalid[] = {0,1,2,floor - 1,UCLK*3/4,UCLK+1,UINT32_MAX};
	writes = 0;
	for(unsigned i = 0; i < sizeof(invalid)/sizeof(*invalid); i++)
		assert(!uart_try_set_baud(invalid[i]) && !writes);

	uint8_t rx = 5;
	assert(!uart_getc_timeout(&rx, 0) && !uart_getc_timeout(&rx, 5) && rx == 5);
	assert(uart_getc_timeout(&rx, 2) && rx == 0x9e && polls == 7);
	uart_putc(0xda);
	assert(transmitted == 0xda && tx_polls == 3);
	assert(get_chip_data() == 4 && load_le32(cmd_buf) == PRODUCT);
	for(expected_length = 0; expected_length < BUF_SIZE - 3; expected_length += 257)
	{
		uint32_t result;
		assert(crc32_memory((uintptr_t)(cmd_buf+3), expected_length, &result) && result == 0xd6a102fa);
	}

	const uint32_t ids[] = {0x9a1640ef,0x164000,0x1640ff,0xfffffe,UINT32_MAX,0x3640ef};
	for(unsigned i = 0; i < sizeof(ids)/sizeof(*ids); i++)
		for(config_ok = 0; config_ok < 2; config_ok++)
		{
			id = ids[i];
			spi40 = 0x12345678;
			spi50 = 0x87654320;
			configured = commands = 0;
			flash_init();
			unsigned valid = i == 0 || i == 5;
			assert(configured == valid && spi40 == 0x123456ff && spi50 == 5);
			assert(flash_id == (valid && config_ok ? (id & 0xffffff) : 0));
			assert(spi_mode == (valid && config_ok ? SPI_MODE_QUAD : SPI_MODE_STANDARD));
#if PLATFORM_ECR6600
			assert(REG32(SOC_PD_PIN_MUX0) == 0x20000000 && REG32(SOC_PD_PIN_MUX1) == 0x22222);
			assert(REG32(SOC_PD_CLK_EN_BASE0) == (SPI0_APB_CLK_BIT | FLASH_AHB_CLK_BIT));
#endif
		}
}
