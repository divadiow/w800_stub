#!/usr/bin/env bash
# Exercise real make rules and image packers in an isolated, offline tree.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{bin,tests,platforms}
cp Makefile build_all.sh "$tmp/"
cp -r src third_party "$tmp/"
for platform in ECR6600 TR6260 W800 RTL8710C RTL8720E XR806; do
    mkdir "$tmp/platforms/$platform"
    cp platforms/"$platform"/*.{c,ld} platforms/"$platform"/Makefile "$tmp/platforms/$platform/"
done
cp platforms/{hal_generic,xr_spi,xr_start,xr_sha}.c "$tmp/platforms/"
cp platforms/ECR6600/start.S "$tmp/platforms/ECR6600/"
cp platforms/W800/{start.S,make_w800_image.py} "$tmp/platforms/W800/"
cp platforms/TR6260/generate-tr6260-header.py "$tmp/platforms/TR6260/"
cd "$tmp"
touch platforms/RTL8710C/hal_crypto_lib_soc_is.o src/{source,assembly}.h
# Tiny local archives prove that the actual prebuild ran before parallel compiles.
mkdir -p nds32le-elf bin platforms/W800/csky
touch nds32le-elf/ready bin/ready
tar cJf platforms/ECR6600/nds32le-elf.tar.xz nds32le-elf/ready
tar czf platforms/W800/csky/csky-elf-noneabiv2-tools-x86_64-newlib-20250328.tar.gz bin/ready
unset MAKEFLAGS MFLAGS MAKEOVERRIDES GITHUB_ACTIONS FAIL
export FAULT_LOG="$tmp/fault" TOOLCHAIN="$tmp/bin/" CROSS_COMPILE=fake-
export REAL_CP="$(command -v cp)" REAL_GZIP="$(command -v gzip)" REAL_TAR="$(command -v tar)"
export PATH="$tmp/bin:$PATH"
cat > bin/tool <<'TOOLS'
#!/usr/bin/env bash
set -eu
fault() { echo "$FAIL" > "$FAULT_LOG"; exit 17; }
case ${0##*/} in
    tar)
        if [[ ${FAIL:-} == prebuild ]]; then fault; fi
        sleep 0.05
        exec "$REAL_TAR" "$@" ;;
    fake-gcc)
        out=${!#}
        case "$out" in
            *ECR6600*|*TR6260*) test -e platforms/ECR6600/nds32le-elf/ready ;;
            *W800*) test -e platforms/W800/csky/bin/ready ;;
        esac
        if [[ $out == *.o ]]; then
            [[ " $* " == *" -MMD -MP -c "* ]]
            src=${*: -3:1}
            echo "compile $src" >> log
            if [[ ${FAIL:-} == compile && $src == src/flasher_stub.c ]]; then
                echo partial > "$out"
                fault
            fi
            dep=
            case "$src" in
                src/flasher_stub.c) dep=src/source.h ;;
                *.S) dep=src/assembly.h ;;
            esac
            echo "$out: $src $dep" > "${out%.o}.d"
            if [[ " $* " == *" -DDISABLE_KV"* ]]; then printf mini; else printf full; fi > "$out"
        else
            echo "link $out" >> log
            cat "${out%/*}/src/flasher_stub.o" > "$out"
        fi ;;
    fake-objcopy) "$REAL_CP" "$3" "$4" ;;
    fake-size|fake-objdump) : ;;
    gzip)
        if [[ ${FAIL:-} == gzip && $1 != -t ]]; then fault; fi
        if [[ ${FAIL:-} == invalid && $1 == -t ]]; then
            echo "$FAIL" > "$FAULT_LOG"
            printf broken > "$2"
        fi
        exec "$REAL_GZIP" "$@" ;;
    cp)
        if [[ ${FAIL:-} == copy && $1 == build/minimal/* ]]; then
            printf partial > "$2"
            fault
        fi
        exec "$REAL_CP" "$@" ;;
esac
TOOLS
chmod +x bin/tool
for name in fake-{gcc,objcopy,size,objdump} cp gzip tar; do ln -s tool "bin/$name"; done
build() { : > log; make -j8 PLATFORM="$1" "${@:2}" all > output; }
reject() {
    local expected=$1
    shift
    rm -f fault
    if env FAIL="$expected" "$@" > output 2>&1; then echo "Expected $expected failure" >&2; exit 1; fi
    test "$(cat fault)" = "$expected"
}

build W800 -n
test ! -e build
test ! -e platforms/W800/csky/bin
reject prebuild make -j8 PLATFORM=W800 all
test ! -s log
build W800
build W800
test ! -s log
# Pretend each prerequisite changed. Rapid touches can share an mtime.
build W800 -W src/source.h
test "$(grep '^compile' log)" = 'compile src/flasher_stub.c'
build W800 -W src/assembly.h
test "$(grep '^compile' log)" = 'compile platforms/W800/start.S'
build W800 -W platforms/W800/stub.ld
test "$(cat log)" = 'link build/W800/W800_stub.elf'
build W800 -W platforms/W800/make_w800_image.py
test ! -s log
grep -q 'Producing stub' output
build TR6260
build TR6260 -W platforms/TR6260/generate-tr6260-header.py
test ! -s log
grep -q 'Producing stub' output
build RTL8710C
build RTL8710C -W platforms/RTL8710C/hal_crypto_lib_soc_is.o
test "$(cat log)" = 'link build/RTL8710C/RTL8710C_stub.elf'
build RTL8720E
grep -q 'compile third_party/rtl_kv/kv.c' log
build RTL8720E CLIFLAGS=-DDISABLE_KV=1
grep -q 'compile src/flasher_stub.c' log
if grep -q 'compile third_party/rtl_kv/kv.c' log; then exit 1; fi
test "$(gzip -dc build/RTL8720E/RTL8720E_Stub.bin)" = mini
build RTL8720E
test "$(gzip -dc build/RTL8720E/RTL8720E_Stub.bin)" = full
reject compile make PLATFORM=XR806 all
test ! -e build/XR806/src/flasher_stub.o
reject gzip make PLATFORM=XR806 all
test ! -e build/XR806/XR806_Stub.bin
build XR806
test "$(gzip -dc build/XR806/XR806_Stub.bin)" = full

# Simulate CI hooks without invoking this suite recursively.
printf '#!/bin/sh\ntouch checked\n' > tests/run.sh
chmod +x tests/run.sh
printf 'from pathlib import Path\nassert Path("checked").exists()\n' > tests/check_images.py
GITHUB_ACTIONS=true bash build_all.sh > output
test -e checked
for p in ECR6600 TR6260 W800 RTL8710C RTL8720E XR806; do
    gzip -t "build/all/${p}_Stub.bin" "build/all/minimal/${p}_Stub.bin"
    test "$(gzip -dc "build/all/${p}_Stub.bin" | tail -c4)" = full
    test "$(gzip -dc "build/all/minimal/${p}_Stub.bin" | tail -c4)" = mini
done
# A broken new package must never replace an already complete full/minimal pair.
sha256sum build/all/*_Stub.bin build/all/minimal/*_Stub.bin > previous
touch src/source.h
for fail in compile gzip invalid copy; do
    reject "$fail" bash build_all.sh
    sha256sum --check --quiet previous
done
bash build_all.sh > output
echo 'Offline make, incremental rebuild and packaging tests passed'
