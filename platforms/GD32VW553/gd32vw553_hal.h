#ifndef GD32VW553_HAL_H
#define GD32VW553_HAL_H

#include <stdbool.h>
#include <stdint.h>

/* Register layout for the GD32VW55x. */
#define FLASH_BASE                   0x08000000u
#define GD32_FMC_BASE                0x40022000u
#define GD32_FMC_KEY                 REG32(GD32_FMC_BASE + 0x04u)
#define GD32_FMC_STAT                REG32(GD32_FMC_BASE + 0x0cu)
#define GD32_FMC_CTL                 REG32(GD32_FMC_BASE + 0x10u)
#define GD32_FMC_BUSY                (1u << 0)
#define GD32_FMC_WPERR               (1u << 4)
#define GD32_FMC_END                 (1u << 5)
#define GD32_FMC_PG                  (1u << 0)
#define GD32_FMC_MER                 (1u << 2)
#define GD32_FMC_START               (1u << 6)
#define GD32_FMC_LOCK                (1u << 7)
#define GD32_FMC_UNLOCK_KEY0         0x45670123u
#define GD32_FMC_UNLOCK_KEY1         0xcdef89abu
#define GD32_FMC_TIMEOUT             0x01000000u
#define GD32_ROM_FLASH_ERASE_SLOT    0x0bf4e05cu
#define RF_EFUSE_BASE                ((volatile const uint8_t*)(GD32_FMC_BASE + 0x200u))
#define GD32_FMC_PID0                REG32(GD32_FMC_BASE + 0x100u)
#define GD32_FMC_PID1                REG32(GD32_FMC_BASE + 0x104u)

#define GD32_GPIOA                   0x40020000u
#define GD32_GPIOB                   0x40020400u
#define GD32_UART1                   0x40004400u
#define GD32_USART0                  0x40004800u
#define GD32_UART2                   0x40011000u
#define GD32_RCU_BASE                0x40023800u
#define GD32_RCU_CTL                 REG32(GD32_RCU_BASE + 0x00u)
#define GD32_RCU_PLL                 REG32(GD32_RCU_BASE + 0x04u)
#define GD32_RCU_CFG0                REG32(GD32_RCU_BASE + 0x08u)
#define GD32_RCU_INT                 REG32(GD32_RCU_BASE + 0x0cu)
#define GD32_RCU_AHB2RST             REG32(GD32_RCU_BASE + 0x14u)
#define GD32_RCU_APB1RST             REG32(GD32_RCU_BASE + 0x20u)
#define GD32_RCU_APB2RST             REG32(GD32_RCU_BASE + 0x24u)
#define GD32_RCU_AHB1EN              REG32(GD32_RCU_BASE + 0x30u)
#define GD32_RCU_AHB2EN              REG32(GD32_RCU_BASE + 0x34u)
#define GD32_RCU_APB1EN              REG32(GD32_RCU_BASE + 0x40u)
#define GD32_RCU_APB2EN              REG32(GD32_RCU_BASE + 0x44u)
#define GD32_RCU_PLLDIGCFG0          REG32(GD32_RCU_BASE + 0x84u)
#define GD32_RCU_CFG1                REG32(GD32_RCU_BASE + 0x8cu)
#define GD32_RCU_PLLDIGCFG1          REG32(GD32_RCU_BASE + 0x94u)

#define GD32_RCU_IRC16MEN            (1u << 0)
#define GD32_RCU_HXTALEN             (1u << 16)
#define GD32_RCU_PLLDIGPU            (1u << 20)
#define GD32_RCU_PLLDIGEN            (1u << 21)
#define GD32_RCU_RFCKMEN             (1u << 22)
#define GD32_RCU_PLLDIGSTB           (1u << 23)
#define GD32_RCU_HXTALPU             (1u << 28)
#define GD32_RCU_HXTALREADY          (1u << 31)
#define GD32_RCU_PLLSRC_HXTAL        (1u << 15)
#define GD32_RCU_RFPLLCALEN          (1u << 14)
#define GD32_RCU_RFPLLPU             (1u << 16)
#define GD32_RCU_BGPU                (1u << 19)
#define GD32_RCU_CFG0_SCS            3u
#define GD32_RCU_CFG0_SCSS           (3u << 2)
#define GD32_RCU_SCS_PLLDIG          2u
#define GD32_RCU_CRC                 (1u << 12)
#define GD32_RCU_DMA                 (1u << 21)
#define GD32_RCU_HAU                 (1u << 5)

#define GD32_RCU_HXTAL_HZ            40000000u
#define GD32_RCU_IRC16M_HZ           16000000u
#define GD32_RCU_LXTAL_HZ            32768u

#define GD32_GPIO_REG(base, off)     REG32((base) + (off))
#define GD32_GPIO_CTL(base)          GD32_GPIO_REG(base, 0x00U)
#define GD32_GPIO_OMODE(base)        GD32_GPIO_REG(base, 0x04U)
#define GD32_GPIO_OSPD(base)         GD32_GPIO_REG(base, 0x08U)
#define GD32_GPIO_PUD(base)          GD32_GPIO_REG(base, 0x0cU)
#define GD32_GPIO_AFSEL0(base)       GD32_GPIO_REG(base, 0x20U)
#define GD32_GPIO_AFSEL1(base)       GD32_GPIO_REG(base, 0x24U)

#define GD32_USART_REG(base, off)    REG32((base) + (off))
#define GD32_USART_CTL0(base)        GD32_USART_REG(base, 0x00U)
#define GD32_USART_BAUD(base)        GD32_USART_REG(base, 0x0cU)
#define GD32_USART_STAT(base)        GD32_USART_REG(base, 0x1cU)
#define GD32_USART_INTC(base)        GD32_USART_REG(base, 0x20U)
#define GD32_USART_RDATA(base)       GD32_USART_REG(base, 0x24U)
#define GD32_USART_TDATA(base)       GD32_USART_REG(base, 0x28U)
#define GD32_USART_RFCS(base)        GD32_USART_REG(base, 0xd0U)

#define GD32_USART_CTL0_UEN          (1U << 0)
#define GD32_USART_CTL0_REN          (1U << 2)
#define GD32_USART_CTL0_TEN          (1U << 3)
#define GD32_USART_STAT_ORERR        (1U << 3)
#define GD32_USART_STAT_RBNE         (1U << 5)
#define GD32_USART_STAT_TBE          (1U << 7)
#define GD32_USART_INTC_OREC         (1U << 3)
#define GD32_USART_RFCS_RFEN         (1u << 8)
#define GD32_USART_CTL0_OVSMOD       (1u << 15)
#define GD32_USART_BAUD_MASK         0x0000ffffU

#define GD32_MTIME_CONTROL           REG32(0xd1000ff8u)
#define GD32_MTIME_USE_SYSCLK        (1u << 2)

#define GD32_HAU_BASE                0x4c060400u
#define GD32_HAU_CONTROL             REG32(GD32_HAU_BASE + 0x00u)
#define GD32_HAU_INPUT               REG32(GD32_HAU_BASE + 0x04u)
#define GD32_HAU_CONFIG              REG32(GD32_HAU_BASE + 0x08u)
#define GD32_HAU_DIGEST(i)           REG32(GD32_HAU_BASE + 0x0cu + 4u * (i))
#define GD32_HAU_STATUS              REG32(GD32_HAU_BASE + 0x24u)
#define GD32_HAU_DIGEST_EXT(i)       REG32(GD32_HAU_BASE + 0x324u + 4u * (i))
#define GD32_HAU_SHA256              ((1u << 18) | (1u << 7))
#define GD32_HAU_BYTE_SWAP           (2u << 4)
#define GD32_HAU_START               (1u << 2)
#define GD32_HAU_CALCULATE           (1u << 8)
#define GD32_HAU_BUSY                (1u << 3)
#define GD32_HAU_TIMEOUT             0x10000u

#endif
