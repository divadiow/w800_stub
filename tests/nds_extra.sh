#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
touch "$tmp/nds32_intrinsic.h"
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -I"$tmp" -I. -fno-pie -no-pie
    -fsanitize=undefined -fno-sanitize-recover=undefined -Wno-int-to-pointer-cast)
for target in ECR6600 TR6260; do
    sed -n '/^uint32_t flash_size_from_jedec(/,/^}/p' src/flasher_stub.c >"$tmp/nds_extra.inc"
    sed -n '/^void uart_putc(/,/^}/p; /^int8_t uart_getc_timeout(/,/^}/p;
        /^int uart_try_set_baud(/,/^}/p; /^void uart_set_baud(/,/^}/p;
        /^void flash_init(/,/^}/p; /^int crc32_memory(/,/^}/p;
        /^uint8_t get_chip_data(/,/^}/p' "platforms/$target/${target,,}_hal.c" >>"$tmp/nds_extra.inc"
    "${cc[@]}" -DPLATFORM_"$target"=1 tests/nds_extra.c -o "$tmp/test"
    "$tmp/test"
    echo "$target UART, CRC forwarding, identity and flash startup passed"
done
