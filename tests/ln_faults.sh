#!/usr/bin/env bash
# Synthetic LN register and dispatch tests, no device or UART required.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for part in LN882H LN8825; do
    sed -n '/^int crc32_memory(/,/^}/p; /^int read_efuse(/,/^}/p' "platforms/$part/${part,,}_hal.c" >"$t/ln_reads.inc"
    if [[ $part == LN882H ]]; then
        sed -n '/^static uint32_t apb0_clock_hz;/p; /^int uart_try_set_baud(/,/^}/p' \
            platforms/LN882H/ln882h_hal.c >>"$t/ln_reads.inc"
    fi
    flags=()
    [[ $part != LN8825 ]] || flags+=(-DNO_MINIZ_COMPRESSION -DNO_MINIZ_DECOMPRESSION)
    ${HOST_CC:-gcc} -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -std=gnu2x -O2 \
        -Isrc -I"$t" -DPLATFORM_"$part"=1 "${flags[@]}" tests/ln_faults.c platforms/hal_generic.c -o "$t/ln_faults"
    "$t/ln_faults"
done
