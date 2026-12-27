#ifndef XR809_HAL_H
#define XR809_HAL_H

#include "../xr_spi.h"

#ifndef XR809_NO_ROM_SHA256
#define PLATFORM_SUPPORTS_SHA256
/* v1 uses a byte count, a partial block length, 128 bytes of scratch
 * and eight digest words. ROM functions have no status return. */
struct sha256_state
{
	uint32_t count, partial;
	uint8_t scratch[128];
	uint32_t digest[8];
};
_Static_assert(sizeof(struct sha256_state) == 168, "XR809 ROM hash context");

void sha256_init(struct sha256_state* state);
int sha256_process(struct sha256_state* state, const uint8_t* data, uint32_t len);
int sha256_done(struct sha256_state* state, uint8_t* out);
#endif
#endif
