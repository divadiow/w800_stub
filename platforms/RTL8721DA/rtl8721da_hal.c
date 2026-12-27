#include "../hal_generic.h"

#define UART LOGUART_DEV
const uint16_t Flash_Speed = CLKDIV(2);

#ifndef DISABLE_KV

const uint32_t LFS_FLASH_BASE_ADDR = 0x083E0000;
const uint32_t LFS_FLASH_SIZE = 0x20000;
static uint8_t lfs_read_cache[RTL_KV_CACHE_SIZE] __attribute__((aligned(8)));
static uint8_t lfs_prog_cache[RTL_KV_CACHE_SIZE] __attribute__((aligned(8)));
static uint8_t lfs_lookahead[8] __attribute__((aligned(8)));
lfs_t g_lfs = { 0 };
int lfs_nor_read(const struct lfs_config* c, lfs_block_t block, lfs_off_t off, void* buffer, lfs_size_t size);

int lfs_nor_prog(const struct lfs_config* c, lfs_block_t block, lfs_off_t off, const void* buffer, lfs_size_t size);

int lfs_nor_erase(const struct lfs_config* c, lfs_block_t block);

int lfs_diskio_sync(const struct lfs_config* c);

struct lfs_config g_nor_lfs_cfg = {
	.read = lfs_nor_read,
	.prog = lfs_nor_prog,
	.erase = lfs_nor_erase,
	.sync = lfs_diskio_sync,

	.read_size = 1,
	.prog_size = 1,
	.block_size = 4096,
	.lookahead_size = 8,
	.cache_size = sizeof(lfs_read_cache),
	.read_buffer = lfs_read_cache,
	.prog_buffer = lfs_prog_cache,
	.lookahead_buffer = lfs_lookahead,
	.block_cycles = 100,
};

static int lfs_nor_valid(const struct lfs_config* c, lfs_block_t block, lfs_off_t off, lfs_size_t size)
{
	return c->block_size == FLASH_SECTOR_SIZE && block < c->block_count &&
		block < LFS_FLASH_SIZE / FLASH_SECTOR_SIZE &&
		off < c->block_size && size <= c->block_size - off;
}

int lfs_nor_read(const struct lfs_config* c, lfs_block_t block, lfs_off_t off, void* buffer, lfs_size_t size)
{
	if(!size) return LFS_ERR_OK;
	if(!lfs_nor_valid(c, block, off, size)) return LFS_ERR_IO;
	memcpy(buffer, (const void*)(LFS_FLASH_BASE_ADDR + c->block_size * block + off), size);
	return LFS_ERR_OK;
}

int FLASH_WriteStream(uint32_t address, uint32_t len, uint8_t* pbuf)
{
	if(!len) return 1;
	if(!range_is_within(address, len, 0, flash_size)) return 0;
	uint32_t pos = 0;
	while(pos < len)
	{
		uint32_t room = FLASH_PAGE_SIZE - (address + pos) % FLASH_PAGE_SIZE;
		uint32_t n = MIN(len - pos, room);
		FLASH_TxData(address + pos, n, pbuf + pos);
		pos += n;
	}
	DCache_Invalidate(FLASH_BASE + address, len);
	// The ROM supplies no completion status. Compare after cache invalidation.
	return !memcmp((const void*)(FLASH_BASE + address), pbuf, len);
}

int lfs_nor_prog(const struct lfs_config* c, lfs_block_t block, lfs_off_t off, const void* buffer, lfs_size_t size)
{
	if(!size) return LFS_ERR_OK;
	if(!lfs_nor_valid(c, block, off, size)) return LFS_ERR_IO;
	uint32_t addr = LFS_FLASH_BASE_ADDR - FLASH_BASE + c->block_size * block + off;
	return FLASH_WriteStream(addr, size, (uint8_t*)buffer) ? LFS_ERR_OK : LFS_ERR_IO;
}

int lfs_nor_erase(const struct lfs_config* c, lfs_block_t block)
{
	if(!lfs_nor_valid(c, block, 0, FLASH_SECTOR_SIZE)) return LFS_ERR_IO;
	uint32_t addr = LFS_FLASH_BASE_ADDR + c->block_size * block;
	if(!flash_erase_range(addr - FLASH_BASE, FLASH_SECTOR_SIZE)) return LFS_ERR_IO;
	return buffer_is_erased((const uint8_t*)addr, FLASH_SECTOR_SIZE) ? LFS_ERR_OK : LFS_ERR_IO;
}

int lfs_diskio_sync(const struct lfs_config* c)
{
	(void)c;
	return LFS_ERR_OK;
}

#endif

void uart_putc(uint8_t b)
{
	while(!(UART->LOGUART_UART_LSR & (1 << 6)));
	UART->LOGUART_UART_THRx[0] = b;
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(UART->LOGUART_UART_LSR & 1)
		{
			*out = UART->LOGUART_UART_RBR;
			return 1;
		}
	}
	return 0;
}

void uart_set_baud(uint32_t baud)
{
	LOGUART_SetBaud(UART, baud);
}

void flash_init(void)
{
	RCC_PeriphClockSource_SPIC(0);
	FLASH_DeepPowerDown(0);
	if(SYSCFG_OTP_SPICAddr4ByteEn())
	{
		flash_init_para.FLASH_addr_phase_len = ADDR_4_BYTE;
	}
	if(flash_init_para.FLASH_addr_phase_len == ADDR_4_BYTE)
	{
		FLASH_Addr4ByteEn();
	}
	FLASH_StructInit(&flash_init_para);
	FLASH_RxCmd(flash_init_para.FLASH_cmd_rd_id, 3, (uint8_t*)&flash_id);
}

int flash_program_page(uint32_t off, const uint8_t* data)
{
	if(off % FLASH_PAGE_SIZE || !range_is_within(off, FLASH_PAGE_SIZE, 0, flash_size)) return 0;
	FLASH_TxData(off, FLASH_PAGE_SIZE, (uint8_t*)data);
	DCache_Invalidate(FLASH_BASE + off, FLASH_PAGE_SIZE);
	WATCHDOG_REFRESH();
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
			FLASH_Erase(EraseBlock, cur);
			cur += 0x10000U;
			WATCHDOG_REFRESH();
		}
		else
		{
			FLASH_Erase(EraseSector, cur);
			cur += 0x1000U;
		}
	}
	DCache_Invalidate(FLASH_BASE + src, len);

	return 1;
}

int flash_erase_chip()
{
	WATCHDOG_REFRESH();
	FLASH_Erase(EraseChip, 0);
	WATCHDOG_REFRESH();
	SCB_InvalidateDCache();
	return 1;
}

__attribute__((optimize("O1")))
int sha256_memory_hardware(uint32_t addr, uint32_t len)
{
	__attribute__((aligned(32))) uint8_t hash[32] = { 0 };
	hw_sha_context ctx = { 0 };
	if(rtl_crypto_sha2_init(SHA2_256, &ctx) < 0) return -1;
	uint32_t remaining = len;
	while(remaining > 0)
	{
		uint32_t chunk = remaining > 0x40000 ? 0x40000 : remaining;
		WATCHDOG_REFRESH();
		if(rtl_crypto_sha2_update((uint8_t*)addr, chunk, &ctx) < 0) return -1;
		addr += chunk;
		remaining -= chunk;
	}

	if(rtl_crypto_sha2_final(hash, &ctx) < 0) return -1;
	memcpy(cmd_buf, hash, 32);
	return 1;
}

int read_efuse(void)
{
	if(OTP_LogicalMap_Read(cmd_buf, 0, 0x400) != 1U) return -1;
	return 0x400;
}

__attribute__((optimize("O1")))
uint32_t hal_read_otp(uint32_t otp_block_size, uint32_t otp_block_count, uint32_t otp_interval, uint32_t otp_start_addr, uint32_t otp_mode)
{
	FLASH_SetSpiMode(&flash_init_para, 0);
	uint32_t out_offset = 0;
	bool any_valid = false;
	for(uint32_t blk = 0; blk < otp_block_count; ++blk)
	{
		uint32_t addr = otp_start_addr + blk * otp_interval;
		uint32_t remain = otp_block_size;

		while(remain > 0)
		{
			uint32_t len = remain > 4 ? 4 : remain;
			uint8_t* dst = cmd_buf + out_offset;
			if(otp_mode)
				FLASH_RxData(0x03, addr, len, dst);
			else
				FLASH_RxData(0x48, addr, len, dst);

			if(!(dst[0] == 0x00 && dst[1] == 0xFF && dst[2] == 0xFF && dst[3] == 0xFF))
			{
				any_valid = true;
			}
			addr += len;
			out_offset += len;
			remain -= len;
		}
	}
	FLASH_SetSpiMode(&flash_init_para, flash_init_para.FLASH_cur_bitmode);
	if(!any_valid)
		return -1;
	return out_offset;
}

void hal_spi_cmd(uint8_t cmd)
{
	FLASH_TxCmd(cmd, 0, 0);
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0xF9073AB3); // RTL8721DA
	return 4;
}

void PLL_Cmd(uint32_t status)
{
	PLL_TypeDef* PLL = (PLL_TypeDef*)PLL_BASE;
	if(status == 0)
	{
		PLL->PLL_CTRL0 &= ~(PLL_BIT_REG_CK_EN);
		PLL->PLL_CTRL0 &= ~(PLL_BIT_POW_PLL);
		PLL->PLL_PS &= (~(PLL_BIT_EN_CK400M | PLL_BIT_EN_CK400M_PS));
		PLL->PLL_PS &= ~PLL_BIT_POW_CKGEN;

		PLL->PLL_CTRL0 &= ~PLL_BIT_POW_ERC;
	}
	else
	{
		PLL->PLL_CTRL0 |= PLL_BIT_POW_ERC;
		DelayUs(1);
		PLL->PLL_PS |= PLL_BIT_EN_CK400M | PLL_BIT_EN_CK400M_PS;
		PLL->PLL_PS |= PLL_BIT_POW_CKGEN;
		PLL->PLL_CTRL0 |= PLL_BIT_POW_PLL;
		PLL->PLL_CTRL0 |= PLL_BIT_REG_CK_EN;
		while(!(PLL->PLL_STATE & PLL_BIT_CKRDY_PLL));
	}
}

void PLL_ClkSet(uint32_t PllClk)
{
	PLL_TypeDef* PLL = (PLL_TypeDef*)PLL_BASE;
	uint32_t Div, FoF, FoN, Temp;
	uint32_t XtalClk = XTAL_ClkGet();

	PLL_Cmd(0);

	if(PllClk > 600 * 1000 * 1000)
	{
		PLL->PLL_CTRL0 &= ~PLL_MASK_REG_RS_SET;
		PLL->PLL_CTRL0 |= PLL_REG_RS_SET(PLL_RS_5K);
	}
	else
	{
		PLL->PLL_CTRL0 &= ~PLL_MASK_REG_RS_SET;
		PLL->PLL_CTRL0 |= PLL_REG_RS_SET(PLL_RS_3K_XTAL_26M);
	}

	PLL_Cmd(1);

	Div = PllClk / XtalClk;

	Temp = PllClk - Div * XtalClk;
	FoN = Temp / (XtalClk >> 3);

	Temp = Temp - FoN * (XtalClk >> 3);
	FoF = rtl_pll_fraction(Temp, XtalClk >> 3);

	PLL->PLL_CTRL0 &= ~PLL_BIT_REG_CK_EN;

	Temp = PLL->PLL_CTRL1;
	Temp &= ~PLL_MASK_DIVN_SDM;
	Temp |= PLL_DIVN_SDM(Div - 2);
	PLL->PLL_CTRL1 = Temp;

	Temp = PLL->PLL_CTRL3;
	Temp &= ~(PLL_MASK_F0F_SDM | PLL_MASK_F0N_SDM);
	Temp |= PLL_F0F_SDM(FoF) | PLL_F0N_SDM(FoN);
	PLL->PLL_CTRL3 = Temp;

	DelayUs(1);
	PLL->PLL_CTRL1 |= PLL_BIT_TRIG_FREQ;
	PLL->PLL_CTRL1 &= ~PLL_BIT_TRIG_FREQ;

	DelayUs(60);

	PLL->PLL_CTRL0 |= PLL_BIT_REG_CK_EN;
}

void BOOT_SOC_ClkSet(void)
{
	uint32_t Temp;
	uint32_t PeriDiV, SramDiv, QspiDiv;

	SocClk_Info_TypeDef pSocClk_Info_temp =
	{
		620000000u,
		0,
		CLKDIV(2),
		CLKDIV(6),
		CLKDIV(2)
	};
	SocClk_Info_TypeDef* pSocClk_Info = &pSocClk_Info_temp;
	uint32_t PllClk = pSocClk_Info->PLL_CLK;

	SramDiv = (PllClk / pSocClk_Info->KM4_CKD > SRAM_CLK_LIMIT) ? CLKDIV(2) : CLKDIV(1);
	PeriDiV = CLKDIV_ROUND_UP(PllClk, PERI_CLK_LIMIT);
	QspiDiv = CLKDIV_ROUND_UP(PllClk, QSPI_CLK_LIMIT);
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0);
	Temp = Temp & ~LSYS_MASK_CKSL_LP;
	Temp = Temp & ~LSYS_BIT_CKSL_HP;
	Temp = Temp & ~LSYS_BIT_CKSL_HPERI;
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0, Temp);
	Temp = CPU_ClkGet();
	DelayClkUpdate(Temp);
	PLL_ClkSet(PllClk);
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP0);
	Temp &= ~(LSYS_MASK_CKD_HP | LSYS_MASK_CKD_SRAM);
	Temp &= ~LSYS_MASK_CKD_LP;
	Temp &= ~LSYS_MASK_CKD_HPERI;
	Temp &= ~LSYS_MASK_CKD_QSPI;
	Temp |= LSYS_CKD_HP(pSocClk_Info->KM4_CKD - 1);
	Temp |= LSYS_CKD_LP(pSocClk_Info->KM0_CKD - 1);
	Temp |= LSYS_CKD_SRAM(SramDiv - 1);
	Temp |= LSYS_CKD_HPERI(PeriDiV - 1);
	Temp |= LSYS_CKD_QSPI(QspiDiv - 1);
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP0, Temp);
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0);
	Temp |= LSYS_BIT_CKSL_HP;
	Temp |= LSYS_BIT_CKSL_HPERI;
	Temp |= LSYS_CKSL_LP(CLK_KM0_PLL);
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0, Temp);
	Temp = CPU_ClkGet();
	DelayClkUpdate(Temp);
	PllClk = PLL_ClkGet();
	uint8_t flash_speed = Flash_Speed - 1;
	uint8_t spic_ckd = CLKDIV_ROUND_UP(PllClk, SPIC_CLK_LIMIT) - 1;
	flash_speed = MAX(flash_speed, spic_ckd);
	uint32_t Km4Clk = PllClk / pSocClk_Info->KM4_CKD;
	uint32_t Km0Clk = PllClk / pSocClk_Info->KM0_CKD;
	DiagPrintf("PLL CLK: %d MHz\n", PllClk / 1000 / 1000);
	DiagPrintf("KM4 CPU CLK: %d MHz\n", Km4Clk / 1000 / 1000);
	DiagPrintf("KM0 CPU CLK: %d MHz\n", Km0Clk / 1000 / 1000);
	DiagPrintf("FLASH CLK: %d MHz\n", PllClk / (2 * (flash_speed + 1)) / 1000 / 1000);
}

extern int main(void);

// The compiler may spill locals before a C statement that changes MSP.
// Set the stack before entering any ordinary C code.
__attribute__((used, naked, noreturn))
void flasher_stub(void)
{
	__asm volatile ("cpsid i\n"
	                "ldr r0, =__StackTop\n"
	                "msr msp, r0\n"
	                "b stub_start\n"
	                ".ltorg");
}

__attribute__((used, noinline, noreturn))
static void stub_start(void)
{
	WATCHDOG_REFRESH();
#if !defined(NO_MINIZ_COMPRESSION) && !defined(NO_MINIZ_DECOMPRESSION)
	BOOT_SOC_ClkSet();
#endif
	memset((void*)__image1_bss_start__, 0, (__image1_bss_end__ - __image1_bss_start__));

	RCC_PeriphClockCmd(APBPeriph_SHA, APBPeriph_SHA_CLOCK, 1);
	RCC_PeriphClockCmd(APBPeriph_LX, APBPeriph_LX_CLOCK, 1);

	CRYPTO_SHA_Init(NULL);

	main();
	for(;;) {}
}

__attribute__((section(".image1.entry.data"), used))
RAM_FUNCTION_START_TABLE RamStartTable = {
	.RamStartFun = flasher_stub,
	.RamWakeupFun = flasher_stub,
	.RamPatchFun0 = flasher_stub,
	.RamPatchFun1 = flasher_stub,
	.RamPatchFun2 = flasher_stub,
	.FlashStartFun = flasher_stub,
};
