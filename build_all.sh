#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build/all/minimal
stage=$(mktemp -d build/.stubs.XXXXXX)
trap 'rm -rf "$stage"' EXIT
mkdir "$stage/minimal"
for dir in platforms/*/; do
    platform=${dir%*/}
    platform=${platform##*/}
    for variant in full minimal; do
        flags=
        output=$stage
        if [[ $variant == minimal ]]; then
            flags="-DNO_MINIZ_COMPRESSION -DNO_MINIZ_DECOMPRESSION -DDISABLE_KV"
            output=$stage/minimal
        fi
        build="build/$variant/$platform"
        file="${platform}_Stub.bin"
        rm -f "$build/$file"
        make -j"$(nproc)" PLATFORM="$platform" BUILD_DIR="$build" CLIFLAGS="$flags" all
        gzip -t "$build/$file"
        cp "$build/$file" "$output/$file"
    done
done

# Do not publish a partial copy or a mix of variants after a failed build.
mv -f "$stage"/*_Stub.bin build/all/
mv -f "$stage/minimal"/*_Stub.bin build/all/minimal/

if [[ ${GITHUB_ACTIONS:-} == true ]]; then
    ./tests/run.sh
    python3 tests/check_images.py
fi
