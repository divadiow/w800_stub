#include "hal_generic.h"

// XR809/872/806 SDK hal_crypto.c, CPU-fed SHA256. The CE consumes padded
// blocks as little-endian FIFO words and exposes the digest in two banks.
#define CE_GATE       REG32(0x40040404U)
#define CE_RESET      REG32(0x40040408U)
#define CE_MCLK       REG32(0x4004042CU)
#define CE_BUS_BIT    (1U << 2)
#define CE_CTL        REG32(0x40004000U)
#define CE_FCSR       REG32(0x40004044U)
#define CE_ICSR       REG32(0x40004048U)
#define CE_RXFIFO     REG32(0x40004200U)
#define CE_SHA256     ((6U << 4) | 1U)
#define CE_END        (1U << 2)
#define CE_RX_READY   (1U << 30)
#define CE_HASH_DONE  (1U << 11)
#define CE_POLLS      10000U

int sha256_memory_hardware(uint32_t off, uint32_t len)
{
	if(!range_is_within(off, len, 0, flash_size)) return -1;

	// Reset between requests, including after a stalled FIFO. Use undivided
	// HFCLK as on SPI0 so the CE stays below 80 MHz without assuming a PLL.
	CE_MCLK = 0;
	CE_GATE &= ~CE_BUS_BIT;
	CE_RESET &= ~CE_BUS_BIT;
	CE_RESET |= CE_BUS_BIT;
	CE_GATE |= CE_BUS_BIT;
	CE_MCLK = 1U << 31;
	CE_CTL = CE_SHA256;

	int result = -1;
	uint32_t total = len;
	while(len)
	{
		// Whole blocks until the final read. Leave room for two pad blocks.
		_Static_assert(BUF_SIZE >= 4096 + 128, "XR SHA256 buffer");
		uint32_t n = MIN(len, 4096U);
		if(!stub_flash_read(cmd_buf, off, n)) goto out;
		off += n;
		len -= n;
		if(!len)
		{
			uint32_t padded = (n + 9U + 63U) & ~63U;
			cmd_buf[n] = 0x80;
			memset(cmd_buf + n + 1, 0, padded - n - 9);
			for(unsigned i = 0; i < 8; i++)
				cmd_buf[padded - i - 1] = ((uint64_t)total << 3) >> (8 * i);
			n = padded;
		}
		for(uint32_t i = 0; i < n; i += 4)
		{
			for(uint32_t polls = CE_POLLS; !(CE_FCSR & CE_RX_READY); )
				if(!--polls) goto out;
			CE_RXFIFO = load_le32(cmd_buf + i);
		}
	}
	CE_CTL = CE_SHA256 | CE_END;
	for(uint32_t polls = CE_POLLS; !(CE_ICSR & CE_HASH_DONE); )
		if(!--polls) goto out;
	// cmd_buf is word-aligned. Read MD0..4 and MD5..7 directly, as in
	// CE_Hash_Calc, without eight out-of-line memcpy calls.
	alias_u32* digest = (alias_u32*)(void*)cmd_buf;
	for(unsigned i = 0; i < 5; i++)
		digest[i] = REG32(0x4000404CU + 4*i);
	for(unsigned i = 0; i < 3; i++)
		digest[i + 5] = REG32(0x400040A0U + 4*i);
	result = 1;
out:
	CE_CTL = 0;
	CE_MCLK = 0;
	CE_GATE &= ~CE_BUS_BIT;
	return result;
}
