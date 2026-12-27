/* Real dispatcher + LN SSI/cache driver, with synthetic registers only. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define main embedded_main
#include "flasher_stub.c"
#undef main

static unsigned accesses, trigger, stuck_trigger, mapped_reads;
static uint32_t registers[0x200 / 4];
static uint32_t control, flush, status, ssi_data, efuse_status;
static bool stall_flush, stuck_wip;
static volatile uint32_t* reg_ptr(uint32_t addr)
{
	++accesses;
	switch(addr)
	{
		case 0x20200000: return &control;
		case 0x2020001c:
			if(!stall_flush) flush = 0;
			return &flush;
		case 0x40200028: return &status;
		case 0x40200060: ssi_data = stuck_wip; return &ssi_data;
		case 0x40001818: ++trigger; break;
		case 0x4000181c:
			efuse_status = trigger == stuck_trigger;
			return &efuse_status;
	}
	return &registers[(addr & 0x1ffU) / 4U];
}

#undef REG32
#define REG32(a) (*reg_ptr(a))
#define LN_WIP_POLLS 4U
#include "../platforms/LN882H/ln882x_flash.c"
#include "ln_reads.inc"

static uint8_t input[16], output[128];
static size_t n, pos, tx;
void uart_putc(uint8_t b) { assert(tx < sizeof(output)); output[tx++] = b; }
int8_t uart_getc_timeout(uint8_t* b, uint32_t loops)
{
	if(pos == n) return 0;
	*b = input[pos++];
	return 1;
}
void uart_set_baud(uint32_t b) {}
#if PLATFORM_LN8825
int uart_try_set_baud(uint32_t baud) { return 0; }
#endif
uint8_t get_chip_data(void) { return 4; }
uint32_t ln_crc32_signle_cal(uint8_t* p, int len) { ++mapped_reads; return 0; }
int stub_miniz_deflate_raw(const volatile uint8_t* p, uint32_t n, uint8_t level,
	miniz_put_buffer_fn write, void* ctx) { ++mapped_reads; return 0; }
int stub_miniz_inflate_raw(miniz_get_buffer_fn read, void* in, miniz_put_buffer_fn write,
	void* out, uint32_t len) { return 0; }

static unsigned dispatch(uint8_t op)
{
	n = pos = tx = 0;
	input[n++] = op;
	input[n++] = op == OBK_CMD_READ_EFUSE ? 0 : 8;
	input[n++] = 0;
	if(input[1])
	{
		uint32_t off = 0, len = 16;
		memcpy(input+n, &off, 4); n += 4;
		memcpy(input+n, &len, 4); n += 4;
	}
	uint8_t sum = OBK_STUB_MAGIC + obk_crc8_sum(input, n);
	input[n++] = sum;
	if(op == OBK_CMD_FLASH_XMODEM_UL_Z) input[n++] = CRC_MODE;
	handle_obk_frame();
	assert(tx >= 6 && output[0] == OBK_STUB_ACK_MAGIC && output[1] == op);
	return output[4 + load_le16(output+2)];
}

static void reset_model(void)
{
	flash_id = 0x1540EF;
	flash_size = 0x200000;
	flash_fault = write_prepared = stall_flush = stuck_wip = false;
	control = 1;
	status = LN_SSI_TX_ROOM | LN_SSI_TX_EMPTY | LN_SSI_RX_READY;
	accesses = trigger = stuck_trigger = mapped_reads = 0;
}

static void check_fault(void)
{
	assert(flash_fault);
	unsigned crc = dispatch(OBK_CMD_FLASH_CRC32);
	unsigned compressed = dispatch(OBK_CMD_FLASH_XMODEM_UL_Z);
	if(mapped_reads)
		fprintf(stderr, "after timeout size=%u crc_status=%u compressed_status=%u mapped_calls=%u\n",
			flash_size, crc, compressed, mapped_reads);
	uint32_t crc_result;
	assert(!crc32_memory(FLASH_BASE, 1, &crc_result));
	assert(!mapped_reads && !flash_size && !flash_id);
	assert(crc == OBK_STATUS_ADDR_ERROR);
#ifdef NO_MINIZ_COMPRESSION
	assert(compressed == OBK_STATUS_NOT_SUPPORTED);
#else
	assert(compressed == OBK_STATUS_ADDR_ERROR);
#endif
	assert(!stub_flash_read(cmd_buf, 0, 1) && !flash_program_page(0, cmd_buf));
	assert(!flash_erase_range(0, FLASH_SECTOR_SIZE) && !flash_erase_chip());
}

int main(void)
{
#if PLATFORM_LN882H
	apb0_clock_hz = 40000000U;
	UART_REG(LN882H_UART_BRR) = 1234U;
	for(unsigned baud = 0; baud <= 1231; ++baud)
		assert(!uart_try_set_baud(baud));
	assert(!uart_try_set_baud(5000001U) && !uart_try_set_baud(UINT32_MAX));
	assert(UART_REG(LN882H_UART_BRR) == 1234U);
	for(unsigned baud = 1232; baud <= 5000000; baud += 137U)
	{
		assert(uart_try_set_baud(baud));
		assert(UART_REG(LN882H_UART_BRR) == apb0_clock_hz / (baud >> 4));
	}
	assert(uart_try_set_baud(115200) && UART_REG(LN882H_UART_BRR) == 5555);
#endif
	reset_model();
	control |= LN_CACHE_FILLING;
	assert(!stub_flash_read(cmd_buf, 0, 1));
	check_fault();
	reset_model();
	stall_flush = true;
	assert(!stub_flash_read(cmd_buf, 0, 1));
	check_fault();
	reset_model();
	stuck_wip = true;
	assert(!flash_erase_chip());
	check_fault();
	for(unsigned i = 0; i < 4; ++i)
	{
		reset_model();
		if(i == 0) status &= ~LN_SSI_TX_EMPTY;
		if(i == 1) status &= ~LN_SSI_RX_READY;
		if(i == 2) status |= LN_SSI_BUSY;
		if(i == 3) status &= ~LN_SSI_TX_ROOM;
		if(i == 3) assert(!flash_program_page(0, cmd_buf));
		else assert(!stub_flash_read(cmd_buf, 0, 1));
		check_fault();
	}
	reset_model();
	assert(!flash_program_page(1, cmd_buf) && !flash_program_page(flash_size, cmd_buf));
	assert(!flash_program_page(UINT32_MAX - 255U, cmd_buf));
	assert(!flash_erase_range(1, 4096) && !flash_erase_range(0, 1));
	assert(!flash_erase_range(0, 0) && !flash_erase_range(flash_size - 4096, 8192));
	assert(!stub_flash_read(cmd_buf, flash_size, 1));
	assert(!stub_flash_read(cmd_buf, UINT32_MAX, 2));
	uint32_t crc_result;
	assert(!crc32_memory(FLASH_BASE - 1, 2, &crc_result));
	assert(!crc32_memory(FLASH_BASE + flash_size - 1, 2, &crc_result));
	assert(!accesses && !flash_fault);
	assert(stub_flash_read(cmd_buf, flash_size - 1, 1));
	assert(flash_program_page(flash_size - 256, cmd_buf));
	assert(flash_erase_range(flash_size - 4096, 4096));
	assert((control & 1U) && !flash_fault);
	assert(dispatch(OBK_CMD_FLASH_CRC32) == 0 && mapped_reads == 1);

	for(unsigned i = 1; i <= 16; ++i)
	{
		reset_model();
		stuck_trigger = i;
		assert(dispatch(OBK_CMD_READ_EFUSE) == OBK_STATUS_ERROR && tx == 6 && trigger == i);
		assert(flash_size && !flash_fault);
	}
	reset_model();
	assert(dispatch(OBK_CMD_READ_EFUSE) == OBK_STATUS_SUCCESS && tx == 70 && trigger == 16);
	puts("LN cache, SSI, range, mapped-read and synthetic timeout checks passed");
}
