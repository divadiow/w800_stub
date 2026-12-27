/* Exercise the A2 stub wrappers against the ROM's zero-success flash ABI. */
#include <assert.h>
#include "../platforms/hal_generic.h"

uint32_t flash_id, flash_size, Crc32Table[256];
uint8_t cmd_buf[BUF_SIZE];
static unsigned id_err, prog_err, erase_count, erase_err, read_count, read_err;
static unsigned hash_err, updates, finals;
static uint8_t page[FLASH_PAGE_SIZE];

static uint32_t identify(E_SpiIdx_t spi, uint32_t* mfg, uint32_t* type, uint32_t* density)
{
	assert(spi == SPI_IDX_0);
	*mfg = 0xef;
	*type = 0x40;
	*density = 0x15;
	return id_err;
}

static uint32_t erase(E_SpiIdx_t spi, uint32_t off)
{
	assert(spi == SPI_IDX_0 && off == erase_count * FLASH_SECTOR_SIZE);
	return ++erase_count == erase_err;
}

static uint32_t program(E_SpiIdx_t spi, uint32_t off, uint8_t quad, uint32_t len, uint8_t* src)
{
	assert(spi == SPI_IDX_0 && off == FLASH_PAGE_SIZE && quad == 0);
	assert(len == FLASH_PAGE_SIZE && src == page);
	return prog_err;
}

static uint32_t read_block(E_SpiIdx_t spi, uint32_t off, uint8_t quad, uint32_t len, uint8_t* dst)
{
	assert(spi == SPI_IDX_0 && off == 7 + read_count * BUF_SIZE && quad == 0);
	assert(dst == cmd_buf && (len == BUF_SIZE || len == 9));
	if(++read_count == read_err) return 1;
	if(len == 9) memcpy(dst, "123456789", 9);
	else memset(dst, 0xaa, len);
	return 0;
}

T__Hal_Flash_ManufDeviceId _Hal_Flash_ManufDeviceId = identify;
T_Hal_Flash_AddrRead_Internal Hal_Flash_AddrRead_Internal = read_block;
T_Hal_Flash_4KSectorAddrErase_Internal Hal_Flash_4KSectorAddrErase_Internal = erase;
T_Hal_Flash_AddrProgram_Internal Hal_Flash_AddrProgram_Internal = program;

/* The separate ROM test verifies the digest. Here we model only its return values. */
int tc_sha256_init(TCSha256State_t ctx)
{
	assert(ctx);
	return hash_err != 1;
}
int tc_sha256_update(TCSha256State_t ctx, const uint8_t* data, size_t len)
{
	assert(ctx && data == cmd_buf && len == (updates ? 9 : BUF_SIZE));
	updates++;
	return hash_err != 2;
}
int tc_sha256_final(uint8_t* hash, TCSha256State_t ctx)
{
	assert(ctx && updates == 2);
	finals++;
	memset(hash, 0x5a, 32);
	return hash_err != 3;
}

#include "opl_flash.inc"

int main(void)
{
	flash_init();
	assert(flash_id == 0x1540ef);
	id_err = 1;
	flash_init();
	assert(!flash_id);

	flash_size = 3 * FLASH_SECTOR_SIZE;
	assert(!flash_program_page(1, page) && !flash_program_page(flash_size, page));
	assert(flash_program_page(FLASH_PAGE_SIZE, page));
	prog_err = 1;
	assert(!flash_program_page(FLASH_PAGE_SIZE, page));
	assert(!flash_erase_range(4, FLASH_SECTOR_SIZE) && !flash_erase_range(0, 1));
	assert(!flash_erase_range(0xfffff000U, 8192) && !erase_count);
	assert(flash_erase_chip() && erase_count == 3);
	erase_count = 0;
	erase_err = 2;
	assert(!flash_erase_chip() && erase_count == 2);

	flash_size = 1U << 25;
	assert(!flash_erase_chip() && erase_count == 2);
	assert(!flash_program_page(1U << 24, page));
	assert(!stub_flash_read(cmd_buf, (1U << 24) - 1, 2));
	assert(!read_count);

	flash_size = 1U << 21;
	for(unsigned i = 0; i < 256; i++)
	{
		uint32_t r = i;
		for(unsigned b = 0; b < 8; b++) r = (r >> 1) ^ ((r & 1) ? 0xedb88320U : 0);
		Crc32Table[i] = r;
	}
	uint32_t crc;
	assert(crc32_memory(7, 9, &crc) && crc == 0xcbf43926U);
	read_count = 0;
	read_err = 2;
	assert(!crc32_memory(7, BUF_SIZE + 9, &crc) && crc == 0xcbf43926U && read_count == 2);
	read_count = 0;
	assert(sha256_memory_hardware(7, BUF_SIZE + 9) < 0 && updates == 1 && !finals);
	read_err = 0;
	for(hash_err = 0; hash_err <= 3; hash_err++)
	{
		read_count = updates = finals = 0;
		int status = sha256_memory_hardware(7, BUF_SIZE + 9);
		assert(hash_err ? status < 0 : status == 1);
		assert(finals == (hash_err == 0 || hash_err == 3));
		if(!hash_err) for(unsigned i = 0; i < 32; i++) assert(cmd_buf[i] == 0x5a);
	}
	puts("OPL1000A2 flash status, bounds, CRC and SHA error paths passed");
}
