/* Native controller model with separate array and cached views. */
#include <assert.h>
#include <stdio.h>
#include "../platforms/hal_generic.h"

#define RDA_CTL_POLLS 8
#define RDA_WEL_POLLS 5
#define RDA_WIP_POLLS 8
#define RDA_CHIP_POLLS 20

uint32_t flash_id, flash_size;
uint8_t cmd_buf[BUF_SIZE];
static uint8_t array[3 * FLASH_BLOCK_SIZE], cached[sizeof(array)], fifo[FLASH_PAGE_SIZE];
static unsigned fifo_len, block_len, events, pages, sectors, blocks, chips, flushes, id_pos;
static unsigned controller_busy, cache_busy, wip, wel_delay, wel, status_polls;
static unsigned drop_page, lost_wren, stuck_cache, stuck_ctl, stuck_wip, fail_after_erase;
static uint8_t last_cmd;

static void reset_model(void)
{
	flash_size = sizeof(array);
	flash_id = 0;
	fifo_len = block_len = events = pages = sectors = blocks = chips = flushes = id_pos = 0;
	controller_busy = cache_busy = wip = wel_delay = wel = status_polls = 0;
	drop_page = lost_wren = stuck_cache = stuck_ctl = stuck_wip = fail_after_erase = 0;
	last_cmd = 0;
	for(unsigned i = 0; i < sizeof(array); i++) array[i] = (uint8_t)(i * 31 + i / 19);
	memset(cached, 0x5a, sizeof(cached)); // stale until a successful flush
}

static uint32_t read_reg(uint32_t reg)
{
	static const uint8_t id[] = {0xef, 0x40, 0x15};
	if(reg == FLASH_CTL_STATUS_REG)
	{
		if(stuck_ctl) return 1;
		if(controller_busy) { --controller_busy; return 1; }
		return 0;
	}
	if(reg == 0x40014004U)
	{
		if(stuck_cache) return 0x80000000U;
		if(cache_busy) { --cache_busy; return 0x80000000U; }
		memcpy(cached, array, sizeof(array));
		return 0;
	}
	assert(reg == FLASH_CTL_RX_FIFO_DATA_REG && !controller_busy);
	if(last_cmd == CMD_READ_FLASH_ID)
	{
		assert(id_pos < sizeof(id));
		return id[id_pos++];
	}
	assert(last_cmd == CMD_READ_STATUS_REGISTER);
	++status_polls;
	if(stuck_wip) return 1;
	if(wip) { --wip; return 1; }
	if(wel_delay && !--wel_delay) wel = 1;
	return wel ? 2 : 0;
}

static void write_reg(uint32_t reg, uint32_t value)
{
	assert(!controller_busy);
	++events;
	if(reg == 0x40014004U)
	{
		assert(value == 1 && !wip);
		++flushes;
		cache_busy = 1;
		return;
	}
	if(reg == FLASH_CTL_TX_BLOCK_SIZE_REG)
	{
		assert(!(value & 255));
		block_len = value >> 8;
		return;
	}
	if(reg == FLASH_CTL_TX_FIFO_DATA_REG)
	{
		assert(wel && fifo_len < sizeof(fifo));
		fifo[fifo_len++] = (uint8_t)value;
		return;
	}
	assert(reg == FLASH_CTL_TX_CMD_ADDR_REG);
	controller_busy = 1;
	last_cmd = (uint8_t)value;
	unsigned off = value >> 8;
	if(last_cmd == CMD_READ_STATUS_REGISTER) return;
	assert(!wip);
	if(last_cmd == CMD_READ_FLASH_ID)
	{
		assert(block_len == 3);
		return;
	}
	if(last_cmd == CMD_WRITE_ENABLE)
	{
		// First status read returns 0. WIP clear is insufficient for WREN.
		assert(!wel);
		if(!lost_wren) wel_delay = 2;
		return;
	}
	assert(wel && off < sizeof(array));
	wel = 0;
	wip = 2;
	switch(last_cmd)
	{
		case CMD_PAGE_PROGRAM:
			assert(!(off % FLASH_PAGE_SIZE) && block_len == FLASH_PAGE_SIZE && fifo_len == block_len);
			if(++pages != drop_page)
				for(unsigned i = 0; i < block_len; ++i) array[off + i] &= fifo[i];
			fifo_len = 0;
			break;
		case CMD_4KB_SECTOR_ERASE:
			assert(!(off % FLASH_SECTOR_SIZE));
			++sectors;
			memset(array + off, 0xff, FLASH_SECTOR_SIZE);
			break;
		case CMD_64KB_BLOCK_ERASE:
			assert(!(off % FLASH_BLOCK_SIZE));
			++blocks;
			memset(array + off, 0xff, FLASH_BLOCK_SIZE);
			break;
		case CMD_CHIP_ERASE:
			++chips;
			memset(array, 0xff, sizeof(array));
			wip = RDA_WIP_POLLS + 1;
			if(fail_after_erase) lost_wren = 1;
			break;
		default:
			assert(0);
	}
}

#undef FLASH_BASE
#undef READ_REG32
#undef WRITE_REG32
#undef WRITE_REG8
#define FLASH_BASE cached
#define READ_REG32(a) read_reg(a)
#define WRITE_REG32(a,v) write_reg((a),(v))
#define WRITE_REG8(a,v) write_reg((a),(v))
#include "rda_flash.inc"

int main(void)
{
	uint8_t original[FLASH_SECTOR_SIZE];
	reset_model();
	flash_init();
	assert(flash_id == 0x1540ef && id_pos == 3);
	assert(!flash_program_page(17, original));
	assert(!flash_erase_range(4, FLASH_SECTOR_SIZE));
	assert(!flash_erase_range(0, 5));
	assert(!flash_erase_range(0, 0));
	assert(!flash_erase_range(0xfffff000U, 8192));
	assert(!flash_erase_range(flash_size, FLASH_SECTOR_SIZE));
	flash_size = 1U << 25;
	assert(!flash_program_page(1U << 24, original));
	assert(!flash_erase_range((1U << 24) - FLASH_SECTOR_SIZE, FLASH_SECTOR_SIZE * 2));
	assert(!flash_erase_chip());

	reset_model();
	assert(flash_erase_range(0xf000, 0x12000));
	assert(blocks == 1 && sectors == 2 && flushes == 1);
	for(unsigned i = 0; i < sizeof(array); ++i)
		assert(cached[i] == (i >= 0xf000 && i < 0x21000 ? 0xff : (uint8_t)(i * 31 + i / 19)));
	memset(original, 0x55, sizeof(original));
	assert(flash_program_page(0xf000, original) && pages == 1 && flushes == 2);
	assert(!memcmp(cached + 0xf000, original, FLASH_PAGE_SIZE));

	reset_model();
	memcpy(original, array, sizeof(original));
	assert(flash_erase_chip());
	assert(chips == 1 && pages == 16 && flushes == 2);
	assert(!memcmp(original, cached, sizeof(original)));
	for(unsigned i = sizeof(original); i < sizeof(array); i++) assert(cached[i] == 0xff);

	reset_model();
	drop_page = 8;
	assert(!flash_erase_chip() && !flash_size && chips == 1 && pages == 16);
	assert(memcmp(original, cached, sizeof(original))); // a stale snapshot would pass

	reset_model();
	fail_after_erase = 1;
	assert(!flash_erase_chip() && !flash_size && chips == 1 && !pages);
	reset_model();
	lost_wren = 1;
	assert(!flash_program_page(0, original) && !flash_size && !pages);
	assert(status_polls == RDA_WEL_POLLS + 1);
	unsigned before = events;
	assert(!flash_erase_range(0, FLASH_SECTOR_SIZE) && events == before);
	reset_model();
	stuck_wip = 1;
	assert(!flash_erase_range(0, FLASH_SECTOR_SIZE) && !flash_size && !sectors);
	assert(status_polls == RDA_WIP_POLLS);
	reset_model();
	stuck_cache = 1;
	assert(!flash_erase_chip() && !flash_size && !chips);
	reset_model();
	stuck_cache = 1;
	assert(!flash_program_page(0, original) && !flash_size && pages == 1);
	reset_model();
	stuck_ctl = 1;
	flash_id = 0x1540ef;
	flash_init();
	assert(!flash_id && !flash_size && !events);
	puts("RDA flash WEL, WIP, timeouts, bounds, cache and partition restore passed");
}
