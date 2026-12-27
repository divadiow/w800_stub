/* Run the production W800 driver with register writes captured in RAM. */
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"
#include "density.inc"

uint32_t flash_id, flash_size;
uint8_t cmd_buf[BUF_SIZE] __attribute__((aligned(4)));
static uint32_t baud_reg;
static uint32_t scratch[64], opcode, address, start, erasing, erase_end;
static unsigned accesses, pages, sectors, blocks;
static bool enabled;

static uint8_t* alternate;
static uint8_t image[3 * BUF_SIZE + 32];
static uint32_t uart[16], crypto[32], crc_starts, timeout_at, polls;
static uint32_t* crypto_reg(uint32_t r)
{
	uint32_t* ctrl = crypto + (HR_CRYPTO_SEC_CTRL - HR_CRYPTO_BASE_ADDR) / 4;
	if(*ctrl == 1U && r == HR_CRYPTO_SEC_STS)
	{
		if(!polls++) ++crc_starts;
		if(crc_starts == timeout_at) crypto[12] = 0;
		else
		{
			uint32_t n = crypto[2] & 65535U;
			assert((crypto[2] & ~65535U) == CRYPTO_CRC32_CONFIG && n > 0 && n <= BUF_SIZE);
			const uint8_t* src = (const uint8_t*)(uintptr_t)crypto[0];
			assert(src == cmd_buf || src == alternate);
			uint32_t state = 0;
			for(unsigned i = 0; i < 32; ++i)
				state |= ((crypto[17] >> i) & 1U) << (31U - i);
			for(unsigned i = 0; i < n; ++i) state = crc32_update_wire(state, src[i]);
			crypto[17] = state;
			crypto[12] = CRYPTO_COMPLETE_STATUS;
			*ctrl = 2;
		}
	}
	if(r == HR_CRYPTO_SEC_CTRL) polls = 0;
	return &crypto[(r - HR_CRYPTO_BASE_ADDR) / 4];
}

static uint32_t* reg_ptr(uint32_t reg)
{
	++accesses;
	if(reg == HR_UART0_BAUD_RATE_CTRL) return &baud_reg;
	if(reg >= HR_UART0_BASE_ADDR && reg < HR_UART0_BASE_ADDR + sizeof(uart))
		return &uart[(reg - HR_UART0_BASE_ADDR) / 4U];
	if(reg >= HR_CRYPTO_BASE_ADDR && reg < HR_CRYPTO_BASE_ADDR + sizeof(crypto))
		return crypto_reg(reg);
	if(reg >= W800_RSA_SCRATCH_BASE && reg < W800_RSA_SCRATCH_BASE + sizeof(scratch))
		return &scratch[(reg - W800_RSA_SCRATCH_BASE) / 4U];
	if(reg == W800_FLASH_CMD_ADDR) return &opcode;
	if(reg == W800_FLASH_ADDR_REG) return &address;
	assert(reg == W800_FLASH_CMD_START);
	if(opcode == 0x0002C09F) return &start;
	if(opcode == 6) { assert(!enabled); enabled = true; return &start; }
	assert(enabled && address >= FLASH_WRITE_MIN_OFFSET && address < flash_size);
	enabled = false;
	if(opcode == 0x80FF9002)
	{
		assert(!(address % FLASH_PAGE_SIZE));
		++pages;
	}
	else
	{
		assert(address == erasing);
		if(opcode == 0x80000820) { ++sectors; erasing += FLASH_SECTOR_SIZE; }
		else
		{
			assert(opcode == 0x800008D8 && !(address % FLASH_BLOCK_SIZE));
			++blocks;
			erasing += FLASH_BLOCK_SIZE;
		}
		assert(erasing <= erase_end);
	}
	return &start;
}

#undef FLASH_BASE
#define FLASH_BASE ((uint32_t)(uintptr_t)image)
#undef CRYPTO_WAIT_LOOPS
#define CRYPTO_WAIT_LOOPS 16U
#undef REG32
#define REG32(reg) (*reg_ptr(reg))
#include "../platforms/W800/w800_hal.c"

int main(void)
{
	assert((uintptr_t)image <= UINT32_MAX && (uintptr_t)crc_buf <= UINT32_MAX);
	alternate = crc_buf;
	uart_init();
	assert(uart[0] == (ULCON_WL8 | ULCON_TX_EN | ULCON_RX_EN));
	assert(uart[5] == UINT32_MAX);
	uint8_t c = 0;
	assert(!uart_getc_timeout(&c, 5));
	uart[7] = 1U << UFS_RX_FIFO_CNT_SHIFT;
	uart[12] = 0x123;
	assert(uart_getc_timeout(&c, 5) && c == 0x23);
	uart_putc(0xA5);
	assert(uart[8] == 0xA5);
	assert(get_chip_data() == 4 && load_le32(cmd_buf) == 0xdc7e93d2U);

	for(unsigned i = 0; i < sizeof(image); ++i) image[i] = i * 19U + i / 123U;
	for(unsigned i = 0; i <= 3; ++i)
		for(int delta = -1; delta <= 3; ++delta)
		{
			if(!i && delta < 0) continue;
			uint32_t n = i * BUF_SIZE + delta, expected = 0xffffffffU, actual = 0;
			for(unsigned j = 0; j < n; ++j) expected = crc32_update_wire(expected, image[j+1]);
			crc_starts = timeout_at = 0;
			assert(crc32_memory(FLASH_BASE + 1, n, &actual) && actual == ~expected);
			assert(crc_starts == (n + BUF_SIZE - 1) / BUF_SIZE);
		}
	for(timeout_at = 1; timeout_at <= 3; ++timeout_at)
	{
		crc_starts = 0;
		uint32_t got = 0x1234;
		assert(!crc32_memory(FLASH_BASE, BUF_SIZE * 3, &got) && got == 0x1234);
		assert(crc_starts == timeout_at && crypto[3] == 4);
	}

	uint8_t mac[6];
	memset(image, 0, sizeof(image));
	assert(!read_factory_mac(mac));
	for(unsigned n = 0; n < 2; ++n)
	{
		uint8_t* ft = image + n * FT_PARAM_RUNTIME_OFFSET;
		uint32_t magic = FT_PARAM_MAGIC, crc = UINT32_MAX;
		memcpy(ft, &magic, 4);
		ft[8] = 2;
		ft[9] = 3 + n;
		for(unsigned j = 8; j < FT_PARAM_SIZE; ++j) crc = crc32_update_wire(crc, ft[j]);
		memcpy(ft+4, &crc, 4);
		assert(read_factory_mac(mac) && mac[1] == 3 + n);
	}
	image[FT_PARAM_RUNTIME_OFFSET + 16] ^= 1;
	assert(read_factory_mac(mac) && mac[1] == 3);
	image[5] ^= 1;
	assert(!read_factory_mac(mac));
	puts("W800 synthetic UART, CRC buffering, timeout, product and MAC fallback passed");
	assert(uart_try_set_baud(2500000) && baud_reg == 0);
	assert(!uart_try_set_baud(3000000) && !uart_try_set_baud(0) && !uart_try_set_baud(2));
	assert(baud_reg == 0);
	for(unsigned b = 9600; b < 2500000; b += 1019)
	{
		assert(uart_try_set_baud(b));
		assert(16U * ((baud_reg & 65535U) + 1U) + (baud_reg >> 16) == (APB_CLK + b/2U)/b);
	}
	uint8_t buf[257] __attribute__((aligned(4)));
	for(unsigned i = 0; i < sizeof(buf); ++i) buf[i] = i;
	for(unsigned d = 0x13; d <= 0x1B; ++d) for(unsigned alt = 0; alt <= 0x20; alt += 0x20)
	{
		scratch[0] = ((d + alt) << 16) | 0x40EF;
		flash_init();
		flash_size = flash_size_from_jedec(flash_id);
		assert(flash_size == (d <= 0x19 ? 1U << d : 0U));
		if(!flash_size) continue;
		accesses = 0;
		assert(!flash_program_page(0, buf) && !flash_program_page(0x1F00, buf));
		assert(!flash_program_page(0x2001, buf) && !flash_program_page(0x2000, NULL));
		assert(!flash_program_page(flash_size, buf));
		assert(!flash_erase_range(0x1000, 4096) && !flash_erase_range(0x2001, 4096));
		assert(!flash_erase_range(0x2000, 0) && !flash_erase_range(0x2000, 4095));
		assert(!flash_erase_range(flash_size - 4096, 8192));
		assert(!flash_erase_range(0xFFFFF000, 0x2000));
		assert(!accesses);
		pages = sectors = blocks = 0;
		assert(flash_program_page(0x2000, buf + 1));
		assert(!memcmp(scratch, buf + 1, 256) && address == 0x2000);
		assert(flash_program_page(flash_size - 256, buf) && pages == 2);
		erasing = FLASH_WRITE_MIN_OFFSET;
		erase_end = flash_size;
		assert(flash_erase_chip() && erasing == erase_end);
		assert(sectors == 14 && blocks == flash_size / FLASH_BLOCK_SIZE - 1);
	}
	accesses = 0;
	flash_size = 0x04000000;  // Unsupported part must not alias an address into the prefix.
	assert(!flash_program_page(0x02000000, buf));
	assert(!flash_erase_range(0x02000000, 4096) && !flash_erase_chip());
	flash_size = 0;
	assert(!flash_erase_chip());
	const uint32_t unsupported[] = {0x15701c, 0x16701c, 0x16301c, 0x1720c2, 0x1820c2, 0};
	for(unsigned i = 0; i < sizeof(unsupported) / sizeof(*unsupported); ++i)
	{
		flash_id = unsupported[i];
		assert(!read_otp());
	}
	unsigned before_cmd = accesses;
	hal_spi_cmd(SPIFLASH_CMD_OTP_ENTRY);
	assert(accesses == before_cmd);
	assert(!hal_read_otp(4, 1, 0, 0, 1));
	assert(hal_read_otp(4, 1, 0, UINT32_MAX, 0) == UINT32_MAX);
	assert(hal_read_otp(4, 2, UINT32_MAX, 0, 0) == UINT32_MAX);
	assert(hal_read_otp(BUF_SIZE, 2, 0, 0, 0) == UINT32_MAX);
	assert(!accesses);
	puts("W800 page, erase coverage, reserved prefix, density and OTP refusal passed");
}
