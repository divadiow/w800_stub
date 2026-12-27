// NOR contents are visible to mapped reads only after a cache operation.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "littlefs/lfs.h"
#include "rtl_kv/kv.h"

enum { SIZE = 4 * 1024 * 1024, EraseChip = 0, EraseBlock, EraseSector };
static uint8_t nor[SIZE], mapped[SIZE] __attribute__((aligned(32)));
static uint32_t flash_size = SIZE;
static int drop, programs, sectors, blocks, flushes;
typedef uint32_t alias_u32 __attribute__((may_alias));
#define FLASH_BASE ((uint32_t)(uintptr_t)mapped)
#define REG32(a) (*(uint32_t*)(uintptr_t)(a))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define WATCHDOG_REFRESH() ((void)0)

static void program(uint32_t off, uint32_t len, const uint8_t* data)
{
	assert(len && off < SIZE && len <= SIZE - off && (off % 256) + len <= 256);
#if PLATFORM_RTL8710B
	assert(!(off % 4) && (len == 4 || len == 12));
#endif
	++programs;
	if(!drop)
		for(uint32_t i = 0; i < len; ++i) nor[off+i] &= data[i];
}

static void FLASH_Erase(uint32_t what, uint32_t off)
{
	assert(what == EraseChip || what == EraseBlock || what == EraseSector);
	uint32_t len = what == EraseChip ? SIZE : what == EraseBlock ? 65536 : 4096;
	assert(!(off % len) && off <= SIZE - len);
	sectors += what == EraseSector;
	blocks += what == EraseBlock;
	if(!drop) memset(nor + off, 255, len);
}

#if PLATFORM_RTL8710B
#define FLASH_TxData12B program
static void Cache_Flush(void) { memcpy(mapped, nor, SIZE); ++flushes; }
#elif PLATFORM_RTL8710C
static int hal_spic_adaptor;
static void tx(void* ctx, uint32_t n, uint32_t a, uint8_t* p) { program(a, n, p); }
static void sector(void* ctx, uint32_t a) { FLASH_Erase(EraseSector, a); }
static void block(void* ctx, uint32_t a) { FLASH_Erase(EraseBlock, a); }
static void chip(void* ctx) { FLASH_Erase(EraseChip, 0); }
static const struct {
	void (*hal_flash_page_program)(void*, uint32_t, uint32_t, uint8_t*);
	void (*hal_flash_sector_erase)(void*, uint32_t);
	void (*hal_flash_64k_block_erase)(void*, uint32_t);
	void (*hal_flash_chip_erase)(void*);
} hal_flash_stubs = {tx, sector, block, chip};
static void dcache_invalidate_by_addr(void* p, uint32_t n)
{
	uint32_t off = (uintptr_t)p - FLASH_BASE;
	assert(n && off <= SIZE - n);
	memcpy(mapped + off, nor + off, n);
	++flushes;
}
#else
#define LFS_FLASH_BASE_ADDR (FLASH_BASE + 0x3e0000U)
#define FLASH_TxData256B program
#define FLASH_TxData program
static uint32_t lines[SIZE / 32], set_indices[128], nlines, nsets, selector;
#define SCB_CCSIDR ((63U << 13) | (1U << 3)) // 64 sets, two ways
#define SCB_CSSELR selector
#define SCB_DCIMVAC lines[nlines++]
#define SCB_DCCISW set_indices[nsets++]
#define DSB() ((void)0)
static void ISB(void)
{
	for(unsigned i = 0; i < nlines; i++)
	{
		unsigned off = lines[i] - FLASH_BASE;
		assert(!(off % 32) && off <= SIZE - 32);
		if(i) assert(lines[i] == lines[i-1] + 32);
		memcpy(mapped + off, nor + off, 32);
	}
	if(nsets)
	{
		assert(!selector && nsets == 128);
		for(unsigned i = 0; i < nsets; i++)
			assert(set_indices[i] == (((63U - i/2) << 5) | ((1U - i%2) << 31)));
		memcpy(mapped, nor, SIZE);
	}
	++flushes;
	nlines = nsets = 0;
}
#endif

int flash_erase_range(uint32_t src, uint32_t len);
#include "realtek.inc"

int main(void)
{
	assert((uintptr_t)mapped == FLASH_BASE);
	uint8_t buf[1024] __attribute__((aligned(4)));
	for(unsigned i = 0; i < sizeof(buf); ++i) buf[i] = 255U - i % 251;
	memset(nor, 0x56, SIZE);
	memset(mapped, 0x56, SIZE);
	// Consecutive sectors, one whole block, and one trailing sector.
	assert(flash_erase_checked(0xe000, 0x13000));
	assert(blocks == 1 && sectors == 3);
	assert(mapped[0xdfff] == 0x56 && mapped[0x21000] == 0x56);
	assert(flash_program_checked(0xff00, buf));
	assert(!memcmp(mapped + 0xff00, buf, 256));
	drop = 1;
	assert(!flash_program_checked(0x10000, buf));
	assert(!flash_erase_checked(0xf000, 4096));
	drop = 0;
	assert(flash_erase_checked(SIZE - 4096, 4096));
	assert(flash_program_checked(SIZE - 256, buf));
	assert(flash_erase_chip() && flash_blank(0, SIZE));
#if PLATFORM_RTL8710B || PLATFORM_RTL8720E || PLATFORM_RTL8721DA
	for(unsigned off = 249; off < 259; ++off)
	{
		unsigned n = off + 16, start = 1024 * off + off;
		assert(FLASH_WriteStream(start, n, buf));
		assert(!memcmp(mapped + start, buf, n));
		assert(mapped[start - 1] == 255 && mapped[start + n] == 255);
	}
	int before = programs;
	assert(FLASH_WriteStream(0, 0, buf) && programs == before);
#endif
#if PLATFORM_RTL8720E || PLATFORM_RTL8721DA
	struct lfs_config cfg = {.block_size=4096, .block_count=32};
	uint8_t copy[1024];
	assert(!lfs_nor_prog(&cfg, 31, 3073, buf, 1023));
	assert(!lfs_nor_read(&cfg, 31, 3073, copy, 1023) && !memcmp(buf, copy, 1023));
	drop = 1;
	assert(lfs_nor_erase(&cfg, 31) == LFS_ERR_IO);
	assert(lfs_nor_prog(&cfg, 0, 511, buf, 23) == LFS_ERR_IO);
	drop = 0;
	assert(!lfs_nor_erase(&cfg, 31));
	assert(flash_blank(SIZE - 4096, 4096));
	assert(lfs_nor_prog(&cfg, 31, 4095, buf, 2) == LFS_ERR_IO);
	assert(lfs_nor_read(&cfg, 31, 4095, copy, 2) == LFS_ERR_IO);
	assert(lfs_nor_erase(&cfg, 32) == LFS_ERR_IO);
	// Real LittleFS and KV with the driver's callbacks, including a lost write.
	assert(rt_kv_mount(0) < 0);
	assert(!rt_kv_mount(1));
	assert(!rt_kv_set("test", buf, sizeof(buf)));
	assert(!rt_kv_unmount());
	assert(!rt_kv_mount(1));
	drop = 1;
	buf[0] ^= 1;
	assert(rt_kv_set("test", buf, sizeof(buf)) < 0);
	buf[0] ^= 1;
	drop = 0;
	assert(!rt_kv_unmount());
	assert(!rt_kv_mount(0));
	assert(!rt_kv_get("test", copy, sizeof(copy)) && !memcmp(copy, buf, sizeof(buf)));
	assert(!rt_kv_unmount());
#endif
	int old_flushes = flushes;
	assert(!flash_erase_range(4, 4096));
	assert(!flash_erase_range(0, 4095));
	assert(!flash_erase_range(0, 4097));
	assert(!flash_erase_range(SIZE, 4096));
	assert(!flash_erase_range(0xfffff000U, 4096));
	assert(!flash_program_page(SIZE, buf));
	assert(!flash_program_page(1, buf));
	assert(old_flushes == flushes);
}
