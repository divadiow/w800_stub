// The flash, ROM and peripheral models here contain only generated test bytes.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../platforms/hal_generic.h"

uint8_t cmd_buf[BUF_SIZE];
uint32_t flash_id;
void uart_set_baud(uint32_t baud) { assert(0); }

static const struct {
	uint32_t id, start, stride, size, count;
	uint8_t enter, exit;
} cases[] = {
	{0x1540c8, 0,      4096,1024,2, 0,0},
	{0x1640c8, 0x1000, 4096,1024,3, 0,0},
	{0x1560c8, 0x1000, 4096, 512,3, 0,0},
	{0x1640ef, 0x1000, 4096, 256,3, 0,0},
	{0x14400b, 0x1000,  256, 256,4, 0,0},
	{0x1560eb, 0,       256, 256,4, 0,0},
	{0x1660c4, 0,      1024,1024,3, 0,0},
	{0x15701c, 0x1fd000,4096,512,3, 0x3a,0x04},
	{0x16701c, 0x3fd000,4096,512,3, 0x3a,0x04},
	{0x16301c, 0x3ff000,4096,512,1, 0x3a,0x04},
	{0x1720c2, 0,       512, 512,2, 0xb1,0xc1},
	{0x1820c2, 0,       512, 512,2, 0xb1,0xc1},
};
static const __typeof__(*cases)* part;
static unsigned offset, commands, switches, invalid, failed;
static uint8_t sample(uint32_t a)
{
	return (uint8_t)(a * 7 + (a >> 8) + (a >> 16) + 3);
}
static void transmit(uint8_t cmd, uint8_t len, uint8_t* data)
{
	assert(!len && !data && part->enter && commands < 2);
	assert(cmd == (commands ? part->exit : part->enter));
	assert(offset == (commands ? part->count * part->size : 0));
	commands++;
}
static void receive(uint8_t cmd, uint32_t addr, uint32_t n, uint8_t* data)
{
	assert(commands == !!part->enter && n == 4 && data == cmd_buf + offset);
	assert(offset < part->size * part->count);
	assert(addr == part->start + (offset / part->size)*part->stride + offset%part->size);
	assert(cmd == (part->enter == 0x3a ? 0x03 : 0x48));
	for(unsigned j = 0; j < n; ++j) data[j] = sample(addr+j);
	if(invalid)
	{
		memset(data, 0xff, 4);
#if PLATFORM_RTL8720E
		data[0] = 0x0f;
#else
		data[0] = 0;
#endif
	}
	offset += n;
}

#if PLATFORM_RTL8710C
hal_spic_adaptor_t hal_spic_adaptor;
static void stream(void* a, u32 n, u32 addr, u8* data)
{
	assert(a == &hal_spic_adaptor);
	receive(hal_spic_adaptor.read_cmd, addr, n, data);
}
static void tx(phal_spic_adaptor_t a, u8 cmd, u8 len, u8* data)
{
	assert(a == &hal_spic_adaptor);
	transmit(cmd, len, data);
}
const hal_flash_func_stubs_t hal_flash_stubs = {.hal_flash_stream_read=stream};
const hal_spic_func_stubs_t hal_spic_stubs = {.spic_tx_cmd=tx};
const utility_func_stubs_t utility_stubs = {.memcpy=memcpy, .memset=memset};
#else
FLASH_InitTypeDef flash_init_para;
void FLASH_SetSpiMode(FLASH_InitTypeDef* p, uint8_t mode)
{
	assert(p == &flash_init_para && switches < 2);
	assert(mode == (switches ? 2 : 0));
	assert(offset == (switches ? part->count * part->size : 0));
	switches++;
}
void FLASH_RxData(uint8_t cmd, uint32_t addr, uint32_t n, uint8_t* data)
{
	assert(switches == 1);
	receive(cmd, addr, n, data);
}
void FLASH_TxCmd(uint8_t cmd, uint8_t len, uint8_t* data)
{
	assert(switches == (commands ? 2 : 0));
	transmit(cmd, len, data);
}
#endif

#if PLATFORM_RTL8710B
// Only the ROM call boundary and returned bytes are tested.
static unsigned expected;
void sha256(const unsigned char* p, size_t len, unsigned char out[32], int is224)
{
	assert(p == cmd_buf + 3 && len == expected && !is224 && !((uintptr_t)out & 7));
	for(unsigned j = 0; j < 32; ++j) out[j] = sample(j);
}
#endif

#if PLATFORM_RTL8710B || PLATFORM_RTL8720D
#if PLATFORM_RTL8710B
#define MAP_BYTES 512U
#else
#define MAP_BYTES 1024U
#endif
__typeof__(EFUSE_LogicalMap_Read(cmd_buf)) EFUSE_LogicalMap_Read(uint8_t* out)
{
	assert(out == cmd_buf);
	if(failed) return 0;
	for(unsigned j = 0; j < MAP_BYTES; ++j) out[j] = sample(j);
	return 1;
}
#elif PLATFORM_RTL8721DA
#define MAP_BYTES 1024U
__typeof__(OTP_LogicalMap_Read(cmd_buf, 0, 0)) OTP_LogicalMap_Read(uint8_t* out, uint32_t addr, uint32_t len)
{
	assert(out == cmd_buf && !addr && len == MAP_BYTES);
	if(failed) return 0;
	for(unsigned j = 0; j < len; ++j) out[j] = sample(j);
	return 1;
}
#elif PLATFORM_RTL8720E
static OTPC_TypeDef model;
static uint32_t power, wait_count;
static const uint8_t records[] = {3,0x70,0x42,0x10, 0xff,0xff,0xff,0xff};
#undef HAL_READ32
#undef HAL_WRITE32
#undef OTPC_DEV
#define OTPC_DEV (&model)
#define HAL_READ32(base,reg) (assert((reg) == REG_AON_PWC), power)
#define HAL_WRITE32(base,reg,v) do { assert((reg) == REG_AON_PWC); power = (v); } while(0)
void DelayUs(uint32_t us)
{
	assert(us == 5 && (power & AON_BIT_PWC_AON_OTP));
	unsigned a = model.OTPC_OTP_AS >> 8;
	assert(a < sizeof(records));
	if(++wait_count % 3 == 0 && failed != a+1)
		model.OTPC_OTP_AS |= OTPC_BIT_EF_RD_WR_NS | records[a];
}
#endif

#include "rtl_reads.inc"

int main(void)
{
#if PLATFORM_RTL8710C
	char a[32];
	assert(fixture_memset(a, -1, sizeof(a)) == a);
	assert(fixture_memcpy(a+3, "stub", 4) == a+3);
	assert((uint8_t)a[2] == 255 && (uint8_t)a[7] == 255 && !memcmp(a+3,"stub",4));
	hal_spic_adaptor.read_cmd = 3;
#else
	flash_init_para.FLASH_cur_bitmode = 2;
#endif
	for(unsigned i = 0; i < sizeof(cases)/sizeof(*cases); ++i)
	{
		part = &cases[i];
		flash_id = part->id;
#if PLATFORM_RTL8710C
		const unsigned last = 0; // ROM stream API has no failure status.
#else
		const unsigned last = 1;
#endif
		for(invalid = 0; invalid <= last; ++invalid)
		{
			offset = commands = switches = 0;
			memset(cmd_buf, 0x5c, sizeof(cmd_buf));
			int len = part->count * part->size;
			assert(read_otp() == (invalid ? -1 : len));
			assert(commands == (part->enter ? 2 : 0) && offset == len);
			assert(cmd_buf[len] == 0x5c);
#if PLATFORM_RTL8710C
			assert(hal_spic_adaptor.read_cmd == 3);
#else
			assert(switches == 2);
#endif
			if(!invalid)
				for(unsigned b = 0; b < part->count; ++b)
					for(unsigned j = 0; j < part->size; ++j)
						assert(cmd_buf[b*part->size+j] == sample(part->start+b*part->stride+j));
		}
	}
	flash_id = 0;
	assert(!read_otp());
#if PLATFORM_RTL8710B
	for(expected = 0; expected <= 1200; expected += 7)
	{
		assert(sha256_memory_hardware((uintptr_t)(cmd_buf+3), expected) == 1);
		for(unsigned i = 0; i < 32; ++i) assert(cmd_buf[i] == sample(i));
	}
#endif
#ifdef MAP_BYTES
	memset(cmd_buf, 0x71, sizeof(cmd_buf));
	assert(read_efuse() == MAP_BYTES && cmd_buf[MAP_BYTES] == 0x71);
	for(unsigned i = 0; i < MAP_BYTES; ++i) assert(cmd_buf[i] == sample(i));
#if PLATFORM_RTL8720D || PLATFORM_RTL8721DA
	failed = 1;
	assert(read_efuse() < 0);
#endif
#elif PLATFORM_RTL8720E
	uint8_t value = 0;
	assert(OTP_Read8(OTP_REAL_CONTENT_LEN, &value) < 0 && value == 255 && !power);
	assert(read_efuse() == 1024 && wait_count == 24);
	for(unsigned i = 0; i < 1024; ++i) assert(cmd_buf[i] == (i == 3 ? 0x42 : 0xff));
	for(failed = 1; failed <= sizeof(records); ++failed)
	{
		wait_count = 0;
		assert(read_efuse() == -1 && wait_count == (failed-1)*3 + OTP_POLL_TIMES);
	}
#endif
}
