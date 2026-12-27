#include "../hal_generic.h"

void uart_putc(uint8_t b)
{
	while(!(LN8825_UART_REG(LN8825_UART_LSR) & LN8825_UART_LSR_TX_EMPTY));
	LN8825_UART_REG(LN8825_UART_RBR_THR_DLL) = b;
}

int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	while(loops--)
	{
		if(LN8825_UART_REG(LN8825_UART_LSR) & LN8825_UART_LSR_DATA_READY)
		{
			*out = (uint8_t)LN8825_UART_REG(LN8825_UART_RBR_THR_DLL);
			return 1;
		}
	}
	return 0;
}

int uart_try_set_baud(uint32_t baud)
{
	if(baud < 2U || baud > APBUS0_CLOCK / 16U) return 0;
	// Round the complete 16.4 divisor so a fractional carry reaches DLL.
	uint32_t divisor = (APBUS0_CLOCK + baud / 2U) / baud;
	if(divisor > 0xfffffU) return 0;
	uint32_t timeout = 1000000U;
	while(LN8825_UART_REG(LN8825_UART_STATUS) & LN8825_UART_STATUS_BUSY)
		if(!--timeout) return 0;

	LN8825_UART_REG(LN8825_UART_LCR) |= LN8825_UART_LCR_DLAB;
	if(!(LN8825_UART_REG(LN8825_UART_LCR) & LN8825_UART_LCR_DLAB)) return 0;
	LN8825_UART_REG(LN8825_UART_RBR_THR_DLL) = (divisor >> 4) & 0xff;
	LN8825_UART_REG(LN8825_UART_DLH) = (divisor >> 12) & 0xff;
	LN8825_UART_REG(LN8825_UART_DLF) = divisor & 0xf;
	LN8825_UART_REG(LN8825_UART_LCR) &= ~LN8825_UART_LCR_DLAB;
	return !(LN8825_UART_REG(LN8825_UART_LCR) & LN8825_UART_LCR_DLAB);
}

void uart_set_baud(uint32_t baud)
{
	(void)uart_try_set_baud(baud);
}

void uart_init(void)
{
	/* Preserve SDK call order: RX selector 5 on pad 18, then TX selector 4 on pad 19. */
	uint32_t mux = LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_MUX);
	LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_MUX) = (mux & ~(0x3fu << 16)) | (5u << 16);
	LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_SEL) |= (1u << 18);
	mux = LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_MUX);
	LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_MUX) = (mux & ~(0x3fu << 24)) | (4u << 24);
	LN8825_CMP_REG(LN8825_SYSCON_FUNC_IO_SEL) |= (1u << 19);
	LN8825_CMP_REG(LN8825_SYSCON_PERIPH_RESET) = 0xffffffffu & ~(1u << 9);
	__asm volatile("nop\nnop");
	LN8825_CMP_REG(LN8825_SYSCON_PERIPH_RESET) = 0xffffffffu;
	LN8825_UART_REG(LN8825_UART_IER_FCR) |= LN8825_UART_IER_ENABLE;
	uart_set_baud(115200);
	LN8825_UART_REG(LN8825_UART_LCR) = (LN8825_UART_REG(LN8825_UART_LCR) & ~0x0fu) | LN8825_UART_LCR_WORD8;
	LN8825_UART_REG(LN8825_UART_IER_FCR) &= ~(LN8825_UART_IER_ENABLE | (1u << 5));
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
		LN8825_EFUSE_REG(LN8825_EFUSE_READ_CTRL) = LN8825_EFUSE_READ_ENABLE;
		uint32_t timeout = 1000000U;
		while(LN8825_EFUSE_REG(LN8825_EFUSE_STATUS) & LN8825_EFUSE_BUSY)
			if(!--timeout) return -1;
		buf[i] = LN8825_EFUSE_REG(LN8825_EFUSE_SHADOW + i * 4);
	}
	for(uint8_t i = 8; i < 16; ++i)
	{
		LN8825_EFUSE_REG(LN8825_EFUSE_READ_CTRL) = LN8825_EFUSE_READ_ENABLE;
		uint32_t timeout = 1000000U;
		while(LN8825_EFUSE_REG(LN8825_EFUSE_STATUS) & LN8825_EFUSE_BUSY)
			if(!--timeout) return -1;
		buf[i] = LN8825_EFUSE_REG(LN8825_EFUSE_CORRECT + (i - 8) * 4);
	}
	return 64;
}

uint8_t get_chip_data(void)
{
	WRITE_REG32(cmd_buf, 0x8ABF79A8); // LN8825
	return 4;
}

extern int main(void);

void Reset_Handler(void)
{
	__asm volatile("cpsid i");
#ifdef __ARM_FP
	OR_REG32(0xE000ED88, 0xF << 20);
#endif
	extern uint8_t __bss_start__[];
	extern uint8_t __bss_end__[];
	LN8825_AWO_REG(LN8825_SYSCON_SYSCLK_SEL) = (LN8825_AWO_REG(LN8825_SYSCON_SYSCLK_SEL) & ~1u) | 1u;
	LN8825_AWO_REG(LN8825_SYSCON_HCLK_DIV) = (LN8825_AWO_REG(LN8825_SYSCON_HCLK_DIV) & ~0x0fu) | ((SOURCE_CLOCK / AHBUS_CLOCK) - 1u);
	LN8825_AWO_REG(LN8825_SYSCON_UPDATE) = 1u;
	LN8825_CMP_REG(LN8825_SYSCON_PCLK0_DIV) = (LN8825_CMP_REG(LN8825_SYSCON_PCLK0_DIV) & ~0x0fu) | ((AHBUS_CLOCK / APBUS0_CLOCK) - 1u);
	LN8825_CMP_REG(LN8825_SYSCON_UPDATE) = 1u;
	LN8825_AWO_REG(LN8825_SYSCON_PCLK1_DIV) = (LN8825_AWO_REG(LN8825_SYSCON_PCLK1_DIV) & ~0xf0u) | (((AHBUS_CLOCK / APBUS1_CLOCK) - 1u) << 4);
	LN8825_AWO_REG(LN8825_SYSCON_UPDATE) = 2u;
	LN8825_AWO_REG(LN8825_SYSCON_32K_CAL) &= ~(1u << 15);
	LN8825_AWO_REG(LN8825_SYSCON_CPU_RESET_MASK) &= ~(1u << 2);
	memset((void*)__bss_start__, 0, (__bss_end__ - __bss_start__));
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
	.boot_hearder_crc = 0xCB7722EB,
};
