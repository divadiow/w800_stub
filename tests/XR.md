# XR806, XR809 and XR872

## Loader handoff

| Target | Load decompressed bytes at | Thumb entry | SHA-256 | Silicon eFuse |
|---|---|---|---|---|
| XR806 v3 | `0x00201000` | `0x00201001` | V3 ROM | 128-byte register mirror |
| XR809 v1 | `0x00010000` | `0x00010101` | Guarded V1 ROM | Unadvertised |
| XR872 v2 | `0x00201000` | `0x00201001` | Unadvertised | Unadvertised |

XR809 starts with a 256-byte vector table. Its first two words are `0x50000` and `0x10101`. On XR872 keep the upload clear of the ROM staging buffer at `0x00200000` and use 1024-byte chunks. Retain the UART speed negotiated with the ROM and switch to the custom A5/5A protocol after the jump. An XR809 host expecting the stock loader's 55/OK exchange needs a separate custom-stub path. This repository does not change the host flasher.

All three use SPI0 in SRAM with no XIP. They support product ID, JEDEC ID, CRC32, legacy and raw XMODEM transfers, sector and chip erase, baud changes, and the common memory and capability commands. Full builds also support compressed reads and writes. Flash OTP support depends on the JEDEC table. RUN is unadvertised. No verified XR872 ROM digest contract or portable XR809/XR872 silicon eFuse reader was established here. XR809 checks the captured ROM code range before using its digest ABI. An unknown revision fails that command.

## Offline regression cases

The [native UART and GPIO tests](xr_extra.c) run all 36 chip-specific C definitions. A failed attempt to select the XR809 UART divisor latch used to write to the transmit and interrupt registers and report success. The v1 code now rejects an occupied UART or a failed latch before writing the divisor. The tests check the old line and halt registers, queued data and interrupt state.

The [CPU tests](rom/xr_smoke.py) start both compiled variants on each supported pad configuration. The first run uses a simulated 2 MiB flash with a known OTP layout. A supplemental run uses a 512 KiB array, rejects unsupported OTP, compares all bytes before erasure and verifies a complete chip erase. The supplemental runs also check an unknown XR809 ROM, XR806 PSRAM routing and the XR872 921600 baud plan. Together the runs issue each advertised command, including the jump to a simulator stop address. No downloaded payload is executed.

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

XR872 and XR809 initialise once. XR806 conservatively reopens SPI for each high-level operation, keeping related commands together. Compare with the one-time setup build on the same board.

```sh
make PLATFORM=XR806 BUILD_DIR=build/keep-open/XR806 CLIFLAGS=-DXR_SPI_KEEP_OPEN all
```

1. After a cold ROM handoff, record package bits, test map, PB modes and SPI status before and after repeated JEDEC and CRC reads. Compare with an independent backup. Check CS0, clock and the first failing transfer on a logic analyser.
2. Repeat at the negotiated speed and after a baud change. Check ACK latency, especially during a sector rewrite. Compare the two XR806 builds without changing the flash contents.
3. Only on backed-up scratch space, compare 257-byte and 32769-byte writes through legacy, raw and compressed paths. Power cycle before independent readback and compare the entire surrounding sectors. Stop if the ID or capacity is inconsistent.

The exact 32 KiB DEFLATE boundary regression is reproduced in [common_stream.py](common_stream.py). Its correction removes a software failure. The cause of the originally reported physical corruption remains open.
