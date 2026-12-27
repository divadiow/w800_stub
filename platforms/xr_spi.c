#include "hal_generic.h"

// CS stays asserted across a command and its optional payload. Never replay a
// mutation after a timeout. Reinitialisation is explicit at the next boot.
#ifndef XR_POLL_LIMIT
#define XR_POLL_LIMIT 1000000U
#endif
#ifndef XR_BUSY_LIMIT
#define XR_BUSY_LIMIT 2000000U
#endif
#define XR_ADDR_LIMIT 0x1000000U
#define XR_READ_MAX 4096U

static bool fault;
static bool in_special_mode;

static uint32_t rd(uint32_t offset)
{
	return READ_REG32(XR_SPI0_BASE + offset);
}

static void wr(uint32_t offset, uint32_t value)
{
	WRITE_REG32(XR_SPI0_BASE + offset, value);
}

static bool wait_clear(uint32_t reg, uint32_t bits)
{
	for(uint32_t i = 0; i < XR_POLL_LIMIT; i++)
		if(!(rd(reg) & bits)) return true;
	return false;
}

static bool open_bus(void)
{
	if(fault) return false;
	xr_spi_setup();
	if(!wait_clear(XR_SPI_CTRL, 1U << 31) ||
		!wait_clear(XR_SPI_FCTL, XR_FCTL_TF_RST | XR_FCTL_RF_RST) ||
		(rd(XR_SPI_CTRL) & 3U) != 3U)
	{
		fault = true;
		return false;
	}
	wr(XR_SPI_FCTL, rd(XR_SPI_FCTL) & ~(XR_FCTL_RX_DMA | XR_FCTL_TX_DMA));
	wr(XR_SPI_TCTRL, (rd(XR_SPI_TCTRL) & ~XR_TCTRL_SS_SEL_MASK) |
		XR_TCTRL_SS_OWNER | XR_TCTRL_SS_LEVEL | XR_TCTRL_DHB);
	return true;
}

static bool prepare(void)
{
	// XR806 has a reported failure across operations. Keep the conservative
	// re-open there until one-time setup is verified on the physical board.
#if PLATFORM_XR806 && !defined(XR_SPI_KEEP_OPEN)
	if(!in_special_mode) return open_bus();
#endif
	return !fault;
}

static bool exchange(const uint8_t* tx, uint32_t nt, uint8_t* rx, uint32_t nr)
{
	uint32_t resets = XR_FCTL_TF_RST | XR_FCTL_RF_RST;
	wr(XR_SPI_FCTL, rd(XR_SPI_FCTL) | resets);
	if(!wait_clear(XR_SPI_FCTL, resets)) return false;
	wr(XR_SPI_STA, UINT32_MAX);
	wr(XR_SPI_BC, nt + nr);
	wr(XR_SPI_TC, nt);
	wr(XR_SPI_BCC, nt);
	// Preload the entire header before XCH. A read clocks out the header
	// and clocks in the data in one exchange, as in the boot ROM.
	uint32_t sent = 0;
	while(sent < nt && sent < XR_FIFO_SIZE)
		WRITE_REG8(XR_SPI0_BASE + XR_SPI_TXD, tx[sent++]);
	wr(XR_SPI_TCTRL, rd(XR_SPI_TCTRL) | XR_TCTRL_XCH);
	uint32_t polls = XR_POLL_LIMIT;
	while(sent < nt || nr)
	{
		uint32_t status = rd(XR_SPI_STA);
		if(status & XR_STA_ERRORS) return false;
		uint32_t levels = rd(XR_SPI_FST);
		if(sent < nt && ((levels >> 16) & 255U) < XR_FIFO_SIZE)
		{
#if PLATFORM_XR806
			// Only this CPU feeds TX. Space reported by FST can only grow.
			uint32_t count = MIN(nt - sent, XR_FIFO_SIZE - ((levels >> 16) & 255U));
			while(count--) WRITE_REG8(XR_SPI0_BASE + XR_SPI_TXD, tx[sent++]);
#else
			WRITE_REG8(XR_SPI0_BASE + XR_SPI_TXD, tx[sent++]);
#endif
			polls = XR_POLL_LIMIT;
		}
		else if(nr && (levels & 255U))
		{
			uint32_t count = MIN(levels & 255U, nr);
			nr -= count;
			while(count--) *rx++ = REG8(XR_SPI0_BASE + XR_SPI_RXD);
			polls = XR_POLL_LIMIT;
		}
		else if(!--polls || (status & XR_STA_TC)) return false;
	}
	for(uint32_t i = 0; i < XR_POLL_LIMIT; i++)
	{
		uint32_t status = rd(XR_SPI_STA);
		if(status & XR_STA_ERRORS) return false;
		if(status & XR_STA_TC)
		{
			wr(XR_SPI_STA, UINT32_MAX);
			return true;
		}
	}
	return false;
}

static bool command(const uint8_t* tx, uint32_t nt, uint8_t* rx, uint32_t nr)
{
	if(fault) return false;
	uint32_t idle = rd(XR_SPI_TCTRL) & ~XR_TCTRL_XCH;
	wr(XR_SPI_TCTRL, idle & ~XR_TCTRL_SS_LEVEL);
	bool ok = exchange(tx, nt, rx, nr);
	wr(XR_SPI_TCTRL, idle | XR_TCTRL_SS_LEVEL);
	if(!ok) fault = true;
	return ok;
}

static bool status_read(uint8_t* sr)
{
	const uint8_t op = 0x05;
	return command(&op, 1, sr, 1);
}

static bool wait_ready(uint32_t limit)
{
	unsigned clear = 0;
	for(uint32_t i = 0; i < limit; i++)
	{
		uint8_t sr;
		if(!status_read(&sr)) return false;
		if(sr & 1U) clear = 0;
		else if(++clear == 4) return true;
		WATCHDOG_REFRESH();
	}
	fault = true;
	return false;
}

static bool mutate(const uint8_t* bytes, uint32_t len)
{
	const uint8_t enable = 0x06;
	uint8_t sr;
	if(!command(&enable, 1, NULL, 0) || !status_read(&sr) || (sr & 3U) != 2U)
		return false;
	if(!command(bytes, len, NULL, 0)) return false;
	// A D8 erase can take seconds. Extend the poll ceiling only, never
	// delay a device that is already ready or resend a timed-out command.
	return wait_ready(bytes[0] == 0xd8 ? 8U * XR_BUSY_LIMIT : XR_BUSY_LIMIT);
}

void flash_init(void)
{
	const uint8_t id = 0x9F;
	uint8_t raw[3];
	flash_id = 0;
	fault = false;
	in_special_mode = false;
	if(!open_bus() || !wait_ready(XR_BUSY_LIMIT) || !command(&id, 1, raw, 3)) return;
	uint32_t code = raw[0] | ((uint32_t)raw[1] << 8) | ((uint32_t)raw[2] << 16);
	// No 4-byte opcodes. Never alias high addresses onto low sectors.
	uint32_t size = flash_size_from_jedec(code);
	if(raw[0] && raw[0] != 0xff && size && size <= XR_ADDR_LIMIT)
		flash_id = code;
}

static bool valid(uint32_t off, uint32_t len)
{
	return !in_special_mode && flash_size <= XR_ADDR_LIMIT &&
		range_is_within(off, len, 0, flash_size);
}

static bool read_data(uint8_t op, uint32_t off, uint8_t* dst, uint32_t len);

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(!valid(off, FLASH_PAGE_SIZE) || off % FLASH_PAGE_SIZE || !prepare()) return 0;
	uint8_t packet[4 + FLASH_PAGE_SIZE] = { 2, off >> 16, off >> 8, off };
	memcpy(packet + 4, data, FLASH_PAGE_SIZE);
#if PLATFORM_XR806
	// mutate has waited for WIP to clear. Verify before reopening SPI0.
	if(!mutate(packet, sizeof(packet)) || !read_data(0x0B, off, packet, FLASH_PAGE_SIZE)) return 0;
	for(unsigned i = 0; i < FLASH_PAGE_SIZE; ++i)
		if(packet[i] != data[i]) return 0;
	return 1;
#else
	return mutate(packet, sizeof(packet));
#endif
}

int flash_erase_range(uint32_t off, uint32_t len)
{
	if(!valid(off, len) || off % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE) return 0;
	while(len)
	{
		uint32_t step = flash_erase_step(flash_id, off, len);
		uint8_t cmd[] = { step == FLASH_BLOCK_SIZE ? 0xd8 : 0x20, off >> 16, off >> 8, off };
		if(!prepare() || !mutate(cmd, sizeof(cmd))) return 0;
		len -= step;
		off += step;
	}
	return 1;
}

int flash_erase_chip(void)
{
	const uint8_t erase = 0xC7;
	return valid(0, flash_size) && prepare() && mutate(&erase, 1);
}

static bool read_data(uint8_t op, uint32_t off, uint8_t* dst, uint32_t len)
{
	while(len)
	{
		uint8_t cmd[] = { op, off >> 16, off >> 8, off, 0 };
		uint32_t part = MIN(len, XR_READ_MAX);
		if(!command(cmd, sizeof(cmd), dst, part)) return false;
		off += part;
		dst += part;
		len -= part;
	}
	return true;
}

int stub_flash_read(void* dest, uint32_t off, size_t len)
{
	return len <= XR_ADDR_LIMIT && valid(off, len) && prepare() && read_data(0x0B, off, dest, len);
}

bool xr_mode_complete(void)
{
	return !fault && !in_special_mode;
}

void hal_spi_cmd(uint8_t op)
{
	if(!prepare() || !command(&op, 1, NULL, 0)) return;
	in_special_mode = op == SPIFLASH_CMD_OTP_ENTRY || op == SPIFLASH_CMD_OTP_ENTRY_KH;
}

uint32_t hal_read_otp(uint32_t size, uint32_t count, uint32_t stride, uint32_t start, uint32_t mode)
{
	if(!size || !count || count > BUF_SIZE / size || !prepare()) return UINT32_MAX;
	for(uint32_t i = 0; i < count; i++)
	{
		if(!range_is_within(start, size, 0, XR_ADDR_LIMIT) ||
			!read_data(mode ? 0x0B : 0x48, start, cmd_buf + size * i, size)) return UINT32_MAX;
		if(i + 1 < count && stride > UINT32_MAX - start) return UINT32_MAX;
		start += stride;
	}
	return size * count;
}
