CROSS_COMPILE ?= riscv64-unknown-elf-
TOOLCHAIN ?= ~/riscv/bin/

CFLAGS := -flto -mcmodel=medlow -msmall-data-limit=8 -mabi=ilp32f -march=rv32imafcb -Os -std=gnu2x -ffunction-sections -fdata-sections -nostartfiles -nostdlib -ffreestanding -DMINIZ_USE_UNALIGNED_LOADS_AND_STORES=1
LDFLAGS := -flto -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mabi=ilp32f -march=rv32imafcb -Wl,--gc-sections -Wl,-Tplatforms/$(PLATFORM)/stub.ld -Wl,-Map=$(BUILD_DIR)/$(PLATFORM)_stub.map -nostartfiles -nostdlib -ffreestanding -mno-save-restore

SRCS_C += platforms/GD32VW553/gd32vw553_hal.c
SRCS_C += platforms/GD32VW553/gd32vw553_uart.c
SRCS_C += platforms/GD32VW553/gd32vw553_flash.c
SRCS_S += platforms/GD32VW553/gd32vw553_start.S

$(FINAL): $(BIN)
	@echo "Producing stub $(FINAL)"
	@gzip -k $(BIN)
	@mv $(BIN).gz $(FINAL)
