#!/usr/bin/env bash
# Visit each chip's real HAL with synthetic clock, UART, GPIO and SPI state.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -fno-strict-aliasing)
for chip in XR806 XR809 XR872; do
    "${cc[@]}" -DPLATFORM_"$chip"=1 -ffunction-sections -Wl,--gc-sections tests/xr_extra.c platforms/hal_generic.c -o "$tmp/test"
    "$tmp/test"
    echo "$chip UART recovery, clock, pinmux and product paths passed"
done
