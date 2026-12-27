#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
touch "$tmp/nds32_intrinsic.h"
cc=(${HOST_CC:-gcc} -std=gnu2x -O1 -no-pie -fno-pie -fno-strict-aliasing -Wl,--section-start=.fixture=0x60000000
    -Wno-attributes -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Isrc -Ithird_party -Ithird_party/miniz -I"$tmp"
    -DMINIZ_NO_MALLOC -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES)
for config in platforms/*/Makefile; do
    target=${config%/*}
    name=${target##*/}
    if [[ -n ${FILTER:-} && ! $name =~ $FILTER ]]; then continue; fi
    for variant in full minimal; do
        profile=("-DPLATFORM_$name=1")
        [[ $variant == full ]] || profile+=(-DDISABLE_KV)
        src=(tests/profiles.c platforms/hal_generic.c)
        features=rw
        if [[ $variant == minimal ]] || grep -Eq '^[^#]*-DNO_MINIZ_COMPRESSION' "$config"; then
            profile+=(-DNO_MINIZ_COMPRESSION -DNO_MINIZ_DECOMPRESSION)
            features=off
        else
            src+=(src/stub_miniz.c third_party/miniz/miniz_{tdef,tinfl}.c)
        fi
        "${cc[@]}" "${profile[@]}" "${src[@]}" -o "$tmp/profile"
        "$tmp/profile" internal
        python3 tests/common_stream.py "$tmp/profile" "$features" "$name" "$variant"
    done
done
