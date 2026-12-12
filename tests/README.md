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
