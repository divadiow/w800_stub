#include "../hal_generic.h"
#include "ln882x_flash_hal.h"

// A controller timeout invalidates the session. Do not issue further commands
// until the driver is initialised again.
static bool flash_fault;

static void invalidate_flash(void)
{
	// Mapped CRC and compressed uploads skip the SSI read function.
	// Remove their advertised range as well as blocking future SSI traffic.
	flash_fault = true;
	flash_id = flash_size = 0;
}

static bool wait_bits(volatile uint32_t* reg, uint32_t mask, uint32_t expected)
{
	if(flash_fault) return false;
	for(uint32_t polls = 0; polls < 1000000U; ++polls)
		if((*reg & mask) == expected) return true;
	invalidate_flash();
	return false;
}

static void cache_disable(void)
{
	if(!wait_bits(&LN_CACHE_CONTROL, LN_CACHE_FILLING, 0)) return;
	LN_CACHE_CONTROL &= ~1u;
	LN_SSI_ENABLE = 0;
}

static void cache_enable(void)
{
	if(flash_fault) return;
	LN_SSI_ENABLE = 0;
#if PLATFORM_LN882H
	LN_SSI_DIVIDER = 2;
#else
	LN_SSI_DIVIDER = 4;
#endif
	LN_SSI_SAMPLE = 1;
	LN_SSI_CTRL0 = LN_SSI_QUAD | LN_SSI_FRAME_32 | LN_SSI_RX_ONLY;
	LN_SSI_CTRL1 = 7; // Eight words per cache line.
	LN_SSI_SPI_CONTROL = (8 << 11) | (2 << 8) | (6 << 2);
	LN_SSI_INT_MASK = 0;
	LN_SSI_SELECT = 1;
	LN_SSI_ENABLE = 1;

	LN_CACHE_FLASH = 0;
	LN_CACHE_DATA = LN_SSI_DATA_ADDR;
	LN_CACHE_COMMAND = (2 << 16) | FLASH_QUAD_READ;
	LN_CACHE_CONTROL |= 1;
	LN_CACHE_FLUSH_ALL |= 1;
	LN_CACHE_FLUSH |= 1;
	LN_FLASH_MAP |= 1;
	if(!wait_bits(&LN_CACHE_FLUSH, 1, 0)) return;
}

static void spi_end(void)
{
	if(!wait_bits(&LN_SSI_STATUS, LN_SSI_TX_EMPTY, LN_SSI_TX_EMPTY)) return;
	if(!wait_bits(&LN_SSI_STATUS, LN_SSI_BUSY, 0)) return;
	LN_SSI_ENABLE = 0;
#if PLATFORM_LN882H
	LN_SSI_DIVIDER = 4;
#endif
}

static void spi_read(const uint8_t* command, uint32_t command_len, uint8_t* data, uint32_t len)
{
	if(flash_fault) return;
#if PLATFORM_LN882H
	LN_SSI_DIVIDER = 16;
#endif
	LN_SSI_SELECT = 0;
	LN_SSI_CTRL0 = LN_SSI_FRAME_8 | LN_SSI_EEPROM_READ;
	LN_SSI_CTRL1 = len - 1;
#if PLATFORM_LN882H
	LN_SSI_SELECT = 1;
#endif
	LN_SSI_ENABLE = 1;

	while(command_len--) LN_SSI_DATA = *command++;
#if PLATFORM_LN8825
	// Queue the command before selecting flash on LN8825.
	LN_SSI_SELECT = 1;
#endif
	if(!wait_bits(&LN_SSI_STATUS, LN_SSI_TX_EMPTY, LN_SSI_TX_EMPTY)) return;
	while(len--)
	{
		if(!wait_bits(&LN_SSI_STATUS, LN_SSI_RX_READY, LN_SSI_RX_READY)) return;
		*data++ = (uint8_t)LN_SSI_DATA;
	}
	spi_end();
}

static void spi_write(const uint8_t* data, uint32_t len)
{
	if(flash_fault) return;
#if PLATFORM_LN882H
	LN_SSI_DIVIDER = 16;
#endif
	LN_SSI_SELECT = 0;
	LN_SSI_CTRL0 = LN_SSI_FRAME_8 | LN_SSI_TX_ONLY;
	LN_SSI_ENABLE = 1;
	LN_SSI_SELECT = 1;
	while(len--)
	{
		if(!wait_bits(&LN_SSI_STATUS, LN_SSI_TX_ROOM, LN_SSI_TX_ROOM)) return;
		LN_SSI_DATA = *data++;
	}
	spi_end();
}

static void spi_command(uint8_t opcode)
{
	spi_write(&opcode, 1);
}

static uint8_t flash_status(uint8_t opcode)
{
	uint8_t value = 0;
	spi_read(&opcode, 1, &value, 1);
	return value;
}

#ifndef LN_WIP_POLLS
#define LN_WIP_POLLS 64000000U
#endif

static void flash_wait_ready(void)
{
	for(uint32_t polls = 0; !flash_fault && polls < LN_WIP_POLLS; ++polls)
		if(!(flash_status(FLASH_STATUS1) & FLASH_STATUS_BUSY)) return;
	invalidate_flash();
}

static uint32_t flash_read_id(void)
{
	const uint8_t opcode = FLASH_JEDEC;
	uint8_t id[3] = {0};
	spi_read(&opcode, 1, id, sizeof(id));
	return ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
}

static void flash_enable_quad(bool writing)
{
	uint8_t sr1 = flash_status(FLASH_STATUS1);
	uint8_t sr2 = flash_status(FLASH_STATUS2);
	const uint8_t status[] =
	{
		FLASH_WRITE_STATUS,
		writing ? (sr1 & FLASH_STATUS1_UNPROTECTED) : sr1,
		(writing ? (sr2 & ~FLASH_STATUS2_CMP) : sr2) | FLASH_STATUS2_QE
	};
	if(status[1] == sr1 && status[2] == sr2) return;
#if PLATFORM_LN882H
	spi_command(FLASH_VOLATILE_WREN);
#else
	spi_command(FLASH_WREN);
#endif
	spi_write(status, sizeof(status));
	flash_wait_ready();
}

static void flash_prepare_th25q16hb(void)
{
	/* The TH25Q16HB requires its existing power-on initialization sequence. */
	const uint8_t enter[] = { 0xfa, 0x01, 0x20, 0x0d, 0x03 };
	const uint8_t query[] = { FLASH_READ_SECURITY, 0, 0x05, 0x0d, 0 };
	spi_command(0x33);
	spi_command(0xcc);
	spi_command(0xaa);
	spi_write(enter, sizeof(enter));

	uint8_t state = 0;
	spi_read(query, sizeof(query), &state, 1);
	if((state & 0x7f) != 0x7c)
	{
		const uint8_t program[] = { 0x42, 0, 0x01, 0xfe, 0, 0 };
		const uint8_t config_04[] = { 0xfa, 0x03, 0x04, 0, 0xfc, 0xfa, 0, 0 };
		const uint8_t config_02[] = { 0xfa, 0x03, 0x02, 0, 0x79, 0xf3, 0, 0 };
		spi_command(FLASH_WREN);
		spi_write(program, sizeof(program));
		flash_wait_ready();
		spi_write(config_04, sizeof(config_04));
		spi_write(config_02, sizeof(config_02));
	}
	spi_command(0x55);
	spi_command(0x88);
}

static bool write_prepared;

static void flash_prepare_write(void)
{
	if(flash_fault || write_prepared) return;
	if(flash_id == 0x1560ebu) flash_prepare_th25q16hb();
	flash_enable_quad(true);
	write_prepared = !flash_fault;
}

void flash_init(void)
{
#if PLATFORM_LN8825
	// Select a pull-down and clear the pull-up on the flash clock pad.
	LN_GPIO_PULLUP &= ~(1u << 16);
	LN_GPIO_PULLDOWN |= 1u << 16;
#endif
	LN_FLASH_PADS |= 1u << 5;
	LN_SSI_SAMPLE = 1;
	LN_SSI_ENABLE = 0;
	LN_SSI_INT_MASK = 0;

#if PLATFORM_LN882H
	LN_SSI_DIVIDER = 2;
#else
	LN_SSI_DIVIDER = 4;
#endif
	flash_fault = false;
	uint32_t id = flash_read_id();
	write_prepared = false;
	flash_id = (id >> 16) | (id & 0xff00u) | ((id & 0xffu) << 16);
	flash_size = flash_size_from_jedec(flash_id);
	// These SSI commands encode three address bytes. Reject larger parts
	// before setting quad mode or accepting aliased writes.
	uint8_t manufacturer = (uint8_t)flash_id;
	if(flash_fault || !manufacturer || manufacturer == 0xffU ||
		!flash_size || flash_size > 0x1000000U)
	{
		invalidate_flash();
		return;
	}
	flash_enable_quad(false);
	cache_enable();
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(flash_fault || !data || off % FLASH_PAGE_SIZE ||
		!range_is_within(off, FLASH_PAGE_SIZE, 0, flash_size)) return 0;
	uint8_t packet[4 + FLASH_PAGE_SIZE] = { FLASH_PROGRAM, off >> 16, off >> 8, off };
	memcpy(packet + 4, data, FLASH_PAGE_SIZE);
	cache_disable();
	flash_prepare_write();
	spi_command(FLASH_WREN);
	spi_write(packet, sizeof(packet));
	flash_wait_ready();
	cache_enable();
	return !flash_fault;
}

int flash_erase_range(uint32_t off, uint32_t len)
{
	if(flash_fault || off % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE ||
		!range_is_within(off, len, 0, flash_size)) return 0;

	cache_disable();
	flash_prepare_write();
	// Retain sector erases up to the first block boundary, then use aligned blocks.
	uint32_t first_block = FLASH_BLOCK32_SIZE - (off % FLASH_BLOCK32_SIZE);
	while(len && !flash_fault)
	{
		bool block = first_block == 0 && len >= FLASH_BLOCK32_SIZE;
		uint32_t step = block ? FLASH_BLOCK32_SIZE : FLASH_SECTOR_SIZE;
		const uint8_t command[] = { block ? FLASH_ERASE_BLOCK32 : FLASH_ERASE_SECTOR, off >> 16, off >> 8, off };
		spi_command(FLASH_WREN);
		spi_write(command, sizeof(command));
		flash_wait_ready();
		off += step;
		len -= step;
		if(first_block) first_block -= step;
	}
	cache_enable();
	return !flash_fault;
}

int flash_erase_chip(void)
{
	if(flash_fault || !flash_size) return 0;
	cache_disable();
	flash_prepare_write();
	spi_command(FLASH_WREN);
	spi_command(FLASH_ERASE_CHIP);
	flash_wait_ready();
	cache_enable();
	return !flash_fault;
}

uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	if(flash_fault) return UINT32_MAX;
	uint32_t out_offset = 0;
	cache_disable();
	for(uint32_t blk = 0; !flash_fault && blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(!flash_fault && remain > 0)
		{
			uint32_t len = remain > 16 ? 16 : remain;
			const uint8_t command[] = { otp_mode ? 0x0B : FLASH_READ_SECURITY, addr >> 16, addr >> 8, addr, 0 };
			spi_read(command, sizeof(command), cmd_buf + out_offset, len);
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	cache_enable();
	return flash_fault ? UINT32_MAX : out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	cache_disable();
	spi_command(cmd);
	cache_enable();
}

int stub_flash_read(void* dest, uint32_t off, size_t len)
{
	if(flash_fault || !dest || len > flash_size ||
		!range_is_within(off, (uint32_t)len, 0, flash_size)) return 0;
	uint32_t addr = off;
	uint32_t remain = (uint32_t)len;
	uint32_t out_offset = 0;
	cache_disable();
	while(!flash_fault && remain > 0)
	{
		uint32_t slen = remain > 16 ? 16 : remain;
		uint8_t command[] = { 0x0B, addr >> 16, addr >> 8, addr, 0 };
		spi_read(command, sizeof(command), (uint8_t*)dest + out_offset, slen);
		addr += slen;
		out_offset += slen;
		remain -= slen;
	}
	cache_enable();
	return !flash_fault;
}
