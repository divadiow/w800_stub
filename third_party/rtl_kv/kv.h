#include <stdint.h>
#define MAX_KEY_LENGTH 256
#define RTL_KV_CACHE_SIZE 256
int rt_kv_mount(int writing);
int rt_kv_unmount(void);
int32_t rt_kv_set(const char *key, const void *val, int32_t len);
int32_t rt_kv_get(const char *key, void *buffer, int32_t len);
int32_t rt_kv_size(const char *key);
