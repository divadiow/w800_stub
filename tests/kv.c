#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include "littlefs/lfs.h"
#include "rtl_kv/kv.h"

static uint8_t image[32][4096], read_cache[256], prog_cache[256], lookahead[8];
static unsigned writes, fail;
lfs_t g_lfs;
const uint32_t LFS_FLASH_SIZE = sizeof(image);

int DiagSnPrintf(char* buf, size_t size, const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int r = vsnprintf(buf, size, fmt, args);
	va_end(args);
	return r;
}

static int read_block(const struct lfs_config* c, lfs_block_t b, lfs_off_t off, void* dst, lfs_size_t len)
{
	assert(b < 32 && off + len <= 4096);
	memcpy(dst, image[b] + off, len);
	return 0;
}

static int program(const struct lfs_config* c, lfs_block_t b, lfs_off_t off, const void* src, lfs_size_t len)
{
	assert(b < 32 && off + len <= 4096);
	writes++;
	if(fail) return LFS_ERR_IO;
	for(unsigned i = 0; i < len; i++) image[b][off + i] &= ((const uint8_t*)src)[i];
	return 0;
}

static int erase(const struct lfs_config* c, lfs_block_t b)
{
	assert(b < 32);
	writes++;
	if(fail) return LFS_ERR_IO;
	memset(image[b], 0xff, 4096);
	return 0;
}

static int sync_disk(const struct lfs_config* c) { return 0; }

struct lfs_config g_nor_lfs_cfg = {
	.read = read_block, .prog = program, .erase = erase, .sync = sync_disk,
	.read_size = 1, .prog_size = 1, .block_size = 4096, .block_cycles = 100,
	.cache_size = 256, .lookahead_size = 8, .read_buffer = read_cache,
	.prog_buffer = prog_cache, .lookahead_buffer = lookahead,
};

int main(void)
{
	memset(image, 0xff, sizeof(image));
	assert(rt_kv_mount(0) < 0 && !writes);
	image[31][4095] = 0x5a;
	assert(rt_kv_mount(0) < 0 && rt_kv_mount(1) < 0 && !writes);
	image[31][4095] = 0xff;
	assert(rt_kv_mount(1) == 0 && writes);
	uint8_t value[3584], got[3584];
	memset(value, 0x5a, sizeof(value));
	assert(!rt_kv_set("ObkCfg", value, sizeof(value)));
	assert(!rt_kv_unmount());
	writes = 0;
	assert(!rt_kv_mount(0));
	assert(rt_kv_size("ObkCfg") == sizeof(value));
	assert(!rt_kv_get("ObkCfg", got, sizeof(got)));
	assert(!memcmp(got, value, sizeof(value)));
	assert(!rt_kv_unmount() && !writes);
	assert(!rt_kv_mount(1));
	value[0] = 0x33;
	fail = 1;
	assert(rt_kv_set("ObkCfg", value, sizeof(value)) < 0);
	fail = 0;
	assert(!rt_kv_unmount());
	assert(!rt_kv_mount(0));
	assert(!rt_kv_get("ObkCfg", got, sizeof(got)) && got[0] == 0x5a);
	assert(rt_kv_get("ObkCfg", got, sizeof(got) + 1) < 0);
	assert(!rt_kv_unmount());
	puts("Realtek KV OK");
}
