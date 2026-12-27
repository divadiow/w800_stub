// Real dispatcher + no-XIP SPI driver, UART wire peer and a synthetic NOR.
// Registers self-clear at the next poll. No wall-clock assumptions are tested.
#include <assert.h>
#include <stdio.h>
#include <stdbool.h>
#define main embedded_main
#include "flasher_stub.c"
#undef main
#undef READ_REG32
#undef WRITE_REG32
#undef WRITE_REG8
#undef REG8
static uint32_t read32(uint32_t reg);
static void write32(uint32_t reg, uint32_t value);
static void transmit(uint32_t reg, uint8_t byte);
static uint8_t receive(uint32_t reg);
#define READ_REG32(a) read32((a) - XR_SPI0_BASE)
#define WRITE_REG32(a, v) write32((a) - XR_SPI0_BASE, (v))
#define WRITE_REG8(a, v) transmit((a) - XR_SPI0_BASE, (v))
#define REG8(a) receive((a) - XR_SPI0_BASE)
#define XR_POLL_LIMIT 32U
#define XR_BUSY_LIMIT 16U
#include "../platforms/xr_spi.c"

static uint32_t regs[16], id = 0x1340ef;
static uint8_t nor[1 << 19], packet[260], reply[4096];
static unsigned sent, received, needed, busy, writes, setups, exchanges, fail_read;
static unsigned array_reads, array_bytes, tx_polls, blocks, sectors;
static int selected, active, wel, injected;
enum { RESET = 1, FIFO, NO_TC, NO_RX, NO_TX, NO_WEL, STUCK_BUSY, EXIT_FAIL,
       OVERRUN, UNDERRUN, RX_ERROR, TX_ERROR, LOST_PROGRAM, DIRTY_ERASE };

void xr_spi_setup(void)
{
	assert(!selected);
	++setups;
	memset(regs, 0, sizeof(regs));
	regs[XR_SPI_CTRL/4] = 0x83 | (injected == RESET ? 1U << 31 : 0);
	regs[XR_SPI_FCTL/4] = 0x01000100;
	regs[XR_SPI_TCTRL/4] = 0x1b4; // inherited CS3, software must select CS0
	regs[XR_SPI_STA/4] = XR_STA_TC | XR_STA_ERRORS;
}

static void finish(void)
{
	if(!active || sent < regs[XR_SPI_TC/4]) return;
	assert(selected && sent == regs[XR_SPI_BCC/4] && sent != 0);
	active = 0;
	needed = regs[XR_SPI_BC/4] - sent;
	assert(needed <= sizeof(reply));
	unsigned a = (packet[1] << 16) | (packet[2] << 8) | packet[3];
	assert(!busy || packet[0] == 5);
	switch(packet[0])
	{
		case 5:
			assert(sent == 1 && needed == 1);
			reply[0] = (wel << 1) | (busy != 0);
			if(busy && injected != STUCK_BUSY) --busy;
			break;
		case 0x9f:
			assert(sent == 1 && needed == 3);
			memcpy(reply, &id, 3);
			break;
		case 0x0b: case 0x48:
			assert(sent == 5 && packet[4] == 0 && needed);
			assert(a <= sizeof(nor) - needed);
			++array_reads;
			array_bytes += needed;
			memcpy(reply, nor+a, needed);
			if(fail_read && !--fail_read) regs[XR_SPI_STA/4] |= 1U << 9;
			break;
		case 6:
			assert(sent == 1 && !needed);
			wel = injected != NO_WEL;
			break;
		case 2: case 0x20: case 0xd8: case 0xc7:
			assert(wel && !needed);
			++writes;
			wel = 0;
			busy = 3; // WREN, array reads and further writes are invalid until RDSR clears.
			if(packet[0] == 2)
			{
				assert(sent == 260 && a % 256 == 0 && a <= sizeof(nor)-256);
				if(injected != LOST_PROGRAM)
					for(unsigned i = 0; i < 256; i++) nor[a+i] &= packet[4+i];
			}
			else if(packet[0] == 0x20 || packet[0] == 0xd8)
			{
				unsigned size = packet[0] == 0xd8 ? 65536 : 4096;
				assert(sent == 4 && a % size == 0 && a <= sizeof(nor)-size);
				if(size == 65536)
				{
					++blocks;
					busy = XR_BUSY_LIMIT + 1;
				}
				else ++sectors;
				memset(nor+a, 255, size);
				if(injected == DIRTY_ERASE) nor[a+256] = 0;
			}
			else { assert(sent == 1); memset(nor, 255, sizeof(nor)); }
			break;
		case 0xb1: case 0xc1:
			assert(sent == 1 && !needed);
			if(injected == EXIT_FAIL && packet[0] == 0xc1) regs[XR_SPI_STA/4] |= 1U << 10;
			break;
		default: assert(0);
	}
	if(injected != NO_TC && injected != NO_RX) regs[XR_SPI_STA/4] |= XR_STA_TC;
}

static void transmit(uint32_t r, uint8_t byte)
{
	assert(selected && r == XR_SPI_TXD && sent < sizeof(packet));
	assert(active || sent < XR_FIFO_SIZE);
	packet[sent++] = byte;
	finish();
}

static uint8_t receive(uint32_t r)
{
	assert(selected && r == XR_SPI_RXD && received < needed);
	return reply[received++];
}

static uint32_t read32(uint32_t r)
{
	assert(r % 4 == 0 && r < sizeof(regs));
	if(r == XR_SPI_FST)
	{
		if(active && packet[0] == 2) ++tx_polls;
		if(injected == NO_TX) return 64U << 16;
		if(injected == NO_RX) return 0;
		return MIN(needed - received, 64U);
	}
	return regs[r/4];
}

static void write32(uint32_t r, uint32_t value)
{
	assert(r % 4 == 0 && r < sizeof(regs));
	if(r == XR_SPI_STA) value = regs[r/4] & ~value; // W1C
	if(r == XR_SPI_FCTL && injected != FIFO) value &= ~0x80008000U;
	if(r == XR_SPI_TCTRL)
	{
		if(value & XR_TCTRL_SS_LEVEL) selected = active = 0;
		else if(!(value & XR_TCTRL_XCH))
		{
			assert(!selected);
			selected = 1;
			sent = received = needed = 0;
		}
		else
		{
			assert(selected && (value & 0x1f0) == 0x140 && !regs[XR_SPI_STA/4]);
			assert(!(regs[XR_SPI_FCTL/4] & 0x01000100));
			assert(sent == MIN(regs[XR_SPI_TC/4], 64U));
			++exchanges;
			active = 1;
			finish();
			if(injected >= OVERRUN && injected <= TX_ERROR) regs[XR_SPI_STA/4] |= 1U << (8 + injected - OVERRUN);
			value &= ~XR_TCTRL_XCH;
		}
	}
	regs[r/4] = value;
}

int uart_try_set_baud(uint32_t rate) { return rate != 0; }
int8_t uart_getc_timeout(uint8_t* b, uint32_t loops)
{
	(void)loops;
	int c = getchar();
	if(c == EOF) return 0;
	*b = c;
	return 1;
}
static uint8_t output[262144];
static unsigned tx;
void uart_putc(uint8_t c) { assert(tx < sizeof(output)); output[tx++] = c; }
uint8_t get_chip_data(void) { return 0; }
// Run the actual CE driver for the wire tests, with synthetic status and
// digest words. The packaged CPU tests also inspect every FIFO word.
static volatile uint32_t ce[0x204/4], ccm[0x30/4];
#undef REG32
#define REG32(a) ((a) >= 0x40040400U ? ccm : ce)[((a) & 0x3ffU)/4]
#include "../platforms/xr_sha.c"

static void boot(void)
{
	injected = wel = busy = 0;
	CE_FCSR = CE_RX_READY;
	CE_ICSR = CE_HASH_DONE;
	for(unsigned i = 0; i < 8; ++i)
		ce[(i < 5 ? 0x4c : 0xa0 - 20)/4 + i] = 0x55555555U;
	id = 0x1340ef;
	flash_init();
	assert(flash_id == id);
	flash_size = flash_size_from_jedec(flash_id);
	assert(flash_size == sizeof(nor));
}

#if PLATFORM_XR806
static void test_sector_writer(void)
{
	uint8_t data[4096];
	// One sector, four XMODEM-sized chunks. Verify every page once,
	// including skipped FF pages, without a separate erase scan.
	for(unsigned pages = 0; pages <= 16; pages += 8)
	{
		unsigned stride = pages == 16 ? 256 : 512;
		memset(nor, 0, sizeof(data));
		memset(data, 255, sizeof(data));
		for(unsigned i = 0; i < pages; ++i)
			memset(data + i * stride, i, 256);
		unsigned before = writes, initial = setups;
		array_reads = array_bytes = tx_polls = 0;
		flash_writer_t w = { .expected_len = sizeof(data) };
		for(unsigned i = 0; i < sizeof(data); i += 1024)
			assert(flash_writer_put_buffer(&w, data+i, 1024));
		assert(!memcmp(nor, data, sizeof(data)) && !selected && !busy && !wel);
		assert(writes - before == 1 + pages);
		assert(array_reads == 16 && array_bytes == sizeof(data));
		// 64 preloaded, then 196 bytes in four refills with an empty FIFO.
		assert(tx_polls == 4 * pages);
#ifdef XR_SPI_KEEP_OPEN
		assert(setups == initial);
#else
		assert(setups - initial == 17);
#endif
	}

	// The first page is programmed, the next is FF and must still be checked.
	memset(data, 255, sizeof(data));
	memset(data, 0x5a, 256);
	const struct { int fault; unsigned read_error, pages; } cases[] = {
		{ LOST_PROGRAM, 0, 1 }, { DIRTY_ERASE, 0, 2 },
		{ 0, 1, 1 }, { 0, 2, 2 }
	};
	for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
	{
		boot();
		injected = cases[i].fault;
		fail_read = cases[i].read_error;
		array_reads = 0;
		flash_writer_t w = { .expected_len = sizeof(data) };
		unsigned before = writes;
		// Stop at the bad page. A later access could mask an ignored SPI error.
		assert(!flash_writer_put_buffer(&w, data, 256 * cases[i].pages));
		assert(writes - before == 2 && array_reads == cases[i].pages);
		assert(!selected && !busy && !wel && !fail_read);
	}
	boot();
}
#endif

static void test_block_erase(void)
{
	// EF 40 15. Keep the backing store small, and check both boundaries.
	flash_id = 0x1540ef;
	memset(nor, 0, sizeof(nor));
	blocks = sectors = 0;
	assert(flash_erase_checked(0xf000, 0x22000));
	assert(blocks == 2 && sectors == 2 && !busy && !wel);
	assert(!nor[0xefff] && !nor[0x31000]);
	assert(!flash_erase_range(flash_size-4096, 65536));
	assert(!flash_erase_range(0x10000, 65537));
	assert(blocks == 2 && sectors == 2);

	// Size alone cannot tell us whether D8 is supported.
	flash_id = 0x1540aa;
	assert(flash_erase_range(0, 65536));
	assert(blocks == 2 && sectors == 18);

	// Write a leading sector, one whole block and a partial sector. Preserve
	// the suffix, including when the last byte falls just short of a block.
	flash_id = 0x1540ef;
	static uint8_t data[0x11001];
	for(unsigned i = 0; i < sizeof(data); ++i) data[i] = i / 256;
	const unsigned lengths[] = {0x1000 + 65535, 0x1000 + 65536, sizeof(data)};
	for(unsigned i = 0; i < 3; ++i)
	{
		memset(nor, 0x35, sizeof(nor));
		blocks = sectors = 0;
		flash_writer_t w = { .off = 0xf000, .expected_len = lengths[i] };
		for(unsigned p = 0; p < lengths[i]; p += 1024)
			assert(flash_writer_put_buffer(&w, data+p, MIN(1024U, lengths[i]-p)));
		assert(blocks == (i != 0) && sectors == (i == 0 ? 17 : i));
		assert(!memcmp(nor+w.off, data, lengths[i]) && nor[w.off-1] == 0x35);
		for(unsigned j = w.off + lengths[i]; j < 0x21001; ++j) assert(nor[j] == 0x35);
	}

	blocks = sectors = 0;
	injected = DIRTY_ERASE;
	memset(data, 255, 65536);
	flash_writer_t w = { .expected_len = 65536 };
	assert(!flash_writer_put_buffer(&w, data, 65536));
	assert(blocks == 1 && !sectors);
	injected = STUCK_BUSY;
	assert(!flash_erase_range(0, 131072));
	assert(!flash_erase_range(0, 65536) && blocks == 2 && !sectors);
	boot();
}

int main(int argc, char** argv)
{
	(void)argv;
	boot();
	if(argc == 1)
	{
		flash_size = 131072; // Small virtual image used by common_stream.py.
		crc32_init_table();
		fail_read = getchar();
		assert(fread(nor, 1, 131072, stdin) == 131072);
		assert(getchar() == OBK_STUB_MAGIC);
		handle_obk_frame();
		assert(!selected && !busy);
		assert(fwrite(nor, 1, 131072, stdout) == 131072);
		assert(fwrite(output, 1, tx, stdout) == tx);
		return 0;
	}
	uint8_t data[8193];
	memset(data, 0x85, sizeof(data));
	assert(!flash_program_page(1, data) && !flash_erase_range(4, 4096));
	assert(!flash_erase_range(0, 4095) && !flash_erase_range(0, 0));
	assert(!stub_flash_read(data, UINT32_MAX, 2) && !stub_flash_read(data, flash_size-1, 2));
	assert(!writes);
	assert(flash_erase_range(flash_size-8192, 8192) && writes == 2 && !busy);
	assert(flash_program_page(flash_size-256, data) && writes == 3 && !busy);
	assert(stub_flash_read(data, flash_size-sizeof(data), sizeof(data)));
	assert(data[0] == 0 && data[7936] == 255 && data[7937] == 0x85 && data[8192] == 0x85);
	assert(flash_erase_chip() && !busy && writes == 4 && buffer_is_erased(nor, sizeof(nor)));
#if PLATFORM_XR806 && !defined(XR_SPI_KEEP_OPEN)
	assert(setups == 6);
#else
	assert(setups == 1);
#endif
#if PLATFORM_XR806
	test_sector_writer();
#endif
	test_block_erase();
	CE_GATE = 0x100;
	CE_FCSR = 0;
	assert(sha256_memory_hardware(1, 55) < 0);
	assert(!CE_CTL && !CE_MCLK && CE_GATE == 0x100);
	CE_FCSR = CE_RX_READY;
	CE_ICSR = 0;
	assert(sha256_memory_hardware(1, 56) < 0);
	assert(!CE_CTL && !CE_MCLK && CE_GATE == 0x100);
	CE_ICSR = CE_HASH_DONE;
	for(unsigned i = 0; i < 8; ++i)
		ce[(i < 5 ? 0x4c : 0xa0 - 20)/4 + i] = 0;
	assert(sha256_memory_hardware(1, 55) < 0);
	assert(!CE_CTL && !CE_MCLK && CE_GATE == 0x100);
	ce[0xa8/4] = 1; // MD7 alone is nonzero. Check the entire result.
	assert(sha256_memory_hardware(1, 4097) == 1);
	assert(!CE_CTL && !CE_MCLK && CE_GATE == 0x100);

	for(unsigned i = 0; i < 4; ++i)
	{
		id = (uint32_t[]){0x1940ef, 0x1240ef, 0x1340ff, 0x134000}[i];
		flash_init();
		assert(!flash_id);
	}
	for(int i = RESET; i <= TX_ERROR; ++i)
	{
		boot();
		injected = i;
		unsigned before = writes;
		if(i == RESET) { flash_init(); assert(!flash_id); }
		else if(i == NO_TX || i == NO_WEL || i == STUCK_BUSY)
			assert(!flash_program_page(0, data));
		else if(i == EXIT_FAIL)
		{
			flash_id = 0x1720c2;
			assert(read_otp() < 0);
		}
		else assert(!stub_flash_read(data, 0, 1));
		assert(!selected && writes == before + (i == STUCK_BUSY));
		if(i != NO_WEL)
		{
			unsigned prev = exchanges;
			assert(!stub_flash_read(data, 0, 1) && exchanges == prev);
		}
	}
	puts("XR FIFO, WIP, WEL, SPI faults, bounds, erase and readback passed");
}
