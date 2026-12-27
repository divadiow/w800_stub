// Exercise fallback behaviour without any strong HAL override.
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"
uint8_t cmd_buf[BUF_SIZE];
uint32_t flash_size, flash_id;
static uint32_t speed;
int uart_try_set_baud(uint32_t baud) { speed=baud; return 1; }
void hal_spi_cmd(uint8_t cmd);
uint32_t hal_read_otp(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
int main(void)
{
	uint32_t crc;
	flash_size=0x200000;
	flash_id=0x1540ef;
	uint8_t a[6]={1,2,3,4,5,6};
	memcpy(cmd_buf+1,"123456789",9);
	uart_init();
	assert(speed==115200);
	crc32_init_table();
	assert(crc32_memory((uintptr_t)(cmd_buf+1),9,&crc) && crc==0xcbf43926);
	assert(!read_factory_mac(a) && a[0]==1 && a[5]==6);
	assert(!read_efuse() && !read_otp() && !hal_read_otp(256,1,4096,4096,0));
	assert(!sha256_memory_hardware(0,1));
	hal_spi_cmd(0);
	boot_from_flash();
	assert(!memcmp(cmd_buf+1,"123456789",9));
	puts("Fallback drivers and unaligned CRC passed");
}
