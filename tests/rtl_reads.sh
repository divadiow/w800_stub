#!/usr/bin/env bash
# Exercise generic read dispatch and real target wrappers against synthetic data.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -I"$tmp" -Ithird_party -fno-pie -no-pie
    -fsanitize=undefined -fno-sanitize-recover=undefined
    -Wno-attributes -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
for target in RTL8710B RTL8710C RTL8720D RTL8720E RTL8721DA; do
    hal=platforms/$target/${target,,}_hal.c
    {
        sed -n '/^uint32_t hal_read_otp(/,/^}/p; /^void hal_spi_cmd(/,/^}/p' "$hal"
        case "$target" in
            RTL8710C)
                # Keep host libc names intact.
                sed -n '/^void\* memset(/,/^}/p; /^void\* memcpy(/,/^}/p' "$hal" |
                    sed 's/^void\* mem/void* fixture_mem/'
                ;;
            RTL8720E)
                sed -n '/^static void OTP_PowerCmd(/,/^int read_efuse(/{ /^int read_efuse(/!p; }' "$hal"
                ;;
            RTL8710B)
                sed -n '/^int sha256_memory_hardware(/,/^}/p' "$hal"
                ;;
        esac
        if [[ $target != RTL8710C ]]; then
            sed -n '/^int read_efuse(/,/^}/p' "$hal"
        fi
    } >"$tmp/rtl_reads.inc"
    "${cc[@]}" -DPLATFORM_"$target"=1 tests/rtl_reads.c platforms/hal_generic.c -o "$tmp/test"
    "$tmp/test"
    echo "$target synthetic read dispatch passed"
done
