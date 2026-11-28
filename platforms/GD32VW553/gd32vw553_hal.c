#include "../hal_generic.h"

int sha256_memory_hardware(uint32_t addr, uint32_t len)
{
	const uint8_t* input = (const uint8_t*)(uintptr_t)addr;
	uint32_t tail = len % 4;

	GD32_RCU_AHB2RST |= GD32_RCU_HAU;
	GD32_RCU_AHB2RST &= ~GD32_RCU_HAU;
	GD32_HAU_CONTROL = GD32_HAU_SHA256 | GD32_HAU_BYTE_SWAP;
	GD32_HAU_CONTROL |= GD32_HAU_START;
	GD32_HAU_CONFIG = tail * 8;

	for(uint32_t words = len / 4; words != 0; --words)
	{
		uint32_t word;
		memcpy(&word, input, sizeof(word));
		GD32_HAU_INPUT = word;
		input += sizeof(word);
	}
	if(tail)
	{
		uint32_t word = 0;
		memcpy(&word, input, tail);
		GD32_HAU_INPUT = word;
	}

	GD32_HAU_CONFIG |= GD32_HAU_CALCULATE;
	uint32_t remaining = GD32_HAU_TIMEOUT;
	while(GD32_HAU_STATUS & GD32_HAU_BUSY)
	{
		if(--remaining == 0)
			return 0;
	}

	// Digest registers 5 through 7 live in the extended output bank.
	for(unsigned i = 0; i < 8; ++i)
	{
		uint32_t value = i < 5 ? GD32_HAU_DIGEST(i) : GD32_HAU_DIGEST_EXT(i - 5);
		cmd_buf[4 * i + 0] = value >> 24;
		cmd_buf[4 * i + 1] = value >> 16;
		cmd_buf[4 * i + 2] = value >> 8;
		cmd_buf[4 * i + 3] = value;
	}
	return 1;
}

void rf_efuse_map_get(uint8_t map[64])
{
	uint8_t raw[64];

	for(int i = 0; i < 64; i++)
		raw[i] = RF_EFUSE_BASE[i];

	memset(map, 0, 64);

	int pos = 0;

	while(pos < 64)
	{
		uint8_t hdr = raw[pos++];

		if(hdr == 0xFF)
			break;

		uint8_t block = hdr >> 4;
		uint8_t bitmap = hdr & 0x0F;

		for(int i = 0; i < 4; i++)
		{
			if(bitmap & (1U << i))
			{
				if(pos >= 64)
					return;

				uint8_t index = block * 4 + i;

				if(index < 64)
					map[index] = raw[pos++];
			}
		}
	}
}

int read_efuse(void)
{
	rf_efuse_map_get(cmd_buf);
	return 64;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0xFFDC26B5); // GD32VW553
	WRITE_REG32(cmd_buf + 4, GD32_FMC_PID0);
	WRITE_REG32(cmd_buf + 8, GD32_FMC_PID1);
	return 12;
}

void _premain_init(void)
{
	GD32_RCU_AHB2EN |= GD32_RCU_HAU;
	GD32_RCU_AHB1EN |= GD32_RCU_CRC | GD32_RCU_DMA;
	__asm volatile ("csrci mstatus, 8" ::: "memory");
}

void _postmain_fini(int status)
{
	(void)status;
}
