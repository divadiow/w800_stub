#include "stub_miniz.h"
#include "../platforms/hal_generic.h"
#include <stdio.h>
#include <assert.h>

uint8_t cmd_buf[BUF_SIZE], src[1048576];
int stub_flash_read(void* dest, uint32_t off, size_t len)
{
	assert(off + len <= sizeof(src));
	memcpy(dest, src + off, len);
	return 1;
}
static int emit(void* ctx, const uint8_t* p, uint32_t n)
{
	return ctx && fwrite(p, 1, n, stdout) == n;
}
int main(void)
{
	assert(fread(src, 1, sizeof(src), stdin) == sizeof(src));
	for(int level = 1; level <= 5; level += 4)
	{
		assert(!stub_miniz_deflate_raw(NULL, 16384, level, emit, NULL));
		const unsigned lengths[] = {0, 1, 4096, 16383, 16384, 16385, 32768, sizeof(src)};
		for(unsigned i = 0; i < sizeof(lengths)/sizeof(*lengths); ++i)
			assert(stub_miniz_deflate_raw(NULL, lengths[i], level, emit, src));
	}
}
