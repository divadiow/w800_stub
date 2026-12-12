#!/usr/bin/env bash
# Native tests only. Nothing connects to a device.
set -euo pipefail
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -Isrc -Ithird_party -Ithird_party/miniz -I"$t")
"${cc[@]}" -DLFS_NO_MALLOC tests/kv.c third_party/rtl_kv/kv.c third_party/littlefs/{lfs,lfs_util}.c -o "$t/kv"
"$t/kv"

rda=platforms/RDA5981/rda5981_hal.c
sed -n '/^#define CRC_CHUNK/p; /^int crc32_memory(/,/^}/p' "$rda" >"$t/rda_extract.inc"
"${cc[@]}" -fno-pie -no-pie -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast tests/rda.c -o "$t/rda"
"$t/rda"
sed -n '/^uint32_t hal_read_otp(/,/^}/p' "$rda" >"$t/rda_otp.inc"
"${cc[@]}" tests/rda_otp.c -o "$t/rda_otp"
"$t/rda_otp"
