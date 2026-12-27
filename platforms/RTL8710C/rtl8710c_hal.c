#include "../hal_generic.h"

hal_uart_adapter_t log_uart;
hal_spic_adaptor_t hal_spic_adaptor;

void uart_putc(uint8_t b)
{
	while(UART2->tflvr_b.tx_fifo_lv >= Uart_Tx_FIFO_Size);
	UART2->thr = b;
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(UART2->rflvr_b.rx_fifo_lv > 0)
		{
			*out = UART2->rbr;
			return 1;
		}
	}
	return 0;
}

void uart_set_baud(uint32_t baud)
{
	hal_uart_set_baudrate(&log_uart, baud);
}

void uart_init(void)
{
	hal_uart_defconfig_t cfg =
	{
		.baudrate = 115200,
		.flow_ctrl = UartFlowCtlNone,
		.word_len = 8,
		.stop_bit = 1,
		.parity_type = 0
	};
	hal_uart_stubs.hal_uart_init(&log_uart, 16, 15, &cfg);
}

u8 hal_flash_get_status(phal_spic_adaptor_t phal_spic_adaptor, u8 cmd)
{
	return hal_flash_stubs.hal_flash_get_status(phal_spic_adaptor, cmd);
}

void hal_flash_set_status(phal_spic_adaptor_t phal_spic_adaptor, u8 cmd, u8 data)
{
	hal_flash_stubs.hal_flash_set_status(phal_spic_adaptor, cmd, data);
}

void spic_tx_cmd(phal_spic_adaptor_t phal_spic_adaptor, u8 cmd, u8 data_phase_len, u8* pdata)
{
	hal_spic_stubs.spic_tx_cmd(phal_spic_adaptor, cmd, data_phase_len, pdata);
}

void hal_flash_set_write_enable(phal_spic_adaptor_t phal_spic_adaptor)
{
	hal_flash_stubs.hal_flash_set_write_enable(phal_spic_adaptor);
}

void hal_flash_enable_qpi(phal_spic_adaptor_t phal_spic_adaptor)
{
	hal_flash_stubs.hal_flash_enable_qpi(phal_spic_adaptor);
}

void hal_flash_set_quad_enable(phal_spic_adaptor_t phal_spic_adaptor)
{
	pflash_cmd_t cmd = phal_spic_adaptor->cmd;
	u8 flash_type = phal_spic_adaptor->flash_type;
	u8 status_value = 0;
	u8 data[2];

	switch(flash_type)
	{
		case FLASH_TYPE_WINBOND:
		case FLASH_TYPE_GD32:
		case FLASH_TYPE_BOYA:
		case FLASH_TYPE_XMC:
		case FLASH_TYPE_PUYA:
		case FLASH_TYPE_ZBIT:
		case FLASH_TYPE_GTEC:
			status_value = hal_flash_get_status(phal_spic_adaptor, cmd->rdsr2);
			if((status_value & 0x2) == 0)
			{
				hal_flash_set_status(phal_spic_adaptor, cmd->wrsr2, 0x2 | status_value);
			}
			break;

		case FLASH_TYPE_MXIC:
			status_value = hal_flash_get_status(phal_spic_adaptor, cmd->rdsr);
			if((status_value & 0x40) == 0)
			{
				hal_flash_set_status(phal_spic_adaptor, cmd->wrsr, 0x40 | status_value);
			}
			break;

		case FLASH_TYPE_GD:
		case FLASH_TYPE_XTX:
		case FLASH_TYPE_TSTE:
			data[1] = hal_flash_get_status(phal_spic_adaptor, cmd->rdsr2);
			if((data[1] & 0x2) == 0)
			{
				data[0] = hal_flash_get_status(phal_spic_adaptor, cmd->rdsr);
				data[1] |= 0x2;
				hal_flash_set_write_enable(phal_spic_adaptor);
				spic_tx_cmd(phal_spic_adaptor, cmd->wrsr, 2, data);
			}
			break;

		case FLASH_TYPE_EON:
			break;

		default:
			DBG_SPIF_ERR("Unknown flash type, cannot set QE bit!\n");
	}
}

void spic_config_auto_mode(phal_spic_adaptor_t phal_spic_adaptor)
{
	SPIC_Type* spic_dev = phal_spic_adaptor->spic_dev;
	pflash_cmd_t cmd = phal_spic_adaptor->cmd;
	spic_valid_cmd_t valid_cmd;
	u8 spic_bit_mode = phal_spic_adaptor->spic_bit_mode;
	u8 flash_type = phal_spic_adaptor->flash_type;


	/*Set default send cmd channel mode*/
	phal_spic_adaptor->spic_send_cmd_mode = SingleChnl;

	spic_disable_rtl8710c(spic_dev);
	valid_cmd.w = 0;
	valid_cmd.b.wr_blocking = ENABLE;
	valid_cmd.b.prm_en = ENABLE;

	spic_dev->valid_cmd = valid_cmd.w;

	switch(spic_bit_mode)
	{
		case SpicOneIOMode:
			spic_dev->read_fast_single = cmd->fread;
			break;

		case SpicDualOutputMode:        /*Enable 1-1-2*/
			spic_dev->read_dual_data = cmd->dread;
			spic_dev->valid_cmd_b.rd_dual_i = ENABLE;
			break;

		case SpicDualIOMode:            /*Enable 1-2-2*/
			spic_dev->read_dual_addr_data = cmd->str_2read;
			spic_dev->valid_cmd_b.rd_dual_io = ENABLE;
			break;

		case SpicQuadOutputMode:        /*Enable 1-1-4*/
			spic_dev->read_quad_data = cmd->qread;
			spic_dev->valid_cmd_b.rd_quad_o = ENABLE;
			if((flash_type == FLASH_TYPE_WINBOND)
				|| (flash_type == FLASH_TYPE_GD)
				|| (flash_type == FLASH_TYPE_GD32)
				|| (flash_type == FLASH_TYPE_ZBIT)
				|| (flash_type == FLASH_TYPE_XTX)
				|| (flash_type == FLASH_TYPE_GTEC)
				|| (flash_type == FLASH_TYPE_TSTE))
			{
				hal_flash_set_quad_enable(phal_spic_adaptor);
			}
			break;

		case SpicQuadIOMode:            /*Enable 1-4-4*/
			spic_dev->read_quad_addr_data_b.rd_quad_io_cmd = cmd->str_4read;
			spic_dev->valid_cmd_b.rd_quad_io = ENABLE;
			hal_flash_set_quad_enable(phal_spic_adaptor);
			break;

		case SpicQpiMode:               /*Enable 4-4-4*/
			spic_dev->read_quad_addr_data_b.rd_quad_io_cmd = cmd->str_4read;
			spic_dev->valid_cmd_b.rd_quad_io = ENABLE;
			hal_flash_enable_qpi(phal_spic_adaptor);
			break;

		default:
			DBG_SPIF_ERR("spic_config_auto_mode_rtl8710c : Invalid Bit Mode\r\n");
	}

	phal_spic_adaptor->addr_byte_num = ThreeBytesLength;

	spic_dev->auto_length_b.auto_addr_length = phal_spic_adaptor->addr_byte_num;
	spic_enable_rtl8710c(spic_dev);
}

void flash_init(void)
{
	flash_id = 0;
	memset(&hal_spic_adaptor, 0, sizeof(hal_spic_adaptor));
	// Retain the loader's pinmux. The ROM probes the ID and installs the
	// device and command pointers that auto mode dereferences. Use 1-1-1
	// so the stub does not need to alter the flash quad-enable bit.
	if(hal_spic_stubs.spic_init_setting(&hal_spic_adaptor, SpicOneIOMode) != HAL_OK ||
		!hal_spic_adaptor.spic_dev || !hal_spic_adaptor.cmd) return;
	spic_config_auto_mode(&hal_spic_adaptor);
	hal_spic_stubs.spic_config_user_mode(&hal_spic_adaptor);
	memcpy(&flash_id, hal_spic_adaptor.flash_id, 3);
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(off % FLASH_PAGE_SIZE || !range_is_within(off, FLASH_PAGE_SIZE, 0, flash_size)) return 0;
	hal_flash_stubs.hal_flash_page_program(&hal_spic_adaptor, FLASH_PAGE_SIZE, off, (uint8_t*)data);
	dcache_invalidate_by_addr((void*)(FLASH_BASE + off), FLASH_PAGE_SIZE);
	return 1;
}

int flash_erase_range(uint32_t src, uint32_t len)
{
	if(src % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE ||
		!range_is_within(src, len, 0, flash_size)) return 0;

	uint32_t cur = src;
	uint32_t end = src + len;

	while(cur < end)
	{
		if((cur % 0x10000U == 0) && (end - cur >= 0x10000U))
		{
			hal_flash_stubs.hal_flash_64k_block_erase(&hal_spic_adaptor, cur);
			cur += 0x10000U;
		}
		else
		{
			hal_flash_stubs.hal_flash_sector_erase(&hal_spic_adaptor, cur);
			cur += 0x1000U;
		}
	}

	dcache_invalidate_by_addr((void*)(FLASH_BASE + src), len);

	return 1;
}

int flash_erase_chip()
{
	hal_flash_stubs.hal_flash_chip_erase(&hal_spic_adaptor);
	dcache_invalidate_by_addr((void*)FLASH_BASE, flash_size);
	return 1;
}

int sha256_memory_hardware(uint32_t addr, uint32_t len)
{
	__attribute__((aligned(8))) uint8_t hash[32] = { 0 };
	if(hal_crypto_sha2_256_init() < 0) return -1;
	uint32_t remaining = len;
	while(remaining > 0)
	{
		uint32_t chunk = remaining > 0x10000 ? 0x10000 : remaining;
		if(hal_crypto_sha2_256_update((void*)addr, chunk) < 0) return -1;
		addr += chunk;
		remaining -= chunk;
	}
	if(hal_crypto_sha2_256_final((uint8_t*)&hash) < 0) return -1;
	memcpy(cmd_buf, hash, 32);
	return 1;
}

int read_efuse(void)
{
	memset(cmd_buf, 0, 0x200);
	for(uint16_t addr = 0; addr < 0x200; addr++)
	{
		uint32_t(*read)(uint32_t ctrl_setting, uint16_t addr, uint8_t* data, uint8_t ldo_voltage);
		if((addr < 0x130) || (addr >= (0x130 + 0x80)))
		{
			read = hal_efuse_stubs.hal_efuse_read;
		}
		else
		{
			read = hal_efuse_stubs.hal_sec_efuse_read;
		}

		if(!read(EFUSE_CTRL_SETTING, addr, cmd_buf + addr, LDO_OUT_DEFAULT_VOLT)) return -1;
	}
	return 0x200;
}

int read_factory_mac(uint8_t mac[6])
{
	for(uint8_t i = 0; i < 6; i++)
	{
		if(!hal_efuse_stubs.hal_efuse_read(EFUSE_CTRL_SETTING, 0x27 + i, &mac[i], LDO_OUT_DEFAULT_VOLT)) return -1;
	}
	return 1;
}

uint8_t get_chip_data(void)
{
	uint8_t efuse_chip_id;
	if(!hal_efuse_stubs.hal_efuse_read(EFUSE_CTRL_SETTING, 0x1F8, &efuse_chip_id, LDO_OUT_DEFAULT_VOLT)) return 0;
	WRITE_REG32(cmd_buf, 0x34B6B640); // RTL8710C
	WRITE_REG32(cmd_buf + 4, efuse_chip_id);
	WRITE_REG32(cmd_buf + 8, READ_REG32(0x400001F0));
	return 12;
}

uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	uint32_t out_offset = 0;
	for(uint32_t blk = 0; blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(remain > 0)
		{
			uint32_t len = remain > 4 ? 4 : remain;
			if(otp_mode)
				hal_flash_stubs.hal_flash_stream_read(&hal_spic_adaptor, len, addr, cmd_buf + out_offset);
			else
			{
				uint8_t orig_cmd = hal_spic_adaptor.read_cmd;
				hal_spic_adaptor.read_cmd = 0x48;
				hal_flash_stubs.hal_flash_stream_read(&hal_spic_adaptor, len, addr, cmd_buf + out_offset);
				hal_spic_adaptor.read_cmd = orig_cmd;
			}
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	return out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	hal_spic_stubs.spic_tx_cmd(&hal_spic_adaptor, cmd, 0, 0);
}

#undef memset
#undef memcpy
__attribute__((used))
void* memset(void* dst0, int val, size_t length)
{
	return utility_stubs.memset(dst0, val, length);
}

__attribute__((used))
void* memcpy(void* dest, const void* src, size_t n)
{
	return utility_stubs.memcpy(dest, src, n);
}

extern int main(void);

__attribute__((section(".start"), used))
void flasher_main(void)
{
	__asm volatile ("cpsid i" : : : "memory");
	// 0 - 100mhz, 1 - 50mhz, 2 - 25mhz
	//WRITE_REG32(0x40000250, READ_REG32(0x40000250) & 0xfffcffff | 0 << 0x10);
	memset(__bss_start__, 0, (__bss_end__ - __bss_start__));
	hal_crypto_engine_init();
	main();
}
