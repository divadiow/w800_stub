#ifndef XR_SPI_H
#define XR_SPI_H

#include <stdint.h>
#include <stdbool.h>
#define PLATFORM_NO_XIP
#define PLATFORM_SUPPORTS_OTP
#define PLATFORM_SUPPORTS_SHA256
#define PLATFORM_JEDEC_BLOCK_ERASE

// XR flash stubs execute from SRAM. SPI0, not FLASHC, owns CS0.
void xr_spi_setup(void);
bool xr_mode_complete(void);
#ifndef XR_SPI0_BASE
#define XR_SPI0_BASE 0x40005000U
#endif
#define XR_SPI_CTRL         0x04
#define XR_SPI_TCTRL        0x08
#define XR_SPI_STA          0x14
#define XR_SPI_FCTL         0x18
#define XR_SPI_FST          0x1C
#define XR_SPI_BC           0x30
#define XR_SPI_TC           0x34
#define XR_SPI_BCC          0x38
#define XR_SPI_TXD          0x200
#define XR_SPI_RXD          0x300

#define XR_TCTRL_XCH         (1U << 31)
#define XR_TCTRL_DHB         (1U << 8)
#define XR_TCTRL_SS_LEVEL    (1U << 7)
#define XR_TCTRL_SS_OWNER    (1U << 6)
#define XR_TCTRL_SS_SEL_MASK (3U << 4)
#define XR_FCTL_TF_RST       (1U << 31)
#define XR_FCTL_RF_RST       (1U << 15)
#define XR_FIFO_SIZE         64U
#define XR_STA_TC            (1U << 12)
#define XR_STA_ERRORS        (15U << 8)
#define XR_FCTL_RX_DMA       (1U << 8)
#define XR_FCTL_TX_DMA       (1U << 24)

#endif
