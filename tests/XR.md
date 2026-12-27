# XR806, XR809 and XR872

## Loader handoff

| Target | Load decompressed bytes at | Thumb entry | SHA-256 | Silicon eFuse |
|---|---|---|---|---|
| XR806 v3 | `0x00201000` | `0x00201001` | CE | 128-byte register mirror |
| XR809 v1 | `0x00010000` | `0x00010001` | CE | Unadvertised |
| XR872 v2 | `0x00201000` | `0x00201001` | CE | Unadvertised |

The ROM jumps to the first instruction. XR809 has no 256-byte vector prefix. Its [SetPC regression](rom/xr_smoke.py) starts inside the captured v1 dispatcher and checks the acknowledgement and destination before running the stub. [Shared startup](../platforms/xr_start.c) masks interrupts and installs the stack before entering compiled C. On XR809 it also selects the main stack. C clears BSS and calls main.

XR806 starts at **115200**, preferring undivided DEVCLK as in the original stub. The v3 [ROM divider test](rom/xr_pins.py) checks all 128 M/N combinations. Encoded M=4 means divide by 8. If DEVCLK is unavailable or misses the requested baud, the stub tries the 24, 26, 32 or 40 MHz oscillator selected in SYS_HOSC_CTRL. The [UART tests](xr_extra.c) cover all four settings, a disabled PLL, divider limits and refused latch changes. XR809 and XR872 retain the live UART speed. On XR872 keep the upload clear of the ROM staging buffer at `0x00200000` and use 1024-byte chunks.

After the jump use the custom A5/5A protocol. A host expecting the XR809 stock loader's 55/OK exchange needs a separate path. This repository covers only the stubs.

All three run from SRAM and use SPI0. They support product and JEDEC IDs, CRC32, legacy and raw XMODEM transfers, sector, block and chip erase, baud changes, and the common memory and capability commands. Full builds also support compressed reads and writes. Flash OTP depends on the JEDEC table. RUN is unadvertised.

## Block erase

The [shared selector](../platforms/hal_generic.c) uses 64 KiB (D8h) only on a 64 KiB boundary with at least 64 KiB left in the requested range. It requires a complete JEDEC ID with evidence for both D8h and 4 KiB (20h). Other IDs retain the previous sector path. No 32 KiB command is issued. The 24-bit addressing limit still applies.

Sources for the packed IDs include the [XR806 configuration](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/src/driver/chip/flashchip/flash_chip_cfg.c#L48-L369), [XR809 default and part drivers](https://github.com/XradioTech/XR809SDK/tree/a3ec55fffe1678b9433be96b1f82fd82872cdc85/src/driver/chip/flashchip), [XR872 P25QxxH](https://github.com/XradioTech/xradio-skylark-sdk/blob/16624d54180928ce0cad083345273caee232ece3/src/driver/chip/flashchip/flash_P25QXXH.c), [W25Q40CL](https://www.mouser.com/datasheet/2/949/w25q40cl_e_07282017-1489768.pdf) and [W25Q16JV](https://akizukidenshi.com/goodsaffix/w25q16jv.pdf#page=20). The last part's EF 40 15 is stored as 0x1540EF. Its protection entry in the XR806 SDK alone says nothing about erase speed. Neither a matching density nor the generic SDK row qualifies a part.

Range erase (0x04) waits for each operation and verifies the whole range. Legacy (0x02), raw (0x91) and compressed (0x97) downloads pre-erase each unit when its first data arrives. They use the uncompressed length, never the rounded-up sector end. A partial last sector is staged and its suffix restored. No separate range erase is needed. An interrupted transfer can leave the rest of the current block erased. A compressed packet can cover several blocks before one ACK.

WIP polling determines completion. The block poll ceiling is eight times the sector ceiling. At 40 MHz, 16 million two-byte status reads alone take at least 6.4 s. This is a guard against a stuck device, not a fixed delay or a calibrated timer. The [bus tests](xr_bus.c) exceed the normal sector poll limit, inject a stuck block, check for zero retries, and test mixed ranges, unknown IDs, skipped pages and preservation. The [packaged tests](rom/xr_smoke.py) check the actual opcodes and addresses, including a 65537-byte compressed download on full builds.

## SHA-256 via the crypto engine

Command `0x09` uses [one driver](../platforms/xr_sha.c) in all six builds. The CPU streams SPI data to the CE FIFO in 32-bit words and supplies the final SHA padding. The engine performs the hash. The SDKs agree on the ready flag, completion flag and two digest banks. MD0–4 start at offset `0x4c`, MD5–7 at `0xa0`. Copy the words in native byte order, as in the vendor mbedTLS wrappers.

| Target | SDK implementation | Digest consumer |
|---|---|---|
| XR806 | [hal_crypto.c](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/src/driver/chip/hal_crypto.c#L1553) | [sha256_alt.c](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/src/net/mbedtls-2.2.0/library/sha256_alt.c#L124) |
| XR809 | [hal_crypto.c](https://github.com/XradioTech/XR809SDK/blob/a3ec55fffe1678b9433be96b1f82fd82872cdc85/src/driver/chip/hal_crypto.c#L1823) | [sha256_alt.c](https://github.com/XradioTech/XR809SDK/blob/a3ec55fffe1678b9433be96b1f82fd82872cdc85/src/net/mbedtls-2.2.0/library/sha256_alt.c#L124) |
| XR872 | [hal_crypto.c](https://github.com/XradioTech/xradio-skylark-sdk/blob/16624d54180928ce0cad083345273caee232ece3/src/driver/chip/hal_crypto.c#L1712) | [sha256_alt.c](https://github.com/XradioTech/xradio-skylark-sdk/blob/16624d54180928ce0cad083345273caee232ece3/src/net/mbedtls-2.2.0/library/sha256_alt.c#L124) |

XR806 now selects DEVCLK while the module clock is gated and uses a divisor of 1, 2 or 3 to stay at or below 80 MHz. The [SDK clock setup](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/src/driver/chip/hal_crypto.c#L775-L801) targets 80 MHz. With the PLL off, and on XR809 and XR872, the stub uses undivided HFCLK. The driver follows the [SDK control and read sequence](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/src/driver/chip/hal_crypto.c#L397-L458), selecting the FIPS IV after enable and reading MD7 down to MD0.

Build 19 could send a successful 32-byte zero digest when the CE signalled completion with all eight registers zero. The model reproduces that response. It cannot determine what caused the zero hash reported on XR806. The driver now treats an all-zero result as a hardware failure. That case, a stalled FIFO, a failed SPI read and missing completion all return status 1 with no digest. The next request resets the CE. There is no software fallback.

## Offline regression cases

The [CPU tests](rom/xr_smoke.py) boot the six images on the supported pad configurations and exercise every advertised command across normal and supplemental runs. The CE model checks the exact padded input, including 55/56, 63/64/65 and 4096/4097-byte boundaries, and supplies reference digest words from Python hashlib. It also checks timeouts, zero output after completion and recovery within the same boot. The XR806 supplemental boot selects 6 Mbaud with a 192 MHz DEVCLK. Raw and compressed downloads are followed immediately by a hash of the written range. It cannot establish physical CE timing or throughput.

## What the ROM actually does

The [ROM tests](rom/xr_pins.py) execute the helpers on reference captures under Unicorn with modeled GPIO registers. The two XR872 captures agree. Addresses below are code offsets without the Thumb bit.

| Capture | SiP test routing helper | SPI0 pad helper | Drive setting |
|---|---|---|---|
| XR806 | `0x32BC` | `0x287A` | 2 |
| XR872 | `0x3F10` | `0x2E26` | 2 |
| XR872AT | `0x3EBC` | `0x2E12` | 2 |
| XR809 | No equivalent used | `0x2770` | 1 |

On bonded XR806 and XR872 the ROM enables `SIP_TEST_MAP` at `0x4000A044` with `0x429D0001`, routing PB2–7 to function 5 and PB8–13 to function 2. The disable path writes `0x429D0000` and releases PB2–13 to function 7. PB0/1 stay on UART0. Both XR872 jump paths can hand over without releasing that route. The stub clears it before claiming the pads. XR806 also preserves the independent PSRAM map bit.

| Package | SPI0 data, clock and select group | SPI0 CS0 | Pull-ups |
|---|---|---|---|
| SiP | PB10–13 function 3 | PB12 | CS, PB8/9 |
| External | PB4–7 function 2 | PB6 | CS, PB2/3 |

The XR809 ROM pulls up both possible SiP WP/HOLD pairs. The v1 stub selects PB8/9 or PB14/15 using the package indication. The XR809 tests include both settings. The UART and clock setup differs across v1, v2 and v3.

**FLASHC CS1 is specific to the v3 evidence.** On XR806, [PB12 function 2](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/include/driver/chip/hal_gpio.h#L497-L522) is FLASH_CS1. The [controller header](https://github.com/openshwprojects/OpenXR806/blob/3113bbb32f8378206f52d72406aa123a1368bfec/include/driver/chip/hal_flashctrl.h#L225-L240) places output selection at `0x4000B004[16:15]`, with value 1 routing flash to CS1. PB12 function 3 is SPI0 CS0.

On XR872 the [v2 GPIO header](https://github.com/XradioTech/xradio-skylark-sdk/blob/16624d54180928ce0cad083345273caee232ece3/include/driver/chip/hal_gpio.h#L419-L440) names PB6 function 5 and PB12 function 2 FLASH_CS. The [v2 controller header](https://github.com/XradioTech/xradio-skylark-sdk/blob/16624d54180928ce0cad083345273caee232ece3/include/driver/chip/hal_flashctrl.h#L531-L566) describes memory selection at bit 4 of the common register and polarity at bit 8 of the next register. Neither establishes a v3 output selector. No v3 selector write was carried across. The stubs exercise SPI0 CS0 on all three chips.

## What still needs a board

The ROM explains why the first transfer can need a pinmux change. It does not establish that every transaction must reset SPI or rewrite the pads. The v2 transfer routine uses BC = TX + RX, TC = BCC = TX and checks error bits 8–11. The shared driver uses these counts, preloads the header, resets FIFOs, bounds polling, checks write enable, waits for completion and stops on a controller fault. A failed mutation is never retried automatically.

The [XR806 writer tests](xr_bus.c) count one setup for erase and 16 for page operations on a standalone 4 KiB write. Build 19 needed 49 setups and 8 KiB of readback for a nonblank sector. The writer now waits for erase completion and verifies each final page once. It reads back programmed pages before reopening SPI and checks skipped all-FF pages for erased contents. Standalone erases still check the entire erased range. The tests inject a lost program, dirty skipped page and read errors on both paths.

For raw XMODEM, record elapsed time from the write command through final ACK, time to the first `C`, and subsequent hash time separately. An earlier XR806 stub issued erases before `C`. This writer starts erasing as data arrives. For a full 2 MiB EF 40 15 write from zero with 1 KiB raw packets, expect 32 erases. Compare the final CRC byte to ACK delay on packets 1, 65, 129 and so on with that of other packets. The 4 KiB fallback has 512 erases on packets 1, 5, 9 and so on. The [public host timer](https://github.com/openshwprojects/BK7231GUIFlashTool/blob/e73f0d02ec8c507c05b66a4525dda022b3bdaf9f/BK7231Flasher/Flashers/ECRBaseFlasher.cs#L505-L545) wraps the send call and stops before hashing.

XR872 and XR809 initialise once. XR806 conservatively reopens SPI for each high-level operation, keeping related commands together. Compare with the one-time setup build on the same board.

```sh
make PLATFORM=XR806 BUILD_DIR=build/keep-open/XR806 CLIFLAGS=-DXR_SPI_KEEP_OPEN all
```

1. After a cold ROM handoff, record package bits, test map, PB modes and SPI status before and after repeated JEDEC and CRC reads. Compare with an independent backup. Check CS0, clock and the first failing transfer on a logic analyser.
2. Compare the 32-byte result of command `0x09` with a host SHA-256 of the same known flash range. Include 55, 56, 64 and 4097 bytes and a full-image read. Repeat after a baud change. Check ACK latency, especially during a sector rewrite. Compare the two XR806 builds without changing the flash contents.
3. Only on backed-up scratch space, compare 257-byte, 65535-byte, 65536-byte and 65537-byte writes through legacy, raw and compressed paths. Power cycle before independent readback and compare the entire surrounding sectors. Stop if the ID or capacity is inconsistent.

The exact 32 KiB DEFLATE boundary regression is reproduced in [common_stream.py](common_stream.py). Its correction removes a software failure. The cause of the originally reported physical corruption remains open.
