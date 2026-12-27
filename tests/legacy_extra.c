/* Exercise production code with synthetic UART, register and ROM state. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#if PLATFORM_LN882H || PLATFORM_LN8825
static uint32_t cells[0x10000 / 4];
static uint32_t* ln_reg(uint32_t addr)
{
	assert(addr >= 0x40000000 && addr < 0x40010000 && !(addr & 3));
	return &cells[(addr & 65535) / 4];
}
#include "regs.inc"
#ifndef REG32
#define REG32(a) (*ln_reg(a))
#endif
#endif
#include "../platforms/hal_generic.h"
_Alignas(4) uint8_t cmd_buf[BUF_SIZE];
uint32_t flash_id, flash_size = 0x200000;
static uint8_t sample(uint32_t a) { return (a ^ (a >> 7) ^ (a >> 15)) & 255; }

#if PLATFORM_LN882H || PLATFORM_LN8825 || PLATFORM_MT7697
static unsigned fail, calls, mode, sent;
static int transfer(uint8_t opcode, const uint8_t* cmd, uint32_t n, uint8_t* buf, uint32_t len)
{
	assert(cmd[0] == opcode);
	assert(n == (opcode == 3 ? 4 : 5));
	if(n == 5) assert(cmd[4] == 0);
	if(++calls == fail) return 0;
	uint32_t a = (cmd[1]<<16) | (cmd[2]<<8) | cmd[3];
	for(unsigned i = 0; i < len; ++i) buf[i] = sample(a+i);
	return 1;
}
#endif

#if PLATFORM_LN882H || PLATFORM_LN8825
static bool flash_fault;
static int cached = 1;
static void cache_disable(void) { assert(cached); cached = 0; }
static void cache_enable(void) { assert(!cached); cached = 1; }
static void spi_command(uint8_t c) { assert(!cached); sent = c; }
#define FLASH_READ_SECURITY 0x48
static void spi_read(const uint8_t* cmd, uint32_t n, uint8_t* p, uint32_t len)
{
	assert(!cached && len <= 16);
	flash_fault = !transfer(mode ? 0x0b : 0x48, cmd, n, p, len);
}
uint16_t crc16_ccitt(const char* p, int n)
{
	assert(n == 9 && !memcmp(p, "123456789", n));
	return 0x31c3;
}
#if PLATFORM_LN882H
#define STATUS UART_REG(LN882H_UART_ISR)
#define RX UART_REG(LN882H_UART_RDR)
#define TX UART_REG(LN882H_UART_TDR)
#define READY 0xa0
#define PRODUCT 0xa40b7429
#else
#define STATUS LN8825_UART_REG(LN8825_UART_LSR)
#define RX LN8825_UART_REG(LN8825_UART_RBR_THR_DLL)
#define TX RX
#define READY 0x41
#define PRODUCT 0x8abf79a8
#endif
#elif PLATFORM_OPL1000A2
static S_DbgUart_Reg_t dbg;
#undef DBG_UART
#define DBG_UART (&dbg)
#define STATUS dbg.STATE
#define RX dbg.DATA
#define TX RX
#define READY 2
#define PRODUCT 0xaa5d6ac8
static uint32_t rate;
static uint32_t set_rate(uint32_t n) { return rate = n; }
static uint8_t* otp(uint16_t offset, uint8_t* data, uint16_t n)
{
	assert(!offset && n == 512);
	for(unsigned i=0; i<n; ++i) data[i] = sample(i);
	return data;
}
T_Hal_Sys_OtpRead Hal_Sys_OtpRead = otp;
T_Hal_DbgUart_BaudRateSet Hal_DbgUart_BaudRateSet = set_rate;
#elif PLATFORM_RDA5981
static struct { uint32_t IER,LCR,DLL,DLH,DL2,LSR,RBR; } uart;
static struct { uint32_t CORECFG; } sys;
static struct { uint32_t REVID; } gpio;
static struct { volatile uint32_t dma_src,dma_len,dma_int_out,dma_ctrl; } dma;
static uint32_t rf, failed, page_no, step, command;
static volatile uint32_t page_reg;
#undef RDA_GPIO
#undef RDA_UART0
#undef RDA_SCU
#undef RF_SPI_REG
#undef RDA_DMACFG
#define RDA_GPIO (&gpio)
#define RDA_UART0 (&uart)
#define RDA_SCU (&sys)
#define RF_SPI_REG rf
#define RDA_DMACFG (&dma)
#define STATUS uart.LSR
#define RX uart.RBR
#define READY 1
#define PRODUCT 0x7272742e
static int flash_fault(void) { ++failed; return 0; }
static int wait_busy_down(void) { return !failed; }
static int spi_wip_reset(void) { return 1; }
#undef WRITE_REG32
#define WRITE_REG32(a,v) do { if((uintptr_t)(a)==FLASH_CTL_TX_CMD_ADDR_REG) command=(v); else *(uint32_t*)(uintptr_t)(a)=(v); } while(0)
static void latch(unsigned loops)
{
	assert(loops == 2000 && page_no < 16);
	unsigned base = 0x02b80000 | (page_no << 4);
	uint32_t seq[] = {0x03b80000, base|14, base|15, base|14, base, 0x03bf0000};
	assert(page_reg == seq[step++]);
	if(step == 6) { step = 0; page_reg = 0xb400 + page_no++; }
}
#define delay_loops latch
#elif PLATFORM_MT7697
static uint32_t uart[32], pwr, clock_cfg, ee, ctrl, stuck;
#define STATUS uart[UART_LSR/4]
#define RX uart[0]
#define TX RX
#define READY 0x21
#define PRODUCT 0xddd6ded1
#define MT_SPI_POLLS 5
#undef REG32
#undef REG16
#undef READ_REG32
#undef WRITE_REG32
#define REG32(a) uart[((a)-CM4_UART1_BASE)/4]
#define REG16(a) REG32(a)
static uint32_t read_reg(uintptr_t a)
{
	if(a == SYS_EE_CTRL) return ee;
	if(a == SYS_EFUSE_CTRL) return ctrl;
	if(a >= SYS_EFUSE_RDATA0 && a <= SYS_EFUSE_RDATA3)
		return ((ctrl >> 16) & 0x3ff) + a - SYS_EFUSE_RDATA0;
	if(a == TOP_CFG_CM4_PWR_CTL_CR) return pwr | (1<<26);
	if(a == TOP_CFG_CM4_CKG_EN0) return clock_cfg;
	if(a == 0x830081c0) return 0x4000;
	assert(a == CM4_UART1_BASE || a == CM4_UART1_BASE + UART_LSR);
	return REG32(a);
}
static void write_reg(uintptr_t a, uint32_t value)
{
	if(a == SYS_EFUSE_CTRL)
	{
		assert(value & BIT(30));
		ctrl = value & ~(BIT(29) | BIT(30));
		if(stuck) ctrl |= BIT(30);
		if(!(ctrl & (16<<16))) ctrl |= BIT(29);
	}
	else if(a == TOP_CFG_CM4_PWR_CTL_CR) pwr = value;
	else if(a == TOP_CFG_CM4_CKG_EN0) clock_cfg = value;
	else if(a == CM4_UART1_BASE) TX = value;
	else { assert(a == (uintptr_t)cmd_buf || a == (uintptr_t)(cmd_buf+4)); memcpy((void*)a,&value,4); }
}
#define READ_REG32(a) read_reg((uintptr_t)(a))
#define WRITE_REG32(a,v) write_reg((uintptr_t)(a),v)
static int sfc_cmd(uint8_t* cmd, uint8_t n, uint8_t* buf, uint8_t len)
{
	if(n == 1) { assert(!len && !buf); sent = *cmd; return 1; }
	assert(len && len <= 128);
	return transfer(mode == 2 ? 0x0b : mode ? 3 : 0x48, cmd, n, buf, len);
}
uint32_t Crc32Table[256];
static uint32_t advance(uint32_t x)
{
	for(int i=0; i<8; ++i) x = (x>>1) ^ ((x&1) ? 0xedb88320U : 0);
	return x;
}
#endif

#include "legacy.inc"
int main(void)
{
	memset(cmd_buf, 0xa5, sizeof(cmd_buf));
	uint8_t v = 77;
	assert(!uart_getc_timeout(&v, 4) && v == 77);
	STATUS = READY;
#if PLATFORM_LN882H || PLATFORM_LN8825
#if PLATFORM_LN882H
	apb0_clock_hz = 40000000;
#endif
	uart_init();
	assert(TX == 6);
#if PLATFORM_LN882H
	assert(UART_REG(LN882H_UART_BRR) == 5555);
	assert(CMP_REG(LN882H_CMP_FUNC_ISEL0) == 0x03020000);
#else
	assert(LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_MUX) == 0x04050000);
#endif
	assert(crc16_xmodem((uint8_t*)"123456789", 9) == 0x31c3);
	for(unsigned i=0; i<16; ++i) REG32(0x40001820 + 4*i) = 111+i;
	assert(read_efuse() == 64 && cmd_buf[64] == 0xa5);
	for(unsigned i=0; i<16; ++i) assert(cmd_buf[4*i] == 111+i);
#elif PLATFORM_OPL1000A2
	uart_set_baud(230400);
	assert(rate == 230400);
	assert(read_efuse() == 512 && cmd_buf[512] == 0xa5);
	for(unsigned i=0; i<512; ++i) assert(cmd_buf[i] == sample(i));
#elif PLATFORM_RDA5981
	gpio.REVID = 42;
	uart.IER = 3;
	uart_set_baud(115200);
	assert(uart.IER == 3 && !uart.LCR && uart.DLL == 43 && !uart.DLH && uart.DL2 == 0x33);
	rda_ccfg_ck();
	assert((rf & (1<<12)) && (rf & (1<<25)));
	assert(read_efuse() == 32 && page_no == 16 && cmd_buf[32] == 0xa5);
	for(unsigned i=0; i<16; ++i) assert(cmd_buf[i*2]==i && cmd_buf[i*2+1]==0xb4);
	hal_spi_cmd(0x9f);
	assert(command == 0x9f);
	dma.dma_int_out = 3;
	rda_crc_start(0x1234, 32);
	assert(dma.dma_src == 0x1234 && dma.dma_len == 32 && dma.dma_ctrl == 0x20000008 && dma.dma_int_out == 2);
	dma.dma_int_out = 1;
	assert(dma_wait());
	dma.dma_int_out = 0;
	assert(!dma_wait() && failed == 1);
#elif PLATFORM_MT7697
	gXtalFreq = 26000000;
	uart_set_baud(115200);
	assert(uart[UART_LCR/4] == 3);
	set_cpu_freq_192mhz();
	assert((pwr & 0x30040000) == 0x30040000 && clock_cfg == 0x4084);
	ee = SYS_EE_CTRL_EXT_EE_SEL;
	assert(!read_efuse());
	ee = 0;
	assert(read_efuse() == 512 && cmd_buf[512] == 0xa5);
	for(unsigned i=0; i<512; i+=4)
		assert(load_le32(cmd_buf+i) == ((i & 16) ? UINT32_MAX : i));
	stuck = 1;
	assert(read_efuse() == -1);
	mode = 2;
	for(unsigned i=0; i<256; ++i) Crc32Table[i] = advance(i);
	uint32_t result, expected = ~0U;
	for(unsigned i=0; i<BUF_SIZE+13; ++i) expected = advance(expected ^ sample(0x1fff+i));
	assert(crc32_memory(0x1fff, BUF_SIZE+13, &result) && result == ~expected);
	fail = calls+2;
	assert(!crc32_memory(0, 129, &result));
#endif
#ifndef PLATFORM_RDA5981
	uart_putc(0xdf);
	assert((uint8_t)TX == 0xdf);
#endif
	RX = 0xb0;
	assert(!uart_getc_timeout(&v,0));
	assert(uart_getc_timeout(&v,1) && v == 0xb0);
	assert(get_chip_data() >= 4 && load_le32(cmd_buf) == PRODUCT);
#if PLATFORM_LN882H || PLATFORM_LN8825 || PLATFORM_MT7697
	hal_spi_cmd(0x9f);
	assert(sent == 0x9f);
	for(mode=0; mode<2; ++mode)
	{
		memset(cmd_buf,0xa5,sizeof(cmd_buf));
		assert(hal_read_otp(259,3,0x1000,0x3000,mode) == 777 && cmd_buf[777] == 0xa5);
		for(unsigned i=0;i<777;++i)
			assert(cmd_buf[i] == sample(0x3000 + (i/259)*0x1000 + i%259));
	}
	mode = 0;
	fail = calls+2;
	assert(hal_read_otp(259,1,0,0,0) == UINT32_MAX);
#endif
}
