CROSS_COMPILE ?= arm-none-eabi-

XR872_FLAGS := -mcpu=cortex-m4 -mthumb -mlittle-endian -flto -ffreestanding
CFLAGS := $(XR872_FLAGS) -Os -std=gnu2x -fno-strict-aliasing -ffunction-sections -fdata-sections
LDFLAGS := $(XR872_FLAGS) -nostartfiles -Wl,--gc-sections -Wl,-Tplatforms/$(PLATFORM)/stub.ld -Wl,-Map=$(BUILD_DIR)/$(PLATFORM)_stub.map -Wl,--cref

SRCS_C += platforms/XR872/xr872_hal.c platforms/xr_spi.c platforms/xr_start.c platforms/xr_sha.c

$(FINAL): $(BIN)
	@echo "Producing stub $(FINAL)"
	@gzip -n -c $< > $@
