// Simulate peripheral states without touching mapped hardware.
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
static uint8_t cmd_buf[1024], efuse[512];
static int fail;
static uint32_t registers[128];
#define REG32(a) registers[((a) & 0x1ff)/4]
#include "../platforms/LN8825/ln8825_hal.h"
#include "baud.inc"

static int OTP_Read8(uint32_t addr, uint8_t* value)
{
	if(addr == fail) return -1;
	assert(addr < sizeof(efuse));
	*value = efuse[addr];
	return 0;
}
#include "map.inc"

static uint32_t efuse_read(uint32_t ctrl, uint16_t addr, uint8_t* data, uint8_t voltage)
{
	*data = addr;
	return addr != fail;
}
static struct { __typeof__(&efuse_read) hal_efuse_read, hal_sec_efuse_read; }
	hal_efuse_stubs = {efuse_read, efuse_read};
#define EFUSE_CTRL_SETTING 0
#define LDO_OUT_DEFAULT_VOLT 0
#include "rtl.inc"

static uint8_t sr, latch, erased;
static uint32_t cache;
#define CACHE_OP_BASE (&cache)
#define CACHE_INVALIDATE_ALL 3
static void sfc_cmd(uint8_t* cmd, uint8_t len, uint8_t* rx, uint8_t rx_len)
{
	switch(cmd[0])
	{
		case 0x06: latch = 1; break;
		case 0x04: latch = 0; break;
		case 0x05: *rx = sr; break;
		case 0x01: assert(latch); sr = cmd[1]; latch = 0; break;
		case 0xc7: assert(latch && !(sr & 0x1c)); erased = 1; latch = 0; break;
		default: assert(0);
	}
}
#include "mt.inc"
int main(void)
{
	LN8825_UART_REG(LN8825_UART_STATUS) = 1;
	assert(!uart_try_set_baud(115200));
	assert(!LN8825_UART_REG(LN8825_UART_RBR_THR_DLL));
	LN8825_UART_REG(LN8825_UART_STATUS) = 0;
	for(unsigned baud = 9600; baud <= 3000000; baud += 997)
	{
		assert(uart_try_set_baud(baud));
		unsigned frac = LN8825_UART_REG(LN8825_UART_DLF);
		assert(frac < 16 && !(LN8825_UART_REG(LN8825_UART_LCR) & LN8825_UART_LCR_DLAB));
		unsigned divisor = (LN8825_UART_REG(LN8825_UART_DLH)<<12)
			+ (LN8825_UART_REG(LN8825_UART_RBR_THR_DLL)<<4) + frac;
		assert(divisor == (uint32_t)(80000000.0/baud + 0.5));
	}
	uint32_t record = 0x20007000;
	memset(efuse, 0xff, sizeof(efuse));
	memcpy(efuse, &record, 4);
	memcpy(efuse+4, "abcd", 4);
	for(fail = 0; fail < 12; ++fail) assert(read_map() < 0);
	fail = -1;
	assert(read_map() == 1024 && !memcmp(cmd_buf, "abcd", 4));
	uint8_t mac[6];
	assert(read_efuse() == 512 && read_factory_mac(mac));
	for(fail = 0; fail < 512; ++fail) assert(read_efuse() < 0);
	for(fail = 0x27; fail < 0x2d; ++fail) assert(read_factory_mac(mac) < 0);
	for(int protected = 0; protected <= 1; ++protected)
	{
		erased = 0;
		sr = protected ? 0x9c : 0x80;
		assert(flash_erase_chip() && erased && sr == 0x80 && !latch && cache == 3);
	}
	puts("LN8825 baud, Realtek eFuse and MT7697 latch tests passed");
}
