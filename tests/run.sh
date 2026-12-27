#!/usr/bin/env bash
# Native tests only. Nothing connects to a device.
set -euo pipefail
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -Isrc -Ithird_party -Ithird_party/miniz -I"$t")
"${cc[@]}" -DLFS_NO_MALLOC tests/kv.c third_party/rtl_kv/kv.c third_party/littlefs/{lfs,lfs_util}.c -o "$t/kv"
"$t/kv"

for mode in full LIGHT_MEMCPY LIGHT_MEMSET both; do
    flags=()
    [[ $mode == LIGHT_MEMCPY || $mode == both ]] && flags+=(-DLIGHT_MEMCPY)
    [[ $mode == LIGHT_MEMSET || $mode == both ]] && flags+=(-DLIGHT_MEMSET)
    "${cc[@]}" -fno-builtin "${flags[@]}" tests/libc.c -o "$t/libc"
    "$t/libc"
done

rda=platforms/RDA5981/rda5981_hal.c
sed -n '/^#define CRC_CHUNK/p; /^int crc32_memory(/,/^}/p' "$rda" >"$t/rda_extract.inc"
"${cc[@]}" -fno-pie -no-pie -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast tests/rda.c -o "$t/rda"
"$t/rda"
sed -n '/^uint32_t hal_read_otp(/,/^}/p' "$rda" >"$t/rda_otp.inc"
"${cc[@]}" tests/rda_otp.c -o "$t/rda_otp"
"$t/rda_otp"

miniz=(-DMINIZ_NO_MALLOC -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_APIS
       -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES src/stub_miniz.c third_party/miniz/miniz_{tdef,tinfl}.c)
"${cc[@]}" -DPLATFORM_OPL1000A2=1 tests/opl.c "${miniz[@]}" -o "$t/opl"
python3 - "$t/opl" <<'PYTHON'
import random, subprocess, sys, zlib
for data in (random.Random(7).randbytes(1048576), b'\xff' * 1048576):
    output = subprocess.check_output([sys.argv[1]], input=data)
    for level in (1, 5):
        for length in (0, 1, 4096, 16383, 16384, 16385, 32768, len(data)):
            decoder = zlib.decompressobj(-15)
            assert decoder.decompress(output) == data[:length] and decoder.eof
            output = decoder.unused_data
    assert not output
print("OPL raw DEFLATE round trips passed")
PYTHON

gd=platforms/GD32VW553/gd32vw553_hal.c
sed -n '/^static bool uart_selected;/p; /^int8_t uart_getc_timeout(/,/^}/p; /^void uart_init(/,/^}/p;
        /^static int gd32_fmc_wait_ready(/,/^}/p; /^void flash_init(/,/^}/p; /^int flash_erase_chip(/,/^}/p' "$gd" >"$t/gd.inc"
"${cc[@]}" tests/gd.c -o "$t/gd"
"$t/gd"

common=(-Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -DPLATFORM_W800=1
        tests/common.c platforms/hal_generic.c "${miniz[@]}")
"${cc[@]}" "${common[@]}" -o "$t/common"
python3 - <<'PYTHON' | "$t/common"
import struct, sys, zlib
data = bytes((i*31 + i//257) & 255 for i in range(65536))
for n in (1,127,128,129,255,256,257,512,1023,1024,4095,4096,4097,8193,
          20481,24575,24576,25000,32768,65536):
    compressed = zlib.compress(data[:n])[2:-4]
    sys.stdout.buffer.write(struct.pack('<I', len(compressed)) + compressed)
PYTHON
"${cc[@]}" "${common[@]}" -DNO_MINIZ_COMPRESSION -DNO_MINIZ_DECOMPRESSION -o "$t/minimal"
"$t/minimal"

# Leave disabled miniz builds unoptimized to catch missing feature guards.
for features in rw r w off; do
    flags=(-O0 -DPLATFORM_XR806=1 -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
    [[ $features == *r* ]] || flags+=(-DNO_MINIZ_COMPRESSION)
    [[ $features == *w* ]] || flags+=(-DNO_MINIZ_DECOMPRESSION)
    [[ $features == rw ]] && flags+=(-Os -DFASTER_CRC32)
    "${cc[@]}" "${flags[@]}" tests/common.c platforms/hal_generic.c "${miniz[@]}" -o "$t/stream"
    python3 tests/common_stream.py "$t/stream" "$features"
done

ln=platforms/LN882H
sed -n '/^static void spi_command(/,/^int flash_program_page(/{ /^int flash_program_page(/!p; }' "$ln/ln882x_flash.c" >"$t/ln.inc"
for h in 0 1; do
    "${cc[@]}" -DPLATFORM_LN882H="$h" -DPLATFORM_LN8825="$((1-h))" -I"$ln" tests/ln.c -o "$t/ln"
    "$t/ln"
done

# Replace the CPU intrinsics and all real SPI bus activity.
touch "$t/nds32_intrinsic.h"
for platform in ECR6600 TR6260; do
    sed -n '/^static int spi_cmd_none(/,/^static int spi_otp_read_region(/{ /^static int spi_otp_read_region(/!p; }
            /^static int spi_otp_read_region(/,/^}/p; /^int flash_program_page(/,/^}/p;
            /^int flash_erase_range(/,/^}/p; /^int flash_erase_chip(/,/^}/p;
            /^void hal_spi_cmd(/,/^}/p; /^uint32_t hal_read_otp(/,/^}/p' "platforms/$platform/${platform,,}_hal.c" >"$t/nds.inc"
    "${cc[@]}" -DPLATFORM_"$platform"=1 tests/nds.c -o "$t/nds"
    "$t/nds"
done

sed -n '/^int uart_try_set_baud(/,/^}/p' platforms/LN8825/ln8825_hal.c >"$t/baud.inc"
sed -n '/^#define OTP_LMAP_LEN/p; /^#define LOGICAL_MAP_SECTION_LEN/p; /^#define OTP_LTYP/p;
        /^#define OTP_GET_LTYP/p; /^#define OTP_LBASE_EFUSE/p' platforms/RTL8720E/rtl8720e_hal.h >"$t/map.inc"
sed -n '/^static int OTP_Read32(/,/^}/p; /^int OTP_LogicalMap_Read(/,/^}/p;
        /^int read_efuse(/,/^}/p' platforms/RTL8720E/rtl8720e_hal.c | sed 's/int read_efuse(/int read_map(/' >>"$t/map.inc"
sed -n '/^int read_efuse(/,/^}/p; /^int read_factory_mac(/,/^}/p; /^uint8_t get_chip_data(/,/^}/p' platforms/RTL8710C/rtl8710c_hal.c >"$t/rtl.inc"
"${cc[@]}" tests/drivers.c -o "$t/drivers"
"$t/drivers"

"${cc[@]}" tests/xr872.c -o "$t/xr872"
"$t/xr872"

for device in XR806 XR809 XR872 XR806_KEEP; do
    flags=(-DPLATFORM_"${device%_KEEP}"=1 -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
    [[ $device != XR806_KEEP ]] || flags+=(-DXR_SPI_KEEP_OPEN)
    "${cc[@]}" "${flags[@]}" tests/xr_bus.c platforms/hal_generic.c "${miniz[@]}" -o "$t/bus"
    "$t/bus" faults
    python3 tests/common_stream.py "$t/bus" rw "${device%_KEEP}"
done

sed -n '/^void flash_init(/,/^uint8_t get_chip_data(/{ /^uint8_t get_chip_data(/!p; }' platforms/OPL1000A2/opl1000a2_hal.c >"$t/opl_flash.inc"
"${cc[@]}" -DPLATFORM_OPL1000A2=1 tests/opl_flash.c -o "$t/opl_flash"
"$t/opl_flash"

bash tests/realtek.sh
bash tests/rtl_extra.sh
bash tests/rtl_reads.sh

sed -n '/^#ifndef RDA_CTL_POLLS/,/^static void rda_crc_start(/{ /^static void rda_crc_start(/!p; }' "$rda" >"$t/rda_flash.inc"
"${cc[@]}" -DPLATFORM_RDA5981=1 tests/rda_flash.c -o "$t/rda_flash"
"$t/rda_flash"

sed -n '/^static uint32_t gXtalFreq/p; /^static uint16_t fraction_/p;
    /^int uart_try_set_baud(/,/^uint8_t get_chip_data(/{ /^uint8_t get_chip_data(/!p; }' platforms/MT7697/mt7697_hal.c |
    sed 's/__asm volatile ("isb");/(void)0;/' >"$t/mt.inc"
"${cc[@]}" -DPLATFORM_MT7697=1 tests/mt.c -o "$t/mt"
"$t/mt"

bash tests/ln_faults.sh
bash tests/nds_extra.sh
bash tests/xr_extra.sh
bash tests/legacy_extra.sh
bash tests/w800_gd.sh
bash tests/build.sh
bash tests/profiles.sh
