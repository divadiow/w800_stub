#!/usr/bin/env bash
# Run the production UART, identification and flash mode code with fake peripherals.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -fno-pie -no-pie -fno-strict-aliasing -I"$tmp"
    -fsanitize=undefined -fno-sanitize-recover=undefined -Wno-int-to-pointer-cast)
for target in RTL8710B RTL8710C RTL8720D RTL8720E RTL8721DA; do
    hal="platforms/$target/${target,,}_hal"
    sed -n '/^#define \(Read\|Spic\|FLASH_ID_\|FLASH_DM_\|FLASH_CMD_\|BIT_RD_\|BIT_WR_\|BIT_FRD_\|BIT_PRM_EN\|BIT_CTRLR0_CH\|SYSCFG_CUT_VERSION_\|DUAL_PRM_\|QUAD_PRM_\|SPIC_LOWSPEED\)/p' "$hal.h" > "$tmp/modes.inc"
    {
        sed -n '/^void uart_putc(/,/^}/p; /^int8_t uart_getc_timeout(/,/^}/p;
          /^void uart_set_baud(/,/^}/p; /^void uart_init(/,/^}/p;
          /^void flash_rx_mode_switch(/,/^}/p;
          /^static inline uint32_t SYSCFG_CUTVersion/,/^}/p;
          /^int crc32_memory(/,/^}/p; /^void flash_init(/,/^}/p' "$hal.c"
        if [[ $target == RTL8710C ]]; then
            sed -n '/^u8 hal_flash_get_status(/,/^void flash_init(/{ /^void flash_init(/!p; }' "$hal.c"
        else
            sed -n '/^uint8_t get_chip_data(/,/^}/p' "$hal.c"
        fi
    } > "$tmp/rtl_extra.inc"
    "${cc[@]}" -DPLATFORM_"$target"=1 tests/rtl_extra.c -o "$tmp/extra"
    "$tmp/extra"
    echo "$target UART and flash configuration passed"
done
for target in RTL8710C RTL8720E RTL8721DA; do
    sed -n '/^int sha256_memory_hardware(/,/^}/p' "platforms/$target/${target,,}_hal.c" > "$tmp/rtl_digest.inc"
    "${cc[@]}" -DPLATFORM_"$target"=1 tests/rtl_digest.c -o "$tmp/digest"
    "$tmp/digest"
    echo "$target digest error propagation passed"
done
