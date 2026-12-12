#include "kv.h"
#include "../littlefs/lfs.h"

extern lfs_t g_lfs;
extern struct lfs_config g_nor_lfs_cfg;
extern const uint32_t LFS_FLASH_SIZE;
int DiagSnPrintf(char* buf, size_t size, const char* fmt, ...);

/* The command loop serializes all KV operations. */
static char path[MAX_KEY_LENGTH + 2];
static lfs_file_t file;
static uint8_t file_cache[RTL_KV_CACHE_SIZE] __attribute__((aligned(8)));
static const struct lfs_file_config file_config = { .buffer = file_cache };

static int make_path(const char* key)
{
	if(strlen(key) > MAX_KEY_LENGTH - 3)
		return 0;
	DiagSnPrintf(path, sizeof(path), "KV/%s", key);
	return 1;
}

/* Never format unknown data. Only an explicit SET can initialise erased storage. */
static int partition_blank(const struct lfs_config* cfg)
{
	for(lfs_block_t b = 0; b < cfg->block_count; ++b)
	{
		for(lfs_off_t off = 0; off < cfg->block_size; off += sizeof(file_cache))
		{
			if(cfg->read(cfg, b, off, file_cache, sizeof(file_cache))) return 0;
			for(unsigned i = 0; i < sizeof(file_cache); ++i)
				if(file_cache[i] != 0xff) return 0;
		}
	}
	return 1;
}

int rt_kv_unmount(void)
{
	return lfs_unmount(&g_lfs);
}

int rt_kv_mount(int writing)
{
	struct lfs_config* cfg = &g_nor_lfs_cfg;
	cfg->block_count = LFS_FLASH_SIZE / cfg->block_size;
	int ret = lfs_mount(&g_lfs, cfg);
	if(writing && ret == LFS_ERR_NOTFMT && partition_blank(cfg))
	{
		ret = lfs_format(&g_lfs, cfg);
		if(!ret) ret = lfs_mount(&g_lfs, cfg);
	}
	if(ret || !writing) return ret;
	ret = lfs_mkdir(&g_lfs, "KV");
	if(ret == LFS_ERR_EXIST) return 0;
	if(ret) rt_kv_unmount();
	return ret;
}

int32_t rt_kv_set(const char* key, const void* val, int32_t len)
{
	if(!make_path(key)) return -1;
	int ret = lfs_file_opencfg(&g_lfs, &file, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &file_config);
	if(ret < 0) return ret;
	int written = lfs_file_write(&g_lfs, &file, val, len);
	ret = lfs_file_close(&g_lfs, &file); /* also commits pending metadata */
	if(written != len) return written < 0 ? written : LFS_ERR_IO;
	if(ret < 0) return ret;

	/* The underlying ROM program call has no useful completion status. */
	ret = lfs_file_opencfg(&g_lfs, &file, path, LFS_O_RDONLY, &file_config);
	if(ret < 0) return ret;
	uint8_t check[64];
	if(lfs_file_size(&g_lfs, &file) != len) ret = LFS_ERR_IO;
	for(int32_t pos = 0; !ret && pos < len; pos += sizeof(check))
	{
		int n = len - pos;
		if(n > (int)sizeof(check)) n = sizeof(check);
		if(lfs_file_read(&g_lfs, &file, check, n) != n ||
			memcmp(check, (const uint8_t*)val + pos, n)) ret = LFS_ERR_IO;
	}
	int closed = lfs_file_close(&g_lfs, &file);
	return ret ? ret : closed;
}

int32_t rt_kv_get(const char* key, void* buffer, int32_t len)
{
	if(!make_path(key)) return -1;
	int ret = lfs_file_opencfg(&g_lfs, &file, path, LFS_O_RDONLY, &file_config);
	if(ret < 0) return ret;
	int got = lfs_file_read(&g_lfs, &file, buffer, len);
	ret = lfs_file_close(&g_lfs, &file);
	if(got != len) return got < 0 ? got : LFS_ERR_IO;
	return ret;
}

int32_t rt_kv_size(const char* key)
{
	if(!make_path(key)) return -1;
	struct lfs_info info;
	int ret = lfs_stat(&g_lfs, path, &info);
	if(ret >= 0)
		ret = info.size;
	return ret;
}
