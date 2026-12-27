// Compare the freestanding C routines to libc, including guard bytes.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define memset stub_memset
#define memcpy stub_memcpy
#include "../src/libc.c"
#undef memset
#undef memcpy

int main(void)
{
	static const int values[] = {0, 1, 127, 128, 255, -1, -257, 256, 0x101, 0x12345};
	unsigned char model[272], actual[272], src[272];
	for(unsigned i = 0; i < sizeof(src); ++i) src[i] = i * 17;
	for(unsigned n = 0; n <= 257; n++)
		for(unsigned dst = 0; dst < 4; dst++)
		{
			for(unsigned from = 0; from < 4; from++)
			{
				memset(model, 0x82, sizeof(model));
				memset(actual, 0x82, sizeof(actual));
				memcpy(model + dst, src + from, n);
				assert(stub_memcpy(actual + dst, src + from, n) == actual + dst);
				assert(!memcmp(model, actual, sizeof(model)));
			}
			for(unsigned i = 0; i < sizeof(values) / sizeof(*values); ++i)
			{
				memset(model, 0xa5, sizeof(model));
				memset(actual, 0xa5, sizeof(actual));
				memset(model + dst, values[i], n);
				assert(stub_memset(actual + dst, values[i], n) == actual + dst);
				assert(!memcmp(model, actual, sizeof(model)));
			}
		}
	puts("Freestanding memcpy/memset alignment, guards and byte conversion passed");
}
