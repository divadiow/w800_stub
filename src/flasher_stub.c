#include "../platforms/hal_generic.h"
#include "stub_miniz.h"

#if PLATFORM_RDA5981
__attribute__((section(".dram2")))
#endif
__attribute__((aligned(4)))
uint8_t cmd_buf[BUF_SIZE];
__attribute__((aligned(4)))
static uint8_t xmodem_packet[1 + 3 + 1024 + 2];
uint32_t flash_id;
uint32_t flash_size;

static uint8_t obk_crc8_sum(const uint8_t* data, uint32_t len)
{
	uint32_t sum = 0U;
	while(len--) sum += *data++;
	return (uint8_t)sum;
}

uint32_t flash_size_from_jedec(uint32_t id)
{
	uint8_t density = (uint8_t)((id >> 16) & 0xFFU);
	// Alternate density codes 0x33..0x3b correspond to exponents 0x13..0x1b.
	if(density >= 0x33U && density <= 0x3BU) density -= 0x20U;
	if(density < 0x13U || density > 0x1CU)
	{
		return 0U;
	}
	return 1UL << density;
}

static int flash_write_valid(uint32_t off, uint32_t len)
{
#ifdef FLASH_WRITE_MIN_OFFSET
	if(off < FLASH_WRITE_MIN_OFFSET) return 0;
#endif
	uint32_t limit = flash_size;
#if PLATFORM_OPL1000A2 || PLATFORM_RDA5981
	// Reject a transfer crossing the 24-bit address limit before erasing any sector.
	limit = MIN(limit, 1U << 24);
#endif
	return !(off % FLASH_SECTOR_SIZE) && range_is_within(off, len, 0, limit);
}

static void obk_ack(uint8_t type, uint8_t status)
{
	uint8_t a[6];
	a[0] = OBK_STUB_ACK_MAGIC;
	a[1] = type;
	a[2] = 0;
	a[3] = 0;
	a[4] = status;
	a[5] = obk_crc8_sum(a, 5);
	uart_write(a, 6);
}

static void obk_data_reply(uint8_t type, const uint8_t* data, uint16_t len, uint8_t status)
{
	uint8_t h[4];
	h[0] = OBK_STUB_ACK_MAGIC;
	h[1] = type;
	h[2] = (uint8_t)(len & 0xFFU);
	h[3] = (uint8_t)((len >> 8) & 0xFFU);
	uart_write(h, 4);
	if(len && data) uart_write(data, len);
	uart_putc(status);
	uint8_t sum = obk_crc8_sum(h, 4) + obk_crc8_sum(data, len) + status;
	uart_putc(sum);
}

static void obk_send_flash_crc32(uint8_t type, uint32_t off, uint32_t len)
{
	if(!range_is_within(off, len, 0, flash_size))
	{
		obk_ack(type, OBK_STATUS_ADDR_ERROR);
		return;
	}
	uint32_t crc;
	if(!crc32_memory(FLASH_BASE + off, len, &crc))
	{
		obk_ack(type, OBK_STATUS_ERROR);
		return;
	}
	uint8_t payload[4];
	payload[0] = (uint8_t)(crc & 0xFFU);
	payload[1] = (uint8_t)((crc >> 8) & 0xFFU);
	payload[2] = (uint8_t)((crc >> 16) & 0xFFU);
	payload[3] = (uint8_t)((crc >> 24) & 0xFFU);
	obk_data_reply(type, payload, sizeof(payload), OBK_STATUS_SUCCESS);
}

static void xmodem_send_memory(uint32_t addr, uint32_t len, bool raw)
{
	uint8_t resp;
	int use_crc = 1;
	int use_1k = 1;
	uint8_t block = 1;

	/* Offset the TX frame so its payload is 32-bit aligned; RX data uses index 0. */
	uint8_t* packet = &xmodem_packet[1];
	/* Wait for receiver's C or NAK. */
	int receiver_ready = 0;
	for(uint32_t tries = 0U; tries < 100U; tries++)
	{
		if(uart_getc_timeout(&resp, XMODEM_WAIT_LOOPS / 50U))
		{
			if(resp == CRC_MODE) { use_crc = 1; use_1k = 1; receiver_ready = 1; break; }
			if(resp == NAK) { use_crc = 0; use_1k = 0; receiver_ready = 1; break; }
			if(resp == CAN) return;
		}
	}
	if(!receiver_ready) { uart_putc(CAN); uart_putc(CAN); return; }

	uint32_t off = 0U;
	while(off < len)
	{
		WATCHDOG_REFRESH();
		uint32_t block_size = use_1k ? 1024U : 128U;
		uint32_t chunk = (len - off > block_size) ? block_size : (len - off);
		packet[0] = use_1k ? STX : SOH;
		packet[1] = block;
		packet[2] = (uint8_t)~block;
		if(!raw)
		{
			if(!stub_flash_read(&packet[3], addr + off, chunk)) { uart_putc(CAN); uart_putc(CAN); return; }
		}
		else memcpy(&packet[3], (void*)(addr + off), chunk);
		memset(&packet[3 + chunk], 0xFF, block_size - chunk);
		uint32_t pkt_len = 3U + block_size;
		if(use_crc)
		{
			uint16_t crc = crc16_xmodem(&packet[3], block_size);
			packet[pkt_len++] = (uint8_t)(crc >> 8);
			packet[pkt_len++] = (uint8_t)(crc & 0xFFU);
		}
		else
		{
			uint8_t sum = 0;
			for(uint32_t i = 0; i < block_size; i++) sum = (uint8_t)(sum + packet[3 + i]);
			packet[pkt_len++] = sum;
		}

		int sent = 0;
		for(uint32_t retry = 0U; retry < XMODEM_MAX_RETRIES; retry++)
		{
			uart_write(packet, pkt_len);
			if(uart_getc_timeout(&resp, XMODEM_RESPONSE_WAIT_LOOPS))
			{
				if(resp == ACK) { sent = 1; break; }
				if(resp == CAN) return;
			}
		}
		if(!sent) { uart_putc(CAN); uart_putc(CAN); return; }
		off += chunk;
		block++;
	}

	for(int retry = 0; retry < 10; retry++)
	{
		uart_putc(EOT);
		if(uart_getc_timeout(&resp, XMODEM_RESPONSE_WAIT_LOOPS))
		{
			if(resp == ACK) return;
		}
	}
	uart_putc(CAN); uart_putc(CAN);
}

#ifndef NO_MINIZ_COMPRESSION
static int xmodem_tx_send_packet(xmodem_tx_stream_t* stream)
{
	uint8_t resp;
	uint8_t* packet = &xmodem_packet[1];
	uint32_t block_size = stream->use_1k ? 1024U : 128U;
	memset(&packet[3U + stream->data_len], 0xFF, block_size - stream->data_len);
	packet[0] = stream->use_1k ? STX : SOH;
	packet[1] = stream->block;
	packet[2] = (uint8_t)~stream->block;
	uint32_t packet_len = 3U + block_size;
	if(stream->use_crc)
	{
		uint16_t crc = crc16_xmodem(&packet[3], block_size);
		packet[packet_len++] = (uint8_t)(crc >> 8);
		packet[packet_len++] = (uint8_t)crc;
	}
	else
	{
		uint8_t sum = 0U;
		for(uint32_t i = 0U; i < block_size; i++) sum = (uint8_t)(sum + packet[3U + i]);
		packet[packet_len++] = sum;
	}
	for(uint32_t retry = 0U; retry < XMODEM_MAX_RETRIES; retry++)
	{
		WATCHDOG_REFRESH();
		uart_write(packet, packet_len);
		if(uart_getc_timeout(&resp, XMODEM_RESPONSE_WAIT_LOOPS))
		{
			if(resp == ACK)
			{
				stream->block++;
				stream->data_len = 0U;
				return 1;
			}
			if(resp == CAN) break;
		}
	}
	stream->failed = 1U;
	uart_putc(CAN);
	uart_putc(CAN);
	return 0;
}

static int xmodem_tx_start(xmodem_tx_stream_t* stream)
{
	uint8_t resp;
	stream->data_len = 0U;
	stream->block = 1U;
	stream->use_crc = 1U;
	stream->use_1k = 1U;
	stream->failed = 0U;
	for(uint32_t tries = 0U; tries < 100U; tries++)
	{
		if(uart_getc_timeout(&resp, XMODEM_WAIT_LOOPS / 50U))
		{
			if(resp == CRC_MODE) return 1;
			if(resp == NAK)
			{
				stream->use_crc = 0U;
				stream->use_1k = 0U;
				return 1;
			}
			if(resp == CAN) break;
		}
	}
	stream->failed = 1U;
	uart_putc(CAN);
	uart_putc(CAN);
	return 0;
}

static int xmodem_tx_put_buffer(void* ctx, const uint8_t* buffer, uint32_t len)
{
	xmodem_tx_stream_t* stream = (xmodem_tx_stream_t*)ctx;
	if(stream->failed) return 0;

	while(len)
	{
		WATCHDOG_REFRESH();
		uint32_t block_size = stream->use_1k ? 1024U : 128U;
		uint32_t chunk = block_size - stream->data_len;
		if(chunk > len) chunk = len;
		memcpy(&xmodem_packet[4U + stream->data_len], buffer, chunk);
		stream->data_len += chunk;
		buffer += chunk;
		len -= chunk;
		if(stream->data_len == block_size && !xmodem_tx_send_packet(stream)) return 0;
	}
	return 1;
}

static int xmodem_tx_finish(xmodem_tx_stream_t* stream)
{
	uint8_t resp;
	if(stream->failed) return 0;
	if(stream->data_len && !xmodem_tx_send_packet(stream)) return 0;
	for(uint32_t retry = 0U; retry < 10U; retry++)
	{
		uart_putc(EOT);
		if(uart_getc_timeout(&resp, XMODEM_RESPONSE_WAIT_LOOPS) && resp == ACK) return 1;
	}
	uart_putc(CAN);
	uart_putc(CAN);
	return 0;
}

static int xmodem_send_compressed_memory(uint32_t addr, uint32_t len, uint8_t level)
{
	xmodem_tx_stream_t stream;
	if(!xmodem_tx_start(&stream)) return 0;
	if(!stub_miniz_deflate_raw((const volatile uint8_t*)(uintptr_t)addr, len, level, xmodem_tx_put_buffer, &stream))
	{
		if(!stream.failed)
		{
			uart_putc(CAN);
			uart_putc(CAN);
		}
		return 0;
	}
	return xmodem_tx_finish(&stream);
}
#endif

static int xmodem_rx_next_packet(xmodem_rx_stream_t* stream, bool finishing)
{
	uint8_t marker;
	if(stream->pending_ack)
	{
		uart_putc(ACK);
		stream->pending_ack = 0U;
	}
	for(unsigned retry = 0; retry < XMODEM_MAX_RETRIES; ++retry)
	{
		if(!stream->started)
		{
			uint32_t tries;
			for(tries = 0U; tries < 100U; tries++)
			{
				uart_putc(CRC_MODE);
				if(uart_getc_timeout(&marker, XMODEM_WAIT_LOOPS / 50U)) break;
			}
			if(tries == 100U) goto fail;
			stream->started = 1U;
		}
		else if(!uart_getc_timeout(&marker, XMODEM_WAIT_LOOPS))
		{
			goto fail;
		}
		if(finishing && marker == EOT)
		{
			uart_putc(ACK);
			return 1;
		}
		if(marker == CAN || marker == EOT) goto fail;
		if(marker != SOH && marker != STX)
		{
			uart_putc(NAK);
			continue;
		}

		uint32_t block_size = marker == STX ? 1024U : 128U;
		uint8_t block_no, block_inv, crc_hi, crc_lo;
		if(!uart_getc_timeout(&block_no, XMODEM_WAIT_LOOPS) ||
			!uart_getc_timeout(&block_inv, XMODEM_WAIT_LOOPS)) goto fail;
		for(uint32_t i = 0U; i < block_size; i++)
		{
			if(!uart_getc_timeout(&xmodem_packet[i], XMODEM_WAIT_LOOPS)) goto fail;
		}
		if(!uart_getc_timeout(&crc_hi, XMODEM_WAIT_LOOPS) ||
			!uart_getc_timeout(&crc_lo, XMODEM_WAIT_LOOPS)) goto fail;
		uint16_t received_crc = ((uint16_t)crc_hi << 8) | crc_lo;
		if(block_inv != (uint8_t)~block_no ||
			received_crc != crc16_xmodem(xmodem_packet, block_size))
		{
			uart_putc(NAK);
			continue;
		}
		if(stream->data_len && block_no == (uint8_t)(stream->expected_block - 1U))
		{
			// A different, independently valid block is not a lost-ACK retry.
			if(block_size != stream->data_len || received_crc != stream->previous_crc) goto fail;
			uart_putc(ACK);
			continue;
		}
		if(finishing || block_no != stream->expected_block) goto fail;
		stream->expected_block++;
		stream->data_pos = 0U;
		stream->data_len = block_size;
		stream->previous_crc = received_crc;
		stream->pending_ack = 1U;
		return 1;
	}

fail:
	stream->failed = 1U;
	uart_putc(CAN);
	uart_putc(CAN);
	return 0;
}

#ifndef NO_MINIZ_DECOMPRESSION
static uint32_t xmodem_rx_get_buffer(void* ctx, uint8_t* buffer, uint32_t capacity)
{
	xmodem_rx_stream_t* stream = (xmodem_rx_stream_t*)ctx;
	if(stream->failed) return 0;
	if(stream->data_pos == stream->data_len && !xmodem_rx_next_packet(stream, false)) return 0;
	uint32_t chunk = stream->data_len - stream->data_pos;
	if(chunk > capacity) chunk = capacity;
	memcpy(buffer, &xmodem_packet[stream->data_pos], chunk);
	stream->data_pos += chunk;
	return chunk;
}
#endif

static int xmodem_rx_finish(xmodem_rx_stream_t* stream)
{
	if(stream->failed) return 0;
	// A lost ACK can cause a retransmission of the last block before EOT.
	return xmodem_rx_next_packet(stream, true);
}

// Some ROM erase APIs provide no completion status. Check flash itself before ACK.
static int flash_blank(uint32_t off, uint32_t len)
{
	uint32_t words[FLASH_PAGE_SIZE / 4];
	while(len)
	{
		uint32_t chunk = MIN(sizeof(words), len);
		if(!stub_flash_read(words, off, chunk)) return 0;
		if(!buffer_is_erased((const uint8_t*)words, chunk)) return 0;
		WATCHDOG_REFRESH();
		off += chunk;
		len -= chunk;
	}
	return 1;
}

static int flash_erase_checked(uint32_t off, uint32_t len)
{
	return flash_erase_range(off, len) && flash_blank(off, len);
}

static int flash_erase_for_write(flash_writer_t* flash, uint32_t off)
{
	uint32_t step = FLASH_SECTOR_SIZE;
#ifdef PLATFORM_JEDEC_BLOCK_ERASE
	// The writer advances in order. Erase on the first data for a unit
	// and never erase it again, even across packet or inflate boundaries.
	if(off < flash->erased_until) return 1;
	step = flash_erase_step(flash_id, off, flash->expected_len - (off - flash->off));
#else
	(void)flash;
#endif
#if PLATFORM_XR806
	// Check the final contents of every page, including skipped FF pages.
	// Standalone erase commands still verify the entire erased range.
	if(!flash_erase_range(off, step)) return 0;
#else
	if(!flash_erase_checked(off, step)) return 0;
#endif
#ifdef PLATFORM_JEDEC_BLOCK_ERASE
	flash->erased_until = off + step;
#endif
	return 1;
}

static int flash_program_checked(uint32_t off, const uint8_t* page)
{
#if PLATFORM_XR806
	if(buffer_is_erased(page, FLASH_PAGE_SIZE)) return flash_blank(off, FLASH_PAGE_SIZE);
	return flash_program_page(off, page); // HAL reads back on the same SPI setup.
#else
	if(buffer_is_erased(page, FLASH_PAGE_SIZE)) return 1;
	if(!flash_program_page(off, page)) return 0;
	uint32_t words[FLASH_PAGE_SIZE / 4];
	if(!stub_flash_read(words, off, sizeof(words))) return 0;
	for(uint32_t i = 0; i < FLASH_PAGE_SIZE; ++i)
		if(((const uint8_t*)words)[i] != page[i]) return 0;
	return 1;
#endif
}

static int flash_writer_put_buffer(void* ctx, const uint8_t* buffer, uint32_t len)
{
	flash_writer_t* flash = (flash_writer_t*)ctx;
	if(len > flash->expected_len - flash->written) return 0;

	// In a partial final sector, retain bytes after the requested image. Only
	// this sector needs staging. Compressed input uses the first 1024 cmd_buf bytes.
	uint32_t tail_start = flash->expected_len & ~(FLASH_SECTOR_SIZE - 1U);
	while(len)
	{
		if(flash->written >= tail_start)
		{
			uint8_t* sector = cmd_buf + sizeof(cmd_buf) - FLASH_SECTOR_SIZE;
			uint32_t off = flash->off + tail_start;
			if(flash->written == tail_start)
			{
				// A large legacy frame can reach the scratch area. Its remaining
				// payload fits in the already-consumed first sector of cmd_buf.
				if((uintptr_t)buffer >= (uintptr_t)(sector - FLASH_SECTOR_SIZE) &&
					(uintptr_t)buffer < (uintptr_t)(cmd_buf + sizeof(cmd_buf)))
				{
					memcpy(cmd_buf, buffer, len);
					buffer = cmd_buf;
				}
				if(!stub_flash_read(sector, off, FLASH_SECTOR_SIZE)) return 0;
			}
			memcpy(sector + (flash->written - tail_start), buffer, len);
			flash->written += len;
			if(flash->written < flash->expected_len) return 1;
			if(!flash_erase_for_write(flash, off)) return 0;
			for(uint32_t i = 0; i < FLASH_SECTOR_SIZE; i += FLASH_PAGE_SIZE)
				if(!flash_program_checked(off + i, sector + i)) return 0;
			return 1;
		}
		if(!flash->page_len)
		{
			flash->page_start = flash->off + flash->written;
			if((flash->page_start & (FLASH_SECTOR_SIZE - 1U)) == 0U)
			{
				if(!flash_erase_for_write(flash, flash->page_start)) return 0;
			}
		}

		uint32_t chunk = FLASH_PAGE_SIZE - flash->page_len;
		if(chunk > len) chunk = len;
		memcpy(&flash->page[flash->page_len], buffer, chunk);
		flash->page_len += chunk;
		flash->written += chunk;
		buffer += chunk;
		len -= chunk;
		if(flash->page_len == FLASH_PAGE_SIZE)
		{
			if(!flash_program_checked(flash->page_start, flash->page)) return 0;
			flash->page_len = 0;
		}
	}
	return 1;
}

#ifndef NO_MINIZ_DECOMPRESSION
static int xmodem_receive_compressed_flash(uint32_t off, uint32_t len)
{
	xmodem_rx_stream_t stream = { .expected_block = 1U };
	flash_writer_t flash = { .off = off, .expected_len = len };
	if(!stub_miniz_inflate_raw(xmodem_rx_get_buffer, &stream, flash_writer_put_buffer, &flash, len)
		|| flash.written != len)
	{
		if(!stream.failed)
		{
			uart_putc(CAN);
			uart_putc(CAN);
		}
		return 0;
	}
	return xmodem_rx_finish(&stream);
}
#endif

static int xmodem_receive_flash(uint32_t off, uint32_t len)
{
	xmodem_rx_stream_t stream = { .expected_block = 1U };
	flash_writer_t flash = { .off = off, .expected_len = len };

	while(flash.written < len)
	{
		if(!xmodem_rx_next_packet(&stream, false)) return 0;
		uint32_t chunk = MIN(len - flash.written, stream.data_len);
		if(!flash_writer_put_buffer(&flash, xmodem_packet, chunk))
		{
			uart_putc(CAN);
			uart_putc(CAN);
			return 0;
		}
	}
	return xmodem_rx_finish(&stream);
}

static void packet_receive_handle(uint8_t type, uint32_t off, uint32_t len)
{
	flash_writer_t flash = { .off = off, .expected_len = len };
	uint32_t remaining = len;
	uint32_t last_frame_len = 0;
	uint32_t last_crc = 0;

	while(remaining > 0)
	{
		uint8_t hdr[4];
		for(int i = 0; i < 4; ++i)
			if(!uart_getc_timeout(&hdr[i], RX_WAIT_LOOPS)) return;

		if(hdr[0] != OBK_STUB_MAGIC || hdr[1] != type)
		{
			obk_ack(type, OBK_STATUS_ERROR);
			return;
		}

		uint16_t frame_len = hdr[2] | (hdr[3] << 8);

		if(frame_len < 2 || frame_len > BUF_SIZE)
		{
			obk_ack(type, OBK_STATUS_LEN_ERROR);
			return;
		}

		// The wire checksum is additive. Keep a separate running CRC so that
		// byte permutations in an otherwise valid retry cannot pass as duplicates.
		uint32_t payload_crc = UINT32_MAX;
		uint8_t flag, crc_recv, payload_sum = 0;
		if(!uart_getc_timeout(&flag, RX_WAIT_LOOPS)) return;
		bool retry = flag == 0x01 && last_frame_len;
		for(uint32_t i = 1; i < frame_len; ++i)
		{
			uint8_t b;
			if(!uart_getc_timeout(&b, RX_WAIT_LOOPS)) return;
			payload_sum += b;
			payload_crc = crc32_update_wire(payload_crc, b);
			// A large retransmission must not replace the buffered final sector.
			if(!retry) cmd_buf[i] = b;
		}
		if(!uart_getc_timeout(&crc_recv, RX_WAIT_LOOPS)) return;
		uint8_t sum = obk_crc8_sum(hdr, 4) + flag + payload_sum;

		if(sum != crc_recv)
		{
			obk_ack(type, OBK_STATUS_CRC_ERROR);
			return;
		}

		uint32_t data_len = frame_len - 1;

		// A retry of a frame already accepted must not rewind a partly filled page.
		if(retry)
		{
			if(data_len != last_frame_len) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			if(payload_crc != last_crc) { obk_ack(type, OBK_STATUS_CRC_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			continue;
		}
		if(data_len > remaining) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
		last_frame_len = data_len;
		last_crc = payload_crc;

		if(type == OBK_CMD_FLASH_DOWNLOAD)
		{
			if(!flash_writer_put_buffer(&flash, cmd_buf + 1, data_len))
			{
				obk_ack(type, OBK_STATUS_ERROR);
				return;
			}
		}
		else
		{
			memcpy((void*)(off + (len - remaining)), cmd_buf + 1, data_len);
		}

		remaining -= data_len;
		obk_ack(type, OBK_STATUS_SUCCESS);
	}
}

#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
/* Mount per command so a raw erase or restore cannot leave a stale filesystem. */
static int mount_kv(int writing)
{
	extern const uint32_t LFS_FLASH_BASE_ADDR, LFS_FLASH_SIZE;
	return range_is_within(LFS_FLASH_BASE_ADDR - FLASH_BASE, LFS_FLASH_SIZE, 0, flash_size)
		&& rt_kv_mount(writing) == 0;
}
#endif

static void handle_obk_frame(void)
{
	uint8_t type, l0, l1, crc;
	if(!uart_getc_timeout(&type, RX_WAIT_LOOPS)) return;
	if(!uart_getc_timeout(&l0, RX_WAIT_LOOPS)) return;
	if(!uart_getc_timeout(&l1, RX_WAIT_LOOPS)) return;
	uint16_t data_len = (uint16_t)l0 | ((uint16_t)l1 << 8);
	if(data_len > sizeof(cmd_buf))
	{
		obk_ack(type, OBK_STATUS_LEN_ERROR);
		return;
	}
	for(uint32_t i = 0; i < data_len; i++)
	{
		if(!uart_getc_timeout(&cmd_buf[i], RX_WAIT_LOOPS)) return;
	}
	if(!uart_getc_timeout(&crc, RX_WAIT_LOOPS)) return;

	uint8_t sum = OBK_STUB_MAGIC + type + l0 + l1;
	for(uint32_t i = 0; i < data_len; i++) sum = (uint8_t)(sum + cmd_buf[i]);
	if(sum != crc)
	{
		obk_ack(type, OBK_STATUS_CRC_ERROR);
		return;
	}

	switch(type)
	{
		case OBK_CMD_SYNC:
		{
			obk_ack(type, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_RAM_DOWNLOAD:
		{
			if(data_len != 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			// no bounds check to make it possible to write to periphs
			obk_ack(type, OBK_STATUS_SUCCESS);
			packet_receive_handle(type, off, len);
			break;
		}
		case OBK_CMD_FLASH_DOWNLOAD:
		{
			if(data_len != 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!flash_write_valid(off, len)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			packet_receive_handle(type, off, len);
			break;
		}
		case OBK_CMD_FLASH_UPLOAD:
		{
			if(data_len != 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!range_is_within(off, len, 0, flash_size)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			uint32_t tempLen = 0;
			do
			{
				tempLen = MIN(MIN(BUF_SIZE, 1024), len);
				if(!stub_flash_read(cmd_buf, off, tempLen)) { obk_ack(type, OBK_STATUS_ERROR); return; }
				obk_data_reply(type, cmd_buf, tempLen, OBK_STATUS_SUCCESS);
				len -= tempLen;
				off += tempLen;
			} while(len);
			break;
		}
		case OBK_CMD_BAUD_CHANGE:
		{
			if(data_len != 4U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t baud = load_le32(cmd_buf);
			// keep it compatible with original stub
			if(baud < 2U || !uart_try_set_baud(baud))
			{
				obk_ack(type, OBK_STATUS_ERROR);
				return;
			}
			delay_loops(BAUD_DELAY);
			obk_ack(type, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_RUN:
		{
#ifdef PLATFORM_SUPPORTS_REBOOT
			obk_ack(type, OBK_STATUS_SUCCESS);
			delay_loops(300000);
			boot_from_flash();
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_FLASH_ID:
		{
#ifndef PLATFORM_GD32VW553
			// LE will work fine, no BE devices yet
			obk_data_reply(type, (uint8_t*)&flash_id, sizeof(flash_id), OBK_STATUS_SUCCESS);
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_FLASH_CRC32:
		{
			if(data_len != 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			obk_send_flash_crc32(type, off, len);
			break;
		}
		case OBK_CMD_FLASH_SHA256:
		{
			if(data_len != 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!range_is_within(off, len, 0, flash_size)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			int status = sha256_memory_hardware(FLASH_BASE + off, len);
			if(status < 0) { obk_ack(type, OBK_STATUS_ERROR); return; }
			if(!status)
			{
				obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
				return;
			}
			obk_data_reply(type, cmd_buf, 32, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_GET_MAC:
		{
			uint8_t mac[6];
			int status = read_factory_mac(mac);
			if(status < 0) { obk_ack(type, OBK_STATUS_ERROR); return; }
			if(!status)
			{
				obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
				return;
			}
			obk_data_reply(type, mac, sizeof(mac), OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_FLASH_ERASE:
		{
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!flash_write_valid(off, len) || len % FLASH_SECTOR_SIZE) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			if(!flash_erase_checked(off, len))
			{
				obk_ack(type, OBK_STATUS_ERROR);
				return;
			}
			obk_ack(type, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_FLASH_XMODEM_DL:
		{
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!flash_write_valid(off, len)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			xmodem_receive_flash(off, len);
			break;
		}
		case OBK_CMD_FLASH_XMODEM_UL:
		{
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!range_is_within(off, len, 0, flash_size)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			xmodem_send_memory(off, len, false);
			break;
		}
		case OBK_CMD_FLASH_XMODEM_UL_Z:
		{
#ifndef NO_MINIZ_COMPRESSION
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!range_is_within(off, len, 0, flash_size)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			uint8_t level = data_len >= 9U ? cmd_buf[8] : 5U;
			obk_ack(type, OBK_STATUS_SUCCESS);
			xmodem_send_compressed_memory(FLASH_BASE + off, len, level);
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_FLASH_XMODEM_DL_Z:
		{
#ifndef NO_MINIZ_DECOMPRESSION
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t off = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			if(!flash_write_valid(off, len)) { obk_ack(type, OBK_STATUS_ADDR_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			xmodem_receive_compressed_flash(off, len);
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_RAW_XMODEM_UL:
		{
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t addr = load_le32(cmd_buf);
			uint32_t len = load_le32(cmd_buf + 4);
			obk_ack(type, OBK_STATUS_SUCCESS);
			xmodem_send_memory(addr, len, true);
			break;
		}
		case OBK_CMD_FLASH_CHIP_ERASE:
		{
			uint32_t start = 0;
#if PLATFORM_RDA5981
			start = FLASH_SECTOR_SIZE; // Partition table restored and verified by HAL.
#elif defined(FLASH_WRITE_MIN_OFFSET)
			start = FLASH_WRITE_MIN_OFFSET;
#endif
			if(start >= flash_size || !flash_erase_chip() || !flash_blank(start, flash_size - start))
			{
				obk_ack(type, OBK_STATUS_ERROR);
				return;
			}
			obk_ack(type, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_READ_EFUSE:
		{
			int len = read_efuse();
			if(len < 0) { obk_ack(type, OBK_STATUS_ERROR); return; }
			if(!len)
			{
				obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
				return;
			}
			obk_data_reply(type, cmd_buf, len, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_READ_OTP:
		{
			int len = read_otp();
			if(len == 0)
			{
				obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
				return;
			}
			else if(len < 0)
			{
				obk_ack(type, OBK_STATUS_OTP_ERROR);
				return;
			}
			obk_data_reply(type, cmd_buf, len, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_GET_CHIP_PRODUCT:
		{
			uint8_t len = get_chip_data();
			if(!len) { obk_ack(type, OBK_STATUS_ERROR); return; }
			obk_data_reply(type, cmd_buf, len, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_READ_REG:
		{
			if(data_len < 4U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t addr = load_le32(cmd_buf);
			uint32_t data = READ_REG32(addr);
			obk_data_reply(type, (uint8_t*)&data, 4, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_WRITE_REG:
		{
			if(data_len < 8U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint32_t addr = load_le32(cmd_buf);
			uint32_t data = load_le32(cmd_buf + 4);
			WRITE_REG32(addr, data);
			obk_ack(type, OBK_STATUS_SUCCESS);
			break;
		}
		case OBK_CMD_KV_GET:
		{
#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
			if(!data_len || data_len > MAX_KEY_LENGTH - 3)
			{
				obk_ack(type, OBK_STATUS_LEN_ERROR);
				return;
			}
			if(!mount_kv(0)) { obk_ack(type, OBK_STATUS_ERROR); return; }
			char kvname[MAX_KEY_LENGTH] = { 0 };
			memcpy(kvname, cmd_buf, data_len);
			int kvsize = rt_kv_size(kvname);
			bool ok = kvsize > 0 && (uint32_t)kvsize <= sizeof(cmd_buf)
				&& rt_kv_get(kvname, cmd_buf, kvsize) == 0;
			if(rt_kv_unmount() || !ok)
			{
				obk_ack(type, OBK_STATUS_ERROR);
				return;
			}
			obk_data_reply(type, cmd_buf, kvsize, OBK_STATUS_SUCCESS);
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_KV_SET:
		{
#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
			if(data_len < 3U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			uint8_t namelen = cmd_buf[0];
			uint16_t datasize = load_le16(cmd_buf + 1);
			if(!namelen || namelen > MAX_KEY_LENGTH - 3 || 3U + namelen + datasize != data_len)
			{
				obk_ack(type, OBK_STATUS_LEN_ERROR);
				return;
			}
			if(!mount_kv(1)) { obk_ack(type, OBK_STATUS_ERROR); return; }
			char kvname[MAX_KEY_LENGTH] = { 0 };
			memcpy(kvname, cmd_buf + 3, namelen);
			int ret = rt_kv_set(kvname, cmd_buf + 3 + namelen, datasize);
			obk_ack(type, (rt_kv_unmount() || ret) ? OBK_STATUS_ERROR : OBK_STATUS_SUCCESS);
#else
			obk_ack(type, OBK_STATUS_NOT_SUPPORTED);
#endif
			break;
		}
		case OBK_CMD_JUMP:
		{
			if(data_len < 4U) { obk_ack(type, OBK_STATUS_LEN_ERROR); return; }
			obk_ack(type, OBK_STATUS_SUCCESS);
			void (*entry_point)(void) = (void (*)(void))(load_le32(cmd_buf)); // no check
			entry_point();
			break;
		}
		case OBK_CMD_AVAILABLE_CMDS:
		{
			// Pad the table for loaders that transfer the RAM image in words.
			static const uint8_t cmds[28] __attribute__((aligned(4))) =
			{
				OBK_CMD_SYNC,
				OBK_CMD_RAM_DOWNLOAD,
				OBK_CMD_FLASH_DOWNLOAD,
				OBK_CMD_FLASH_UPLOAD,
				OBK_CMD_FLASH_ERASE,
				OBK_CMD_FLASH_CHIP_ERASE,
#ifdef PLATFORM_SUPPORTS_REBOOT
				OBK_CMD_RUN,
#endif
				OBK_CMD_BAUD_CHANGE,
#if defined(PLATFORM_SUPPORTS_SHA256) || PLATFORM_ECR6600 || PLATFORM_GD32VW553 || PLATFORM_MT7697 || PLATFORM_OPL1000A2 || \
	PLATFORM_RTL8710B || PLATFORM_RTL8710C || PLATFORM_RTL8720E || PLATFORM_RTL8721DA
				OBK_CMD_FLASH_SHA256,
#endif
				OBK_CMD_GET_CHIP_PRODUCT,
				OBK_CMD_READ_REG,
				OBK_CMD_WRITE_REG,
				OBK_CMD_FLASH_CRC32,
#ifndef PLATFORM_GD32VW553
				OBK_CMD_FLASH_ID,
#endif
				OBK_CMD_FLASH_XMODEM_DL,
				OBK_CMD_FLASH_XMODEM_UL,
#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
				OBK_CMD_KV_GET,
				OBK_CMD_KV_SET,
#endif
#if PLATFORM_W800 || PLATFORM_RTL8710C
				OBK_CMD_GET_MAC,
#endif
#ifndef NO_MINIZ_COMPRESSION
				OBK_CMD_FLASH_XMODEM_UL_Z,
#endif
#ifndef NO_MINIZ_DECOMPRESSION
				OBK_CMD_FLASH_XMODEM_DL_Z,
#endif
				OBK_CMD_RAW_XMODEM_UL,
#if !PLATFORM_W800 && !PLATFORM_XR872 && !PLATFORM_XR809
				OBK_CMD_READ_EFUSE,
#endif
#ifdef PLATFORM_SUPPORTS_OTP
				OBK_CMD_READ_OTP,
#endif
				OBK_CMD_JUMP,
				OBK_CMD_AVAILABLE_CMDS,
			};
			uint16_t count = sizeof(cmds);
			while(count && !cmds[count - 1]) --count;
			obk_data_reply(type, cmds, count, OBK_STATUS_SUCCESS);
			break;
		}
		default:
		{
			obk_ack(type, OBK_STATUS_TYPE_ERROR);
			break;
		}
	}
}

int main(void)
{
	uart_init();
	flash_init();
	flash_size = flash_size_from_jedec(flash_id);
	crc32_init_table();

	while(1)
	{
		WATCHDOG_REFRESH();
		uint8_t b;
		if(!uart_getc_timeout(&b, PROMPT_IDLE_LOOPS))
		{
			continue;
		}
		if(b == OBK_STUB_MAGIC)
		{
			handle_obk_frame();
		}
	}
	return 0;
}
