#include "../hal_generic.h"

extern int main(void);

static uint32_t apb0_clock_hz;

void uart_putc(uint8_t b)
{
	while((UART_REG(LN882H_UART_ISR) & LN882H_UART_ISR_TXE) == 0) {}
	UART_REG(LN882H_UART_TDR) = b;
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(UART_REG(LN882H_UART_ISR) & LN882H_UART_ISR_RXNE)
		{
			*out = (uint8_t)UART_REG(LN882H_UART_RDR);
			return 1;
		}
	}
	return 0;
}

int uart_try_set_baud(uint32_t baud)
{
	// LN882H OVER8 uses a 19-bit BRR. Keep the SDK's divisor calculation.
	if(baud < 16U || baud > apb0_clock_hz / 8U) return 0;
	uint32_t div = apb0_clock_hz / (baud >> 4);
	if(div > 0x7FFFFU) return 0;
	UART_REG(LN882H_UART_BRR) = div;
	return 1;
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

void uart_init(void)
{
	gpioa_select_uart(1 << 3, LN882H_UART0_RX_FUNC);
	gpioa_select_uart(1 << 2, LN882H_UART0_TX_FUNC);
	gpioa_enable_uart_pin(1 << 2);
	gpioa_enable_uart_pin(1 << 3);

	CMP_REG(LN882H_CMP_SW_CLKG) |= 1 << 10; /* UART0 peripheral clock gate. */
	delay_loops(20);

	/* 8 data bits, no parity, one stop bit, OVER8 sampling. */
	UART_REG(LN882H_UART_CR1) = 0;
	UART_REG(LN882H_UART_CR1) |= 1 << 15;
	register_field_write(LN882H_UART0_BASE + LN882H_UART_CR2, 3 << 12, 0);
	uart_set_baud(115200);
	UART_REG(LN882H_UART_CR1) |= 1 << 2;
	UART_REG(LN882H_UART_CR1) |= 1 << 3;
	UART_REG(LN882H_UART_CR1) |= 1;
	delay_loops(1000);
	uart_putc(0x06);
}

int crc32_memory(uint32_t addr, uint32_t len, uint32_t* result)
{
	if(!range_is_within(addr, len, FLASH_BASE, flash_size)) return 0;
	*result = ln_crc32_signle_cal((uint8_t*)(uintptr_t)addr, len);
	return 1;
}

uint16_t crc16_xmodem(const uint8_t* data, uint32_t len)
{
	return crc16_ccitt((const char*)data, (int)len);
}

int read_efuse(void)
{
	uint32_t* buf = (uint32_t*)cmd_buf;
	for(uint8_t i = 0; i < 8; ++i)
	{
		EFUSE_REG(LN882H_EFUSE_RD_TRIG) = 1;
		uint32_t timeout = 1000000U;
		while(EFUSE_REG(LN882H_EFUSE_STATUS) & 1)
			if(!--timeout) return -1;
		buf[i] = EFUSE_REG(LN882H_EFUSE_SHADOW + i * 4);
	}
	for(uint8_t i = 8; i < 16; ++i)
	{
		EFUSE_REG(LN882H_EFUSE_RD_TRIG) = 1;
		uint32_t timeout = 1000000U;
		while(EFUSE_REG(LN882H_EFUSE_STATUS) & 1)
			if(!--timeout) return -1;
		buf[i] = EFUSE_REG(LN882H_EFUSE_CORRECT + (i - 8) * 4);
	}
	return 64;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0xA40B7429); /* LN882H */
	return 4;
}

void Reset_Handler(void)
{
	__asm volatile ("cpsid i");
#ifdef __ARM_FP
	OR_REG32(0xE000ED88, 0xF << 20);
#endif
	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];

	/* Keep the board's established analog and supply settings. */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_PMU_REG, 3 << 8, 1 << 8); /* R_VTRIM = 1 */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_PMU_REG, 7 << 16, 3 << 16); /* XTAL LDO */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_PMU_REG, 0x7f << 24, 0); /* XTAL cap */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_PMU_REG, 3 << 20, 0); /* XTAL IBSEL */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_VSET, 7 << 9, 7 << 9);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_VSET, 7 << 3, 7 << 3);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_VSET, 7 << 12, 7 << 12);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_SLEEP_CFG_HI, 1 << 15, 0);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_PMU_REG, 3 << 11, 1 << 11); /* BOD threshold */

	/* Preserve the original PLL x4, HCLK /1, APB0 /4 clock configuration. */
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_CLK_SEL, 1, 1);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_SYSPLL_CTRL, 0x1f, 8);
	register_field_write(LN882H_SYSC_CMP_BASE + LN882H_CMP_DIV_PARA, 0x0f, 3);
	register_field_write(LN882H_SYSC_AWO_BASE + LN882H_AWO_DIV_PARA, 0x0f, 0);
	register_field_write(LN882H_SYSC_CMP_BASE + LN882H_CMP_DIV_PARA, 1 << 4, 0);
	AWO_REG(LN882H_AWO_DIV_UPDATE) |= 1;
	CMP_REG(LN882H_CMP_DIV_UPDATE) |= 1;
	CMP_REG(LN882H_CMP_DIV_UPDATE) |= 1 << 5;
	memset((void*)__bss_start__, 0, (size_t)(__bss_end__ - __bss_start__));
	apb0_clock_hz = 40000000;
	main();
}

const void* __Vectors[] __attribute__((section(".vectors"))) =
{
	(void*)(&__StackTop),
	Reset_Handler
};

#pragma pack(4)
typedef struct
{
	uint8_t* bootram_target_addr; // bootram load addr
	uint16_t  bootram_bin_length;  // Tools build
	uint16_t  bootram_crc_offset;  // >= (sizeof(boot_header_t) + sizeof(boot_header_ext_t))
	uint32_t  bootram_crc_value;   // Tools build (Depends on the bootram_crc_offset.)
	uint32_t* bootram_vector_addr; // bootram vector addr (At least 256 Byte aligned.)
	uint32_t  crp_flag;            // Tools build
	uint32_t  boot_hearder_crc;    // Tools build
} boot_header_t;
#pragma pack()

__attribute__((section(".boot_header"), used)) const boot_header_t boot_header =
{
	.bootram_target_addr = (uint8_t*)BOOTRAM_BASE,
	.bootram_bin_length = 0,
	.bootram_crc_offset = 0,
	.bootram_crc_value = 0x0,
	.bootram_vector_addr = (uint32_t*)&__Vectors,
	.crp_flag = 0x0,
	.boot_hearder_crc = 0,
};
