#ifndef XR806_HAL_H
#define XR806_HAL_H

#include <stdint.h>
#include <stdbool.h>

#include "../xr_spi.h"
#define PLATFORM_SUPPORTS_SHA256
#define __I        volatile const
#define __O        volatile
#define __IO       volatile

typedef struct
{
	union
	{
		__I  uint32_t RX_BUF;           /* offset: 0x00, UART receive buffer register, 8-bit valid, RO */
		__O  uint32_t TX_HOLD;          /* offset: 0x00, UART transmit holding register, 8-bit valid, WO */
		__IO uint32_t DIV_LOW;          /* offset: 0x00, UART divisor latch low register, 8-bit valid, R/W */
	} RBR_THR_DLL;                      /* offset: 0x00, UART receive buffer/transmit holding/divisor latch low register */
	union
	{
		__IO uint32_t DIV_HIGH;         /* offset: 0x04, UART divisor latch high register, 8-bit valid, R/W */
		__IO uint32_t IRQ_EN;           /* offset: 0x04, UART interrupt enable register, R/W */
	} DLH_IER;                          /* offset: 0x04, UART divisor latch high/IRQ enable register */
	union
	{
		__I  uint32_t IRQ_ID;           /* offset: 0x08, UART interrupt identity register, RO */
		__O  uint32_t FIFO_CTRL;        /* offset: 0x08, UART FIFO control register, WO */
	} IIR_FCR;                          /* offset: 0x08, UART interrupt identity/FIFO control register */
	__IO uint32_t LINE_CTRL;            /* offset: 0x0C, UART line control register */
	__IO uint32_t MODEM_CTRL;           /* offset: 0x10, UART modem control register */
	__I  uint32_t LINE_STATUS;          /* offset: 0x14, UART line status register */
	__I  uint32_t MODEM_STATUS;         /* offset: 0x18, UART modem stauts register */
	__IO uint32_t SCRATCH;              /* offset: 0x1C, UART scratch register */
	uint32_t RESERVED1[23];
	__I  uint32_t STATUS;               /* offset: 0x7C, UART status register */
	__I  uint32_t TX_FIFO_LEVEL;        /* offset: 0x80, UART transmit FIFO level register */
	__I  uint32_t RX_FIFO_LEVEL;        /* offset: 0x84, UART receive FIFO level register */
	uint32_t RESERVED2[7];
	__IO uint32_t HALT;                 /* offset: 0xA4, UART halt register */
	uint32_t RESERVED3[9];
	__IO uint32_t TX_DELAY;             /* offset: 0xCC, UART TX delay register */
	uint32_t RESERVED4[1];
	__IO uint32_t BAUD_DECT_CTRL;       /* offset: 0xD4, UART baudrate detection control register */
	__IO uint32_t BAUD_DECT_VAL_LOW;    /* offset: 0xD8, UART baudrate detection counter low register */
	__IO uint32_t BAUD_DECT_VAL_HIGH;   /* offset: 0xDC, UART baudrate detection counter high register */
} UART_T;

#define UART0  ((UART_T *)0x40040C00)

#define XR_UART_DLAB        (1 << 7)
#define XR_UART_HALT_TX_EN  (1 << 0)
#define XR_UART_CHANGE_BUSY (1 << 1)
#define XR_UART_CHANGE_UPD  (1 << 2)

#define XR_PRCM_SYS_PLL_CTRL   0x40040020
#define XR_PRCM_SYS_HOSC_CTRL  0x4004000C
#define XR_PRCM_DEV_CLK_CTRL   0x40040034
#define XR_CCM_APBS_CLKCFG     0x4004045C
#define XR_SYS_PLL_CLOCK       960000000
#define XR_APBS_SRC_DEVCLK     (1 << 24)

#define XR_EFUSE_BASE        0x40043C00

#define SHA256_BLOCK_SIZE 64

struct sha256_state
{
	uint64_t length;
	uint32_t state[8], curlen;
	uint8_t buf[SHA256_BLOCK_SIZE];
};

void sha256_init(struct sha256_state* md);
int sha256_process(struct sha256_state* md, const unsigned char* in, unsigned long inlen);
int sha256_done(struct sha256_state* md, unsigned char* out);

#endif
