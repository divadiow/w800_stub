CROSS_COMPILE ?= arm-none-eabi-

CFLAGS := -mcpu=cortex-m33 -mthumb -flto -Os -std=gnu2x -ffreestanding -mlittle-endian -fno-strict-aliasing -DPLATFORM_PROVIDES_LIBC
LDFLAGS := -nostartfiles -mcpu=cortex-m33 -mthumb -flto -Wl,--gc-sections -Wl,-Tplatforms/$(PLATFORM)/stub.ld -Wl,-Map=$(BUILD_DIR)/$(PLATFORM)_stub.map -Wl,--cref

SRCS_C += platforms/XR806/xr806_hal.c platforms/xr_spi.c platforms/xr_start.c platforms/xr_sha.c

$(FINAL): $(BIN)
	@echo "Producing stub $(FINAL)"
	@gzip -nc $< > $@
