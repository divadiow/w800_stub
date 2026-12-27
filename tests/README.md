# Stub regression tests

Run the native suite from the repository root on a little-endian Linux host with Bash, GCC and Python 3.9 or newer. No device or UART is used.

```sh
./tests/run.sh
```

The suite runs the shared dispatcher against RAM-backed NOR, the real miniz and LittleFS implementations, and selected platform functions with mocked DMA, ROM, SPI and UART registers. Platform fixtures extract the functions from the checked-out sources at test time. RDA5981 uses a non-PIE host binary so the simulated DMA source fits in a 32-bit address.

To check the complete image set, install the cross compilers required by the platform Makefiles and run the following commands.

```sh
./build_all.sh
python3 tests/check_images.py
```

The image check covers gzip integrity, word alignment, the compiled command list and the TR6260 and W800 image headers and payload checksums. LN8825, RTL8720D and TR6260 disable compression in both variants. TR6260 includes a build timestamp in its header.

## Behaviour to check on hardware

- Record array contents and status registers before startup, after a read and after a power cycle. LN882H, LN8825, TR6260 and ECR6600 may still set quad enable for mapped reads. Check persistence on the actual flash part. The LN TH25Q16HB preparation sequence is deferred until a mutation.
- Confirm the first serial frame on each GD32 port and both supported product densities. Check the new baud rate on LN8825.
- Exercise a disposable sector with unequal data on either side. Starts must be sector aligned. Explicit range erases require whole sectors. A download may end within a sector and preserves the remaining bytes. Power loss during an erase and rewrite can still lose that sector.
- Compare independent readback after raw, compressed and framed writes. Measure ACK latency with readback verification enabled. Check cached reads, failed operations and retries at the fastest supported baud rate.
- Check that chip erase preserves the first 8 KiB on W800 and restores the first 4 KiB on RDA5981. Verify negative results for unsupported RUN and OTP operations.
- Verify that Realtek KV reads leave flash unchanged, that SET can initialise a blank partition, and that SET refuses an unrecognised nonblank partition.

Native tests cannot establish physical flash timings, vendor ROM behaviour, cache coherency, status-register persistence, or power-loss recovery.

## Native function inventory and offline CPU runs

The [review](REVIEW.md) lists the evidence for each original review change. The [XR notes](XR.md) describe the handoff and remaining physical checks.

```sh
HOST_CC="gcc -fsanitize=undefined -fno-sanitize-recover=all" python3 tests/native_coverage.py > /tmp/native.csv
python3 -m pip install unicorn==2.1.4
python3 tests/rom/run.py build/all /path/to/roms/*.bin
```

Use a Linux virtual environment for Unicorn. The last command also accepts the root of an extracted workflow artifact instead of `build/all`. It matches the local input files by hash and uses temporary symlinks. Supply the ten reference ROM captures listed in [legacy_rom.py](rom/legacy_rom.py) and [xr_pins.py](rom/xr_pins.py), counting XR806 once. These files are external inputs and are never downloaded by the tests. Run Python with assertions enabled.

The scripts can also be used independently. For example the following tests require only the specified packaged images.

```sh
python3 tests/rom/xr_smoke.py XR872 build/all/XR872_Stub.bin --xmodem
python3 tests/rom/xr_smoke.py XR872 build/all/XR872_Stub.bin --xmodem --supplement
python3 tests/rom/rtl_bd_smoke.py build/all
python3 tests/rom/rtl_e_smoke.py build/all
python3 tests/rom/startup.py build/all
python3 tests/rom/gd_smoke.py build/all/GD32VW553_Stub.bin
```

For XR809, use the following commands for the full build. Repeat with `build/all/minimal/XR809_Stub.bin` for minimal. The first run follows the captured SetPC dispatcher for package settings 0, 2 and 6. The supplemental boot starts directly with blank ROM, forces two CE timeouts, verifies recovery and checks the entire simulated array after chip erase.

```sh
python3 tests/rom/xr_smoke.py XR809 build/all/XR809_Stub.bin --rom /path/to/XR809.bin --xmodem
python3 tests/rom/xr_smoke.py XR809 build/all/XR809_Stub.bin --rom /path/to/XR809.bin --xmodem --supplement
```

The MT7697 accelerator timing experiment is separate from the normal tests. In `python3 tests/rom/legacy_smoke.py build/all . --chips MT7697 --mt-delay 100` the artificial delay intentionally exceeds the fixed wait. Expect an assertion about an early read. The units are emulated basic blocks without any calibrated relationship to elapsed hardware time. The default count is 3.

The native matrix uses production command dispatch and platform feature flags with substitute hardware callbacks. Focused tests separately exercise actual driver functions. The CPU tests boot packaged code, with selected real ROM routines or modeled vendor calls and synthetic peripherals. Unicorn lacks some target-specific instructions. The GD32 test models two CSR operations and decodes the unsupported RV32 bit instructions it encounters. The RTL8720E and RTL8721DA test models DLS and LE. Unexpected instruction faults fail the tests.

The [startup model](rom/startup.py) covers only the initial instruction sequences in the W800, ECR6600 and TR6260 packages. It decodes the C-SKY literal loads and branch, simulates BSS clearing and checks the vector table. On NDS32 it evaluates the immediate pairs for the stack, global pointer and first C call. It stops at the call target on all three. The expected encodings follow the repository toolchains. A compiler or startup change may require updating the decoder. The driver and dispatcher tests for these platforms run as native C.
