#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build/all/minimal
for dir in platforms/*/; do
    platform=${dir%*/}
    platform=${platform##*/}
    for variant in full minimal; do
        flags=
        output=build/all
        if [[ $variant == minimal ]]; then
            flags="-DNO_MINIZ_COMPRESSION -DNO_MINIZ_DECOMPRESSION -DDISABLE_KV"
            output=build/all/minimal
        fi
        build="build/$variant/$platform"
        file="${platform}_Stub.bin"
        rm -f "$build/$file" "$output/$file"
        make -j"$(nproc)" PLATFORM="$platform" BUILD_DIR="$build" CLIFLAGS="$flags" all
        gzip -t "$build/$file"
        cp "$build/$file" "$output/$file"
    done
done

if [[ ${GITHUB_ACTIONS:-} == true ]]; then
    ./tests/run.sh
    python3 tests/check_images.py
fi
