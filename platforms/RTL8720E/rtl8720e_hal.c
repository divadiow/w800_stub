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
	RCC_PeriphClockSource_SPIC(2);
	FLASH_DeepPowerDown(0);
	if(SYSCFG_OTP_SPICAddr4ByteEn())
	{
		flash_init_para.FLASH_addr_phase_len = ADDR_4_BYTE;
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

static void OTP_PowerCmd(bool Enable)
{
	uint32_t Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_AON_PWC);

	if(Enable)
	{
		Temp |= AON_BIT_PWC_AON_OTP;
		HAL_WRITE32(SYSTEM_CTRL_BASE, REG_AON_PWC, Temp);
	}
	else
	{
		Temp &= ~(AON_BIT_PWC_AON_OTP);
		HAL_WRITE32(SYSTEM_CTRL_BASE, REG_AON_PWC, Temp);
	}
}

static bool OTP_GetPowerState(void)
{
	uint32_t Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_AON_PWC);

	if(Temp & AON_BIT_PWC_AON_OTP)
	{
		return 1;
	}
	else
	{
		return 0;
	}
}

static void OTP_AccessCmd(bool Enable)
{
	OTPC_TypeDef* OTPC = OTPC_DEV;

	if(Enable)
	{
		OTPC->OTPC_OTP_CTRL |= OTPC_EF_PG_PWD(OTP_ACCESS_PWD);
	}
	else
	{
		OTPC->OTPC_OTP_CTRL &= ~OTPC_MASK_EF_PG_PWD;
	}
}

static void OTPPowerSwitch(bool BWrite, bool PwrState)
{
	if(PwrState == 1)
	{
		if(OTP_GetPowerState() == 0)
		{
			OTP_PowerCmd(1);
		}
	}

	OTP_AccessCmd(BWrite);
}

int OTP_Read8(uint32_t Addr, uint8_t* Data)
{
	uint32_t TmpIdx = 0;
	int bResult = -1;
	volatile uint32_t* AccessReg = NULL;
	OTPC_TypeDef* OTPC = OTPC_DEV;

	if(Addr >= OTP_REAL_CONTENT_LEN)
	{
		*Data = 0xff;
		return bResult;
	}

	AccessReg = &(OTPC->OTPC_OTP_AS);

	OTPPowerSwitch(0, 1);

	*AccessReg = OTPC_EF_ADDR_NS(Addr);

	while((!(OTPC_BIT_EF_RD_WR_NS & (*AccessReg))) && (TmpIdx < OTP_POLL_TIMES))
	{
		DelayUs(5);
		TmpIdx++;
	}

	if(TmpIdx < OTP_POLL_TIMES)
	{
		*Data = (uint8_t)((*AccessReg) & OTPC_MASK_EF_DATA_NS);
		bResult = 0;
	}
	else
	{
		*Data = 0xff;
		bResult = -1;
	}

	OTPPowerSwitch(0, 0);

	return bResult;
}

static int OTP_Read32(uint32_t Addr, uint32_t* Data)
{
	uint8_t Temp;
	uint8_t i;

	*Data = 0;

	for(i = 0; i < 4; i++)
	{
		if(OTP_Read8(Addr++, &Temp) == -1)
		{
			goto exit;
		}

		*Data |= (((uint32_t)Temp) << (8 * i));
	}

	return 0;
exit:
	return -1;
}

int OTP_LogicalMap_Read(uint8_t* pbuf, uint32_t addr, uint32_t len)
{
	uint32_t OTP_Addr = 0;
	uint32_t offset;
	uint32_t OTPData;
	uint8_t data, plen, type;

	if((addr + len) > OTP_LMAP_LEN)
	{
		return -1;
	}

	memset(pbuf, 0xFF, len);

	while(OTP_Addr < LOGICAL_MAP_SECTION_LEN)
	{
		if(OTP_Read32(OTP_Addr, &OTPData)) return -1;

		if(OTPData == 0xFFFFFFFF)
		{
			break;
		}

		OTP_Addr += 4;

		switch(OTP_GET_LTYP(OTPData))
		{
			case OTP_LTYP0:
				break;

			case OTP_LTYP1:
				if(OTP_GET_LTYP1_BASE(OTPData) == OTP_LBASE_EFUSE)
				{
					offset = OTP_GET_LTYP1_OFFSET(OTPData);
					data = OTP_GET_LTYP1_DATA(OTPData);

					if((offset >= addr) && (offset < addr + len))
					{
						pbuf[offset - addr] = data;
					}
				}

				break;

			case OTP_LTYP2:
				plen = OTP_GET_LTYP2_LEN(OTPData);
				offset = OTP_GET_LTYP2_OFFSET(OTPData);
				type = OTP_GET_LTYP2_BASE(OTPData);

				if(type == OTP_LBASE_EFUSE)
				{
					while(plen-- > 0)
					{
						if(OTP_Read8(OTP_Addr++, &data)) return -1;

						if((offset >= addr) && (offset < addr + len))
						{
							pbuf[offset - addr] = data;
						}
						offset++;
					}
				}
				else
				{
					OTP_Addr += plen;
				}

				break;

			default:
				break;

		}
	}

	return 0;
}

int read_efuse(void)
{
	if(OTP_LogicalMap_Read(cmd_buf, 0, 0x400)) return -1;
	return 0x400;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0xDF93AD2C); // RTL8720E
	return 4;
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

			if(!(dst[0] == 0x0F && dst[1] == 0xFF && dst[2] == 0xFF && dst[3] == 0xFF))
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

void CPU_ClkSet_NonOS(uint32_t Source)
{
	uint32_t Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0);

	/* 1. Select CPU clock source */
	if(Source != LSYS_GET_CKSL_PLFM(Temp))
	{
		Temp &= ~(LSYS_MASK_CKSL_PLFM);
		Temp |= LSYS_CKSL_PLFM(Source);
		HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKSL_GRP0, Temp);

		DSB();
		delay_loops(1);
	}

	/* 2. update for DelayUs */
	RBSS_UDELAY_CLK = CPU_ClkGet() / MHZ_TICK_CNT;
}

void PLL_ClkSet(uint8_t pll_type, uint32_t PllClk)
{
	PLL_TypeDef* PLL = (PLL_TypeDef*)PLL_BASE;
	uint32_t Div, FoF, FoN, Temp;
	uint32_t XtalClk = XTAL_ClkGet();

	//PllClk = Div * XtalClk + (FoN + FoF >> 13) / 8 * XtalClk;
	Div = PllClk / XtalClk;

	Temp = PllClk - Div * XtalClk; //FoN represents [0, XtalClk)
	FoN = Temp / (XtalClk >> 3);

	Temp = Temp - FoN * (XtalClk >> 3); //FoF represents [0, XtalClk/8)
	FoF = rtl_pll_fraction(Temp, XtalClk >> 3);

	if(pll_type == CLK_CPU_MPLL)
	{
		Temp = PLL->PLL_CPUPLL_CTRL1;
		Temp &= ~PLL_MASK_CPUPLL_DIVN_SDM;
		Temp |= PLL_CPUPLL_DIVN_SDM(Div - 2);
		PLL->PLL_CPUPLL_CTRL1 = Temp;

		Temp = PLL->PLL_CPUPLL_CTRL3;
		Temp &= ~(PLL_MASK_CPUPLL_F0F_SDM | PLL_MASK_CPUPLL_F0N_SDM);
		Temp |= PLL_CPUPLL_F0F_SDM(FoF) | PLL_CPUPLL_F0N_SDM(FoN);
		PLL->PLL_CPUPLL_CTRL3 = Temp;

		DelayUs(1);
		PLL->PLL_CPUPLL_CTRL1 |= PLL_BIT_CPUPLL_TRIG_FREQ;
		PLL->PLL_CPUPLL_CTRL1 &= ~PLL_BIT_CPUPLL_TRIG_FREQ;
		DelayUs(30);
	}
	else if(pll_type == CLK_CPU_DPLL)
	{
		Temp = PLL->PLL_PERIPLL_CTRL1;
		Temp &= ~PLL_MASK_PERIPLL_DIVN_SDM;
		Temp |= PLL_PERIPLL_DIVN_SDM(Div - 2);
		PLL->PLL_PERIPLL_CTRL1 = Temp;

		Temp = PLL->PLL_PERIPLL_CTRL3;
		Temp &= ~(PLL_MASK_PERIPLL_F0F_SDM | PLL_MASK_PERIPLL_F0N_SDM);
		Temp |= PLL_PERIPLL_F0F_SDM(FoF) | PLL_PERIPLL_F0N_SDM(FoN);
		PLL->PLL_PERIPLL_CTRL3 = Temp;

		DelayUs(1);
		PLL->PLL_PERIPLL_CTRL1 |= PLL_BIT_PERIPLL_TRIG_FREQ;
		PLL->PLL_PERIPLL_CTRL1 &= ~PLL_BIT_PERIPLL_TRIG_FREQ;
		DelayUs(30);
	}
	else
	{
		/* error param return */
		return;
	}
}

void BOOT_SOC_ClkSet(void)
{
	uint32_t Temp;
	uint32_t PllMClk, PllDClk, PllClk;
	uint32_t HbusDiV, EcdsaDiv, CpuDiv, SramDiv;
	SocClk_Info_TypeDef* pSocClk_Info;
	//RRAM_TypeDef* rram = RRAM_DEV;

	//uint32_t Boot_Clk_Config_Level = 0;
	//pSocClk_Info = &SocClk_Info[Boot_Clk_Config_Level];

	SocClk_Info_TypeDef pSocClk_Info_temp =
	{
		620000000u,
		500000000u,
		0,
		CLKDIV(2) | ISPLLM,
		CLKDIV(2) | ISPLLM
	};
	pSocClk_Info = &pSocClk_Info_temp;

	PllMClk = pSocClk_Info->PLLM_CLK;
	PllDClk = pSocClk_Info->PLLD_CLK;
	CpuDiv = pSocClk_Info->CPU_CKD & ~ISPLLD;

	if(pSocClk_Info->CPU_CKD & ISPLLD)
	{
		PllClk = PllDClk;
	}
	else
	{
		PllClk = PllMClk;
	}

	/* Note: for sram, max 240MHz under 1.0v, max 200MHz under 0.9v, and km4:Sram shall be 1:1 or 2:1 */
	if(pSocClk_Info->Vol_Type == 0)
	{
		HbusDiV = CLKDIV_ROUND_UP(PllClk, HBUS_0P9V_CLK_LIMIT);
		if(PllClk / CpuDiv > SRAM_0P9V_CLK_LIMIT)
		{
			SramDiv = CpuDiv * 2;
		}
		else
		{
			SramDiv = CpuDiv;
		}
	}
	else
	{
		HbusDiV = CLKDIV_ROUND_UP(PllClk, HBUS_1P0V_CLK_LIMIT);
		if(PllClk / CpuDiv > SRAM_1P0V_CLK_LIMIT)
		{
			SramDiv = CpuDiv * 2;
		}
		else
		{
			SramDiv = CpuDiv;
		}
	}

	EcdsaDiv = CLKDIV_ROUND_UP(PllMClk, ECDSA_CLK_LIMIT);/*target clk ECDSA_CLK_LIMIT*/

	//0. configure core power according user setting
	//SWR_CORE_Vol_Set(pSocClk_Info->Vol_Type);

	//1. select clk_lbus
	CPU_ClkSet_NonOS(0);

	//2. gated selected PLL clock output (1-dsp_pll; 0-cpu_pll)
	PLL_TypeDef* PLL = (PLL_TypeDef*)PLL_BASE;
	PLL->PLL_CPUPLL_CTRL0 &= ~PLL_BIT_CPUPLL_CK_EN;
	PLL->PLL_PERIPLL_CTRL0 &= ~PLL_BIT_PERIPLL_CK_EN;

	//3. modify PLL clock
	PLL_ClkSet(CLK_CPU_MPLL, PllMClk);
	PLL_ClkSet(CLK_CPU_DPLL, PllDClk);
	//rram->PLLD_Clk_Info = PllDClk;

	//4. Disable km4/kr4/sram divn
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKE_GRP1);
	Temp &= ~APBPeriph_PLL_CLOCK;
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKE_GRP1, Temp);

	//5. enable DSP/CPU PLL clock output (1-dsp_pll; 0-cpu_pll)
	PLL->PLL_CPUPLL_CTRL0 |= PLL_BIT_CPUPLL_CK_EN;
	PLL->PLL_PERIPLL_CTRL0 |= PLL_BIT_PERIPLL_CK_EN;

	//6. change ckd of km4/kr4/sram according to voltage
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP0);
	Temp &= ~(LSYS_MASK_CKD_KM4 | LSYS_MASK_CKD_KR4 | LSYS_MASK_CKD_SRAM);
	Temp &= ~(LSYS_MASK_CKD_HBUS | LSYS_MASK_CKD_GDMA_AXI);
	Temp &= ~LSYS_MASK_CKD_PSRAM;

	Temp |= LSYS_CKD_KM4(CpuDiv - 1) | LSYS_CKD_KR4(CpuDiv - 1) | LSYS_CKD_SRAM(SramDiv - 1);
	Temp |= LSYS_CKD_HBUS(HbusDiV - 1) | LSYS_CKD_GDMA_AXI(HbusDiV - 1);
	Temp |= LSYS_CKD_PSRAM(pSocClk_Info->PSRAMC_CKD - 1);
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP0, Temp);

	if(pSocClk_Info->PSRAMC_CKD & ISPLLD)
	{
		RCC_PeriphClockSource_PSRAM(BIT_LSYS_CKSL_PSRAM_DSPPLL);
	}
	else
	{
		RCC_PeriphClockSource_PSRAM(BIT_LSYS_CKSL_PSRAM_CPUPLL);
	}

	/* change ckd of ecdsa */
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP1);
	Temp = (Temp & ~LSYS_MASK_CKD_ECDSA) | LSYS_CKD_ECDSA(EcdsaDiv - 1);
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKD_GRP1, Temp);

	//7. enable km4/kr4/sram divn
	Temp = HAL_READ32(SYSTEM_CTRL_BASE, REG_LSYS_CKE_GRP1);
	Temp |= APBPeriph_PLL_CLOCK;
	HAL_WRITE32(SYSTEM_CTRL_BASE, REG_LSYS_CKE_GRP1, Temp);

	//8. select divn_clk
	if(pSocClk_Info->CPU_CKD & ISPLLD)
	{
		CPU_ClkSet_NonOS(CLK_CPU_DPLL);
	}
	else
	{
		CPU_ClkSet_NonOS(CLK_CPU_MPLL);
	}

	PllMClk = PLL_ClkGet(CLK_CPU_MPLL);
	PllDClk = PLL_ClkGet(CLK_CPU_DPLL);
	uint8_t flash_speed = FLASH_CLK_DIV10 - 8;
	uint8_t spic_ckd = CLKDIV_ROUND_UP(PllMClk, SPIC_CLK_LIMIT) - 1;
	flash_speed = MAX(flash_speed, spic_ckd);
	DiagPrintf("PLLM CLK: %d MHz\n", PllMClk / 1000 / 1000);
	DiagPrintf("PLLD CLK: %d MHz\n", PllDClk / 1000 / 1000);
	DiagPrintf("KM4 CPU CLK: %d MHz\n", pSocClk_Info->CPU_CKD & ISPLLD ? PllDClk / CpuDiv / 1000 / 1000 : PllMClk / CpuDiv / 1000 / 1000);
	DiagPrintf("FLASH CLK: %d MHz\n", PllMClk / (2 * (flash_speed + 1)) / 1000 / 1000);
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
