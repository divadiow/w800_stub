#!/usr/bin/env bash
# Simulated peripheral calls only. No target access.
set -euo pipefail
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for chip in LN882H LN8825 OPL1000A2 RDA5981 MT7697; do
    src="platforms/$chip/${chip,,}_hal.c"
    flags=()
    case $chip in
        LN*)
            sed 's/^#define REG32(a).*/#define REG32(a) (*ln_reg(a))/' "platforms/$chip/${chip,,}_hal.h" >"$t/regs.inc"
            sed -n '/^static uint32_t apb0_clock_hz;/p; /^void uart_putc(/,/^int crc32_memory(/{ /^int crc32_memory(/!p; }
                    /^uint16_t crc16_xmodem(/,/^}/p; /^int read_efuse(/,/^}/p; /^uint8_t get_chip_data(/,/^}/p' "$src"
            sed -n '/^uint32_t hal_read_otp(/,/^}/p; /^void hal_spi_cmd(/,/^}/p' platforms/LN882H/ln882x_flash.c
            ;;
        OPL*)
            sed -n '/^void uart_putc(/,/^void flash_init(/{ /^void flash_init(/!p; }
                    /^uint8_t get_chip_data(/,/^}/p; /^int read_efuse(/,/^}/p' "$src"
            ;;
        RDA*)
            sed -n '/^uint32_t AHBBusClock/,/^void rda_ccfg_ck(/p; /^void rda_ccfg_ck(/,/^}/ { /^void rda_ccfg_ck(/!p; }
                    /^static void rda_crc_start(/,/^}/p; /^static int dma_wait(/,/^}/p
                    /^uint16_t efuse_read_page(/,/^}/p; /^int read_efuse(/,/^}/p
                    /^void hal_spi_cmd(/,/^}/p; /^uint8_t get_chip_data(/,/^}/p' "$src" |
                sed 's/(volatile uint32_t\*)0x4001301C/\&page_reg/'
            ;;
        MT*)
            flags+=(-DPLATFORM_NO_XIP)
            sed -n '/^static uint32_t gXtalFreq/p; /^static uint16_t fraction_/p
                    /^void uart_putc(/,/^int uart_try_set_baud(/p; /^int uart_try_set_baud(/,/^}/ { /^int uart_try_set_baud(/!p; }
                    /^static int controller_fault(/,/^}/p
                    /^uint8_t get_chip_data(/,/^int sha256_memory_hardware(/{ /^int sha256_memory_hardware(/!p; }
                    /^void enable_plls(/,/^}/p; /^void set_cpu_freq_192mhz(/,/^}/p' "$src"
            ;;
    esac >"$t/legacy.inc"
    ${HOST_CC:-gcc} -std=gnu2x -O2 -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -I"$t" -Isrc \
        -DPLATFORM_"$chip"=1 "${flags[@]}" tests/legacy_extra.c -o "$t/check"
    "$t/check"
    echo "$chip synthetic peripheral tests passed"
done
