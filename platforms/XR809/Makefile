CROSS_COMPILE ?= arm-none-eabi-

ARCH_FLAGS := -mcpu=cortex-m3 -mthumb -mlittle-endian
CFLAGS := $(ARCH_FLAGS) -std=gnu11 -Os -flto -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -fno-strict-aliasing
LDFLAGS := $(ARCH_FLAGS) -flto -nostdlib -Wl,--gc-sections -Wl,-Tplatforms/$(PLATFORM)/stub.ld -Wl,-Map=$(BUILD_DIR)/$(PLATFORM)_stub.map

SRCS_C += platforms/XR809/xr809_hal.c platforms/xr_spi.c platforms/xr_start.c platforms/xr_sha.c

$(FINAL): $(BIN)
	@echo "Producing stub $(FINAL)"
	@gzip -nc $< > $@
