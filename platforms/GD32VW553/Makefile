CROSS_COMPILE ?= riscv64-unknown-elf-
TOOLCHAIN ?= ~/riscv/bin/

CFLAGS := -flto -mcmodel=medlow -mabi=ilp32 -march=rv32imcb_zicsr -Os -std=gnu2x -ffunction-sections -fdata-sections -nostartfiles -nostdlib -ffreestanding
LDFLAGS := -flto -mcmodel=medlow -mabi=ilp32 -march=rv32imcb_zicsr -Wl,--gc-sections -Wl,-Tplatforms/$(PLATFORM)/stub.ld -Wl,-Map=$(BUILD_DIR)/$(PLATFORM)_stub.map -nostartfiles -nostdlib -ffreestanding

SRCS_C += platforms/GD32VW553/gd32vw553_hal.c

$(FINAL): $(BIN)
	@echo "Producing stub $(FINAL)"
	@gzip -k $(BIN)
	@mv $(BIN).gz $(FINAL)
