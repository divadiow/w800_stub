// Check the vendor API boundary. A failed call cannot publish a digest.
#include <assert.h>
#include <stdint.h>
#include <string.h>

#ifndef PLATFORM_RTL8710C
#define PLATFORM_RTL8710C 0
#endif
static unsigned calls, fail, bytes;
static uint8_t cmd_buf[32];
static int begin(void)
{
	bytes = 0;
	return ++calls == fail ? -5 : 0;
}
static int add(const uint8_t* src, unsigned len)
{
	assert((uintptr_t)src == 0x08000001U + bytes);
	assert(len && len <= (PLATFORM_RTL8710C ? 65536U : 262144U));
	bytes += len;
	return ++calls == fail ? -8 : 0;
}
static int finish(uint8_t* out)
{
	memset(out, 0xaa, 32);
	return ++calls == fail ? -1 : 0;
}
typedef struct { int dummy; } hw_sha_context;
#define WATCHDOG_REFRESH() ((void)0)
#define hal_crypto_sha2_256_init() begin()
#define hal_crypto_sha2_256_update(p,n) add(p,n)
#define hal_crypto_sha2_256_final(out) finish(out)
#define rtl_crypto_sha2_init(m,c) begin()
#define rtl_crypto_sha2_update(p,n,c) add(p,n)
#define rtl_crypto_sha2_final(out,c) finish(out)
#include "rtl_digest.inc"

int main(void)
{
	unsigned len = (PLATFORM_RTL8710C ? 65536U : 262144U) * 2 + 1;
	for(fail = 0; fail <= 5; ++fail)
	{
		calls = 0;
		memset(cmd_buf, 0x55, sizeof(cmd_buf));
		assert(sha256_memory_hardware(0x08000001, len) == (fail ? -1 : 1));
		assert(calls == (fail ? fail : 5));
		if(!fail) assert(bytes == len);
		for(unsigned i = 0; i < 32; i++) assert(cmd_buf[i] == (fail ? 0x55 : 0xaa));
	}
}
