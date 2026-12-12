#!/usr/bin/env bash
# Native tests only. Nothing connects to a device.
set -euo pipefail
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc=(${HOST_CC:-gcc} -std=gnu2x -O2 -Isrc -Ithird_party -Ithird_party/miniz -I"$t")
"${cc[@]}" -DLFS_NO_MALLOC tests/kv.c third_party/rtl_kv/kv.c third_party/littlefs/{lfs,lfs_util}.c -o "$t/kv"
"$t/kv"
