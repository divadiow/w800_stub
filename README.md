# Easy Flasher RAM stubs

These images run from SRAM after a platform-specific loader hands over control. The custom protocol uses request marker `0xA5` and reply marker `0x5A`. Query `0xFF` for the commands compiled into the running image. Individual operations can still fail if the flash type, ROM revision or peripherals do not support them.

See the [review and test results](tests/REVIEW.md), [XR loader and pin routing notes](tests/XR.md) and [test instructions](tests/README.md).

## Building

Run from the repository root on Linux. The [workflow](.github/workflows/workflow.yaml) sets up the ARM and RISC-V compilers. The NDS32 and C-SKY Makefiles extract their toolchains on first use.

```sh
make PLATFORM=XR872 all
./build_all.sh
python3 tests/check_images.py
```

A single build produces `build/XR872/XR872_Stub.bin` in this example. The matrix publishes gzip images under `build/all/` and `build/all/minimal/`. The minimal builds disable compression and KV. LN8825, RTL8720D and TR6260 omit compression in both builds. Decompress the selected file once before uploading and honour its platform-specific header or vector layout.

## Xradio targets

| Platform | Source | Full build | Minimal build |
|---|---|---|---|
| XR806 | [XR806](platforms/XR806) | `XR806_Stub.bin` | `minimal/XR806_Stub.bin` |
| XR809 | [XR809](platforms/XR809) | `XR809_Stub.bin` | `minimal/XR809_Stub.bin` |
| XR872 | [XR872](platforms/XR872) | `XR872_Stub.bin` | `minimal/XR872_Stub.bin` |

These are paths inside the [workflow artifact](https://github.com/divadiow/w800_stub/actions/workflows/workflow.yaml). To build XR809 by itself, run `make PLATFORM=XR809 all`. All three start at their first Thumb instruction and support hardware SHA-256 via command `0x09`. XR809 loads at `0x10000` and uses SetPC `0x10001`. XR806 starts at 115200 baud. See [XR handoff and capabilities](tests/XR.md).

## Flash operations

Use aligned 4 KiB sectors for range erases and align download starts to a sector. The stub preserves the suffix of a partial final sector by reading, erasing, rewriting and verifying it. A power interruption during that operation can lose the sector. Keep a backup before any mutation. Full compression builds use raw DEFLATE with [miniz](third_party/miniz/LICENSE).

### WinnerMicro W800 and W806

Both use the W800 image. WinnerMicro framing is used during upload, then the common protocol takes over. The first 8 KiB are reserved. W806 has no RF MAC. The W800 stub rejects mode-dependent OTP reads.

The original W800 review reported hardware tests on 2 MiB W800 and 1 MiB W806. It reported successful W800 restoration at 115200, 230400, 460800, 921600, 1500000 and 2000000 baud. The 2500000 ceiling and this revision still need hardware verification.
