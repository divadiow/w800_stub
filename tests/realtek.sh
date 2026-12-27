#!/usr/bin/env bash
# Run actual driver, cache and readback routines with a RAM-backed ROM model.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -fno-pie -fno-strict-aliasing -Ithird_party
    -fsanitize=undefined -fno-sanitize-recover=undefined -DLFS_NO_MALLOC)
for src in third_party/rtl_kv/kv.c third_party/littlefs/{lfs,lfs_util}.c; do
    "${cc[@]}" -DDiagSnPrintf=snprintf -c "$src" -o "$tmp/${src##*/}.o"
done
for target in RTL8710B RTL8710C RTL8720D RTL8720E RTL8721DA; do
    hal="platforms/$target/${target,,}_hal"
    {
        sed -n '/^#define FLASH_\(PAGE\|SECTOR\|BLOCK\)_SIZE/p; /^static inline int range_is_within(/,/^}/p' platforms/hal_generic.h
        sed -n '/^int buffer_is_erased(/,/^}/p; /^int stub_flash_read(/,/^}/p' platforms/hal_generic.c
        sed -n '/^#define SCB_CCR_DC_Pos/,/^#define CCSIDR_SETS/p;
            /^static inline void SCB_InvalidateDCache(/,/^}/p;
            /^static inline void SCB_InvalidateDCache_by_Addr(/,/^}/p;
            /^static inline void DCache_Invalidate(/,/^}/p' "$hal.h"
        sed -n '/^const uint32_t LFS_FLASH_SIZE =/,/^};/p;
            /^int FLASH_WriteStream(/,/^}/p;
            /^static int lfs_nor_valid(/,/^}/p;
            /^int lfs_nor_\(read\|erase\|prog\)(.*)$/,/^}/p;
            /^int lfs_diskio_sync(.*)$/,/^}/p;
            /^int flash_program_page(/,/^}/p; /^int flash_erase_range(/,/^}/p;
            /^int flash_erase_chip(/,/^}/p' "$hal.c"
        sed -n '/^static int flash_blank(/,/^}/p; /^static int flash_erase_checked(/,/^}/p;
            /^static int flash_program_checked(/,/^}/p' src/flasher_stub.c
    } > "$tmp/realtek.inc"
    kv=()
    if [[ $target == RTL8720E || $target == RTL8721DA ]]; then
        kv=("$tmp"/*.o)
    fi
    "${cc[@]}" -Wall -no-pie -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -I"$tmp" \
        -DPLATFORM_"$target"=1 tests/realtek.c "${kv[@]}" -o "$tmp/test"
    "$tmp/test"
    echo "$target page, sector, cache and readback tests passed"
done
