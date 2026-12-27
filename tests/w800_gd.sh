#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -I"$t" -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
sed -n '/^uint32_t flash_size_from_jedec(/,/^}/p' src/flasher_stub.c >"$t/density.inc"
sed -n '/^static int gd32_fmc_wait_ready(/,/^int rf_efuse_map_get(/{ /^int rf_efuse_map_get(/!p; }' \
    platforms/GD32VW553/gd32vw553_hal.c >"$t/gd_flash.inc"
"${cc[@]}" -no-pie -fno-pie -DPLATFORM_GD32VW553=1 tests/gd_flash.c -o "$t/gd_flash"
"$t/gd_flash"
"${cc[@]}" -fno-pie -no-pie -DPLATFORM_W800=1 tests/w800_flash.c platforms/hal_generic.c -o "$t/w800_flash"
"$t/w800_flash"
sed -n '/^uint32_t stub_uart =/,/^static int gd32_fmc_wait_ready(/{ /^static int gd32_fmc_wait_ready(/!p; }
        /^int rf_efuse_map_get(/,/^extern int main(/{ /^extern int main(/!p; }' \
    platforms/GD32VW553/gd32vw553_hal.c >"$t/gd_uart.inc"
"${cc[@]}" -DPLATFORM_GD32VW553=1 tests/gd_uart.c -o "$t/gd_uart"
"$t/gd_uart" "$@"
"${cc[@]}" -no-pie -fno-pie -DPLATFORM_W800=1 -DFASTER_CRC32 tests/weak.c platforms/hal_generic.c -o "$t/weak"
"$t/weak"
