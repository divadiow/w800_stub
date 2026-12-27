// Fake register values and ROM calls only. No serial device or flash required.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>

static uint32_t recorded_baud, flash_id;
#if PLATFORM_RTL8710C
#include "../platforms/RTL8710C/rtl8710c_hal.h"
#undef UART2
static struct {
	struct { unsigned tx_fifo_lv; } tflvr_b;
	struct { unsigned rx_fifo_lv; } rflvr_b;
	uint32_t thr, rbr;
} uart;
#define UART2 (&uart)
static hal_uart_adapter_t log_uart;
static hal_status_t init(phal_uart_adapter_t a, u8 tx, u8 rx, phal_uart_defconfig_t c)
{
	assert(a == &log_uart && tx == 16 && rx == 15);
	assert(!c->flow_ctrl && c->word_len == 8 && c->stop_bit == 1 && !c->parity_type);
	recorded_baud = c->baudrate;
	return HAL_OK;
}
static hal_status_t set_baud(phal_uart_adapter_t a, u32 speed)
{
	assert(a == &log_uart);
	recorded_baud = speed;
	return HAL_OK;
}
const hal_uart_func_stubs_t hal_uart_stubs = {.hal_uart_init=init, .hal_uart_set_baudrate=set_baud};
hal_spic_adaptor_t hal_spic_adaptor;
void spic_config_auto_mode(phal_spic_adaptor_t a);
static unsigned writes, enabled, qpi;
static u8 status[2];
static u8 get_status(void* a, u8 cmd)
{
	assert(a == &hal_spic_adaptor && (cmd == 5 || cmd == 0x35));
	return status[cmd == 0x35];
}
static void set_status(void* a, u8 cmd, u8 byte)
{
	assert(a == &hal_spic_adaptor && (cmd == 1 || cmd == 0x31));
	status[cmd == 0x31] = byte;
	writes++;
}
static void enable(void* a) { assert(a == &hal_spic_adaptor); enabled++; }
static void enable_qpi(void* a) { assert(a == &hal_spic_adaptor); qpi++; }
static void tx(phal_spic_adaptor_t a, u8 cmd, u8 size, u8* data)
{
	assert(a == &hal_spic_adaptor && enabled == 1 && cmd == 1 && size == 2);
	memcpy(status, data, 2);
	writes++;
}
static unsigned fail, configured;
static SPIC_Type controller;
static flash_cmd_t commands = {.fread=0x0b};
static hal_status_t setup(phal_spic_adaptor_t a, u8 mode)
{
	assert(a == &hal_spic_adaptor && mode == SpicOneIOMode);
	assert(!flash_id && !a->cmd && !a->spic_dev);
	memcpy(a->flash_id, "\xef\x40\x16", 3);
	if(fail != 2) a->cmd = &commands;
	if(fail != 3) a->spic_dev = &controller;
	return fail == 1 ? HAL_ERR_HW : HAL_OK;
}
static void user_mode(phal_spic_adaptor_t a)
{
	assert(a == &hal_spic_adaptor && controller.ssienr && controller.read_fast_single == 0x0b);
	configured++;
}
const hal_spic_func_stubs_t hal_spic_stubs = {
	.spic_tx_cmd=tx, .spic_init_setting=setup, .spic_config_user_mode=user_mode
};
const hal_flash_func_stubs_t hal_flash_stubs = {
	.hal_flash_get_status=get_status, .hal_flash_set_status=set_status,
	.hal_flash_set_write_enable=enable, .hal_flash_enable_qpi=enable_qpi
};
#else
#include "modes.inc"
static uint8_t cmd_buf[20] __attribute__((aligned(4)));
#define WRITE_REG32(addr, val) (*(uint32_t*)(addr) = (val))
static struct {
	uint32_t FALSH_quad_valid_cmd, FALSH_dual_valid_cmd;
	uint8_t FLASH_Id, FLASH_rd_dummy_cyle[3], FLASH_cur_cmd, FLASH_pseudo_prm_en;
	uint8_t FLASH_rd_sample_phase, FLASH_cmd_rd_id, FLASH_cmd_chip_e, FLASH_addr_phase_len;
} flash_init_para;
static void defaults(void)
{
	flash_init_para.FLASH_cmd_rd_id = 0x9f;
	memset(flash_init_para.FLASH_rd_dummy_cyle, 8, 3);
}
#define FLASH_StructInit(p) defaults()
static uint32_t id;
static void FLASH_RxCmd(uint8_t cmd, unsigned len, uint8_t* data)
{
	assert(cmd == 0x9f && len == 3);
	memcpy(data, &id, 3);
}
#if PLATFORM_RTL8710B || PLATFORM_RTL8720D
static unsigned tx_byte, ready, polls;
#define UART_Writable(dev) 1
#define UART_CharPut(dev,b) (tx_byte = b)
#define UART_Readable(dev) (++polls >= ready)
#define UART_CharGet(dev,out) (*(out) = 0xe5)
#define UART_SetBaud(dev,speed) (recorded_baud = speed)
#define Cache_Enable(x) ((void)0)
#define Cache_Flush() ((void)0)
#define PINMUX_Ctrl(a,b,c) assert((a)==10 && (b)==0 && (c)==1)
#define FLASH_CalibrationNewCmd(x) ((void)0)
#define FLASH_ClockDiv(x) ((void)0)
#define RCC_PeriphClockCmd(a,b,c) ((void)0)
#define FLASH_SetStatus(a,b,c) assert(0)
#define DCache_Invalidate(addr,n) assert((n)==8)
static const uint32_t SPIC_CALIB_PATTERN[2] = {0x96969999,0xFC66CC3F};
static uint32_t mapped[2];
#define FLASH_BASE mapped
static unsigned attempt, lock_at;
static void FLASH_Init(unsigned width)
{
	static const uint8_t widths[] = {2,2,1,1,0}, cmds[] = {0xeb,0x6b,0xbb,0x3b,3};
	assert(attempt < 5 && widths[attempt] == width);
	assert(flash_init_para.FLASH_cur_cmd == cmds[attempt]);
	if(++attempt == lock_at) memcpy(mapped, SPIC_CALIB_PATTERN, 8);
}
static uint32_t crc32_get(const void* p, unsigned len)
{
	assert(p == mapped && len == 8);
	return 0x12345678;
}
static uint32_t cut, chip;
#define READ_REG32(a) ((a)==0x480003f0 ? cut : chip)
#define SYSCFG_GetChipInfo() 0x8123
#define SYSCFG_ROMINFO_Get() 0x4567
#else
static struct { uint32_t LOGUART_UART_LSR, LOGUART_UART_THRx[1], LOGUART_UART_RBR; } port;
#define UART (&port)
#define LOGUART_SetBaud(dev,speed) (recorded_baud = speed)
static unsigned clock_source, wake, four, switches;
#define RCC_PeriphClockSource_SPIC(n) (clock_source = (n))
#define FLASH_DeepPowerDown(n) (wake = !(n))
#define SYSCFG_OTP_SPICAddr4ByteEn() four
#define ADDR_4_BYTE 4
#define FLASH_Addr4ByteEn() (++switches)
#endif
#endif

#include "rtl_extra.inc"

int main(void)
{
	uint8_t value = 0x42;
#if PLATFORM_RTL8710B || PLATFORM_RTL8720D
	ready = 5;
#endif
	assert(!uart_getc_timeout(&value, 0) && !uart_getc_timeout(&value, 3) && value == 0x42);
#if PLATFORM_RTL8710C
	uart_init();
	assert(recorded_baud == 115200);
	uart.rflvr_b.rx_fifo_lv = 1;
	uart.rbr = 0xe5;
#elif PLATFORM_RTL8720E || PLATFORM_RTL8721DA
	port.LOGUART_UART_LSR = 0x41;
	port.LOGUART_UART_RBR = 0xe5;
#endif
	assert(uart_getc_timeout(&value, 2) && value == 0xe5);
	uart_set_baud(921600);
	assert(recorded_baud == 921600);
	uart_putc(0xaa);
#if PLATFORM_RTL8710C
	assert(uart.thr == 0xaa);
	for(fail = 0; fail < 4; ++fail)
	{
		configured = 0;
		flash_id = UINT32_MAX;
		hal_spic_adaptor.cmd = &commands;
		hal_spic_adaptor.spic_dev = &controller;
		flash_init();
		assert(flash_id == (fail ? 0 : 0x1640ef) && configured == !fail);
	}
	SPIC_Type regs = {0};
	flash_cmd_t cmd = {.rdsr=5, .wrsr=1, .rdsr2=0x35, .wrsr2=0x31, .str_4read=0xeb};
	hal_spic_adaptor.spic_dev = &regs;
	hal_spic_adaptor.cmd = &cmd;
	for(unsigned type = 0; type < 3; ++type)
	{
		const u8 parts[] = {FLASH_TYPE_WINBOND, FLASH_TYPE_GD, FLASH_TYPE_MXIC};
		hal_spic_adaptor.flash_type = parts[type];
		hal_spic_adaptor.spic_bit_mode = SpicQuadIOMode;
		status[0] = 0x84;
		status[1] = 0x08;
		writes = enabled = 0;
		spic_config_auto_mode(&hal_spic_adaptor);
		assert(regs.ssienr && regs.valid_cmd_b.rd_quad_io);
		assert(regs.read_quad_addr_data_b.rd_quad_io_cmd == 0xeb);
		assert(status[0] == (type == 2 ? 0xc4 : 0x84));
		assert(status[1] == (type == 2 ? 8 : 10));
		spic_config_auto_mode(&hal_spic_adaptor);
		assert(writes == 1 && enabled == (type == 1));
	}
	hal_spic_adaptor.spic_bit_mode = SpicQpiMode;
	spic_config_auto_mode(&hal_spic_adaptor);
	assert(qpi == 1);
#else
	uint32_t* info = (uint32_t*)cmd_buf;
#if PLATFORM_RTL8710B || PLATFORM_RTL8720D
	assert(tx_byte == 0xaa && polls == 5);
	for(lock_at = 1; lock_at <= 5; lock_at++)
	{
		attempt = 0;
		memset(mapped, 0, 8);
		id = lock_at == 5 ? 0x164020 : 0x1640ef;
		flash_init();
		assert(flash_id == id && attempt == lock_at);
		assert(flash_init_para.FLASH_cmd_chip_e == (lock_at == 5 ? 0xc7 : 0));
	}
#if PLATFORM_RTL8710B
	assert(get_chip_data() == 4 && info[0] == 0x43b186d6);
	uint32_t crc;
	assert(crc32_memory((uintptr_t)mapped, 8, &crc) && crc == 0x12345678);
#else
	for(cut = 0; cut < 64; cut++)
		for(chip = 0; chip <= 256; chip += 256)
		{
			assert(get_chip_data() == 16 && info[0] == 0xa8949dba);
			assert(info[1] == 0x8123 && info[3] == 0x4567);
			assert(info[2] == (cut >= 16 ? cut % 16 : !chip ? 0 : cut ? cut : 1));
		}
#endif
#else
	assert(port.LOGUART_UART_THRx[0] == 0xaa);
	for(four = 0; four <= 1; four++)
	{
		flash_init_para.FLASH_addr_phase_len = 3;
		id = 0x1640ef;
		wake = 0;
		clock_source = 9;
		flash_init();
		assert(flash_id == id && wake && flash_init_para.FLASH_addr_phase_len == 3 + four);
#if PLATFORM_RTL8720E
		assert(clock_source == 2 && !switches);
		assert(get_chip_data() == 4 && info[0] == 0xdf93ad2c);
#else
		assert(!clock_source && switches == four);
		assert(get_chip_data() == 4 && info[0] == 0xf9073ab3);
#endif
	}
#endif
#endif
}
