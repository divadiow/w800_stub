// Execute real command dispatch and XMODEM against a RAM NOR model.
#include <stdio.h>
#include <assert.h>
#include <stdbool.h>
#define main embedded_main
#include "flasher_stub.c"
#undef main

enum { BASE = 8192, SIZE = 131072 };
static uint8_t flash[SIZE], expected[SIZE], input[2*SIZE], output[4096], data[65536];
static unsigned pos, n, tx, erases, pages;
static int fail_read, fail_erase, fail_program, crc_ok;

void uart_putc(uint8_t c) { assert(tx < sizeof(output)); output[tx++] = c; }
int8_t uart_getc_timeout(uint8_t* b, uint32_t loops)
{
	if(pos == n) return 0;
	*b = input[pos++];
	return 1;
}
void uart_set_baud(uint32_t baud) {}
void flash_init(void) {}
uint8_t get_chip_data(void) { return 4; }
int crc32_memory(uint32_t a, uint32_t l, uint32_t* r) { *r = 0; return crc_ok; }
int stub_flash_read(void* p, uint32_t off, size_t len)
{
	if(fail_read) return 0;
	assert(off + len <= SIZE);
	memcpy(p, flash + off, len);
	return 1;
}
int flash_erase_range(uint32_t off, uint32_t len)
{
	assert(off >= BASE && off + len <= SIZE && !(off % 4096) && !(len % 4096));
	++erases;
	if(!fail_erase) memset(flash + off, 255, len);
	return fail_erase != 1; // 2 models a silent ROM failure.
}
int flash_erase_chip(void) { return flash_erase_range(BASE, SIZE - BASE); }
int flash_program_page(uint32_t off, const uint8_t* p)
{
	assert(off >= BASE && off + 256 <= SIZE && !(off % 256));
	if(++pages == fail_program) return 1; // Simulate a silent failure.
	for(unsigned i = 0; i < 256; ++i) flash[off+i] &= p[i];
	return 1;
}
static void command(uint8_t type, uint32_t off, uint32_t len)
{
	fail_read = n = pos = tx = erases = pages = fail_erase = fail_program = 0;
	flash_size = SIZE;
	memset(flash, 0x56, SIZE);
	memcpy(expected, flash, SIZE);
	input[n++] = type;
	input[n++] = 8;
	input[n++] = 0;
	memcpy(input+n, &off, 4); n += 4;
	memcpy(input+n, &len, 4); n += 4;
	uint8_t sum = OBK_STUB_MAGIC + obk_crc8_sum(input, n);
	input[n++] = sum;
}
static void block(const uint8_t* p, unsigned len, unsigned size, unsigned seq, int corrupt)
{
	input[n++] = size == 128 ? SOH : STX;
	input[n++] = seq;
	input[n++] = ~seq;
	memset(input+n, 255, size);
	memcpy(input+n, p, len);
	uint16_t crc = crc16_xmodem(input+n, size);
	n += size;
	input[n++] = crc >> 8;
	input[n++] = crc ^ corrupt;
}
static void transfer(const uint8_t* p, unsigned count, unsigned size)
{
	for(unsigned b = 1, off = 0; off < count; off += size, ++b)
	{
		unsigned len = MIN(size, count-off);
		if(b == 1) block(p+off, len, size, b, 1);
		block(p+off, len, size, b, 0);
		if(b == 2 || off + size >= count) block(p+off, len, size, b, 0);
	}
	input[n++] = EOT;
}
static void frame(const uint8_t* p, unsigned len, unsigned retry)
{
	unsigned start = n;
	input[n++] = OBK_STUB_MAGIC;
	input[n++] = OBK_CMD_FLASH_DOWNLOAD;
	input[n++] = len+1;
	input[n++] = (len+1)>>8;
	input[n++] = retry;
	memcpy(input+n, p, len); n += len;
	uint8_t sum = obk_crc8_sum(input+start, n-start);
	input[n++] = sum;
}
static void verify(unsigned len, int framed)
{
	handle_obk_frame();
	assert(pos == n);
	if(framed) assert(tx >= 12 && output[tx-2] == OBK_STATUS_SUCCESS);
	else assert(tx && output[tx-1] == ACK);
	memcpy(expected+BASE, data, len);
	assert(!memcmp(expected, flash, SIZE));
	assert(erases == (len+4095)/4096);
}
int main(void)
{
	for(unsigned i = 0; i < sizeof(data); ++i) data[i] = (i*31u + i/257u) & 255;
	const unsigned lengths[] = {1,127,128,129,255,256,257,512,1023,1024,4095,4096,4097,8193,
		20481,24575,24576,25000,32768,65536};
	for(unsigned i = 0; i < sizeof(lengths)/sizeof(*lengths); ++i)
	{
		unsigned len = lengths[i];
		for(unsigned size = 128; size <= 1024; size *= 8)
		{
			command(0x91, BASE, len);
			transfer(data, len, size);
			verify(len, 0);
		}
		unsigned chunks[] = {177, 512, BUF_SIZE-1};
		for(int j = 0; j < 3; ++j)
		{
			command(2, BASE, len);
			for(unsigned k = 0; k < len; k += chunks[j])
			{
				unsigned chunk = MIN(len-k, chunks[j]);
				frame(data+k, chunk, 0);
				if(k == 0 && len > chunk) frame(data+k, chunk, 1);
			}
			verify(len, 1);
		}
	}
#ifndef NO_MINIZ_DECOMPRESSION
	uint8_t compressed[65536];
	uint32_t count;
	for(unsigned i = 0; i < sizeof(lengths)/sizeof(*lengths); ++i)
	{
		assert(fread(&count, 4, 1, stdin) && count < sizeof(compressed));
		assert(fread(compressed, 1, count, stdin) == count);
		command(0x97, BASE, lengths[i]);
		transfer(compressed, count, 128);
		verify(lengths[i], 0);
	}
#endif
	// A large first frame reaches the scratch sector, followed by a retry
	// while the last 100 bytes of that sector are still outstanding.
	command(2, BASE, 22500);
	frame(data, 22400, 0);
	frame(data, 22400, 1);
	frame(data+22400, 100, 0);
	verify(22500, 1);
	const uint8_t cmds[] = {0x91, 2,
#ifndef NO_MINIZ_DECOMPRESSION
		0x97,
#endif
	};
	for(unsigned i = 0; i < sizeof(cmds); ++i)
	{
		uint8_t cmd = cmds[i];
		for(int f = 1; f <= 3; ++f)
		{
			command(cmd, BASE, sizeof(data));
			if(f == 3) fail_program = 2;
			else fail_erase = f;
			if(cmd == 2) frame(data, 4096, 0);
			else if(cmd == 0x91) transfer(data, sizeof(data), 1024);
#ifndef NO_MINIZ_DECOMPRESSION
			else transfer(compressed, count, 1024);
#endif
			handle_obk_frame();
			assert(cmd == 2 ? output[tx-2] == OBK_STATUS_ERROR : output[tx-1] == CAN);
			assert(pages == (f == 3 ? 2 : 0));
		}
		uint32_t invalid[][2] = {{0,4096},{BASE+1,4096},{BASE,0},{SIZE,1},{BASE,0xffffffffu}};
		for(unsigned j = 0; j < 5; ++j)
		{
			command(cmd, invalid[j][0], invalid[j][1]);
			handle_obk_frame();
			assert(!erases && tx == 6 && output[4] == OBK_STATUS_ADDR_ERROR);
		}
		command(cmd, BASE, 4096);
		handle_obk_frame();
		assert(!erases && !pages);
	}
	command(0x91, BASE, 255);
	fail_read = 1;
	transfer(data, 255, 128);
	handle_obk_frame();
	assert(output[tx-1] == CAN && !erases && !pages);
	for(crc_ok = 0; crc_ok < 2; ++crc_ok)
	{
		command(OBK_CMD_FLASH_CRC32, BASE, 4096);
		handle_obk_frame();
		assert(crc_ok ? tx == 10 && !load_le32(output+4) && !output[8] : tx == 6 && output[4] == OBK_STATUS_ERROR);
	}
	command(OBK_CMD_AVAILABLE_CMDS, 0, 0);
	handle_obk_frame();
	assert(tx == output[2]+6 && !output[tx-2]);
	assert(!memchr(output+4, OBK_CMD_RUN, output[2]));
	assert(memchr(output+4, OBK_CMD_GET_MAC, output[2]));
	assert(memchr(output+4, OBK_CMD_READ_OTP, output[2]));
#ifdef NO_MINIZ_DECOMPRESSION
	assert(!memchr(output+4, OBK_CMD_FLASH_XMODEM_DL_Z, output[2]));
#else
	assert(memchr(output+4, OBK_CMD_FLASH_XMODEM_DL_Z, output[2]));
#endif
	command(OBK_CMD_RUN, 0, 0);
	handle_obk_frame();
	assert(output[4] == OBK_STATUS_NOT_SUPPORTED);
	for(unsigned i = 0; i < 256; ++i)
	{
		unsigned d = (i >= 0x33 && i <= 0x3a) ? i-0x20 : i;
		assert(flash_size_from_jedec(i<<16) == ((d >= 19 && d <= 28) ? 1u<<d : 0u));
	}
	for(int fail = 0; fail <= 2; ++fail)
	{
		command(OBK_CMD_FLASH_CHIP_ERASE, 0, 0);
		fail_erase = fail;
		handle_obk_frame();
		assert(output[4] == (fail ? OBK_STATUS_ERROR : OBK_STATUS_SUCCESS));
		assert(!memcmp(flash, expected, BASE));
	}
	puts("Flash command, transfer, retry, boundary and fault tests passed");
}
