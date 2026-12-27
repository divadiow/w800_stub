PLATFORM  ?= W800
BUILD_DIR := build/$(PLATFORM)
ELF       := $(BUILD_DIR)/$(PLATFORM)_stub.elf
ASM_OUT   := $(BUILD_DIR)/$(PLATFORM)_stub.asm
BIN       := $(BUILD_DIR)/$(PLATFORM)_stub_code.bin
FINAL     := $(BUILD_DIR)/$(PLATFORM)_Stub.bin

ifeq ($(strip $(PLATFORM)),)
$(error "Platform is not selected, you must run: make PLATFORM=<name>" )
endif

ifneq ($(wildcard platforms/$(PLATFORM)/Makefile),)
include platforms/$(PLATFORM)/Makefile
else
$(error No makefile found for platform '$(PLATFORM)')
endif

CC := $(TOOLCHAIN)$(CROSS_COMPILE)gcc
OBJCOPY := $(TOOLCHAIN)$(CROSS_COMPILE)objcopy
OBJDUMP := $(TOOLCHAIN)$(CROSS_COMPILE)objdump
SIZE := $(TOOLCHAIN)$(CROSS_COMPILE)size
PYTHON ?= python3
HOST_CC ?= gcc

CLIFLAGS ?=

MINIZ_FLAGS := -DMINIZ_NO_MALLOC -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -DNDEBUG
SHARED_FLAGS += -Isrc -Ithird_party -Ithird_party/miniz -Iplatforms/$(PLATFORM) $(MINIZ_FLAGS) -DPLATFORM_$(PLATFORM)=1
CFLAGS += $(SHARED_FLAGS) $(CLIFLAGS)
LDFLAGS += $(SHARED_FLAGS) -Wl,--print-memory-usage

SRCS_C += src/flasher_stub.c
SRCS_C += src/stub_miniz.c
SRCS_C += src/libc.c
SRCS_C += third_party/miniz/miniz_tdef.c
SRCS_C += third_party/miniz/miniz_tinfl.c
SRCS_C += platforms/hal_generic.c

OBJS := $(SRCS_S:%.S=$(BUILD_DIR)/%.o)
OBJS += $(SRCS_C:%.c=$(BUILD_DIR)/%.o)

all: $(FINAL)

.DELETE_ON_ERROR:

$(BUILD_DIR):
	@mkdir -p $@

# Track configuration changes even when switching variants in a single tree.
$(BUILD_DIR)/flags: export STUB_FLAGS := $(CC) $(CFLAGS) $(LDFLAGS) $(SRCS_C) $(SRCS_S)
$(BUILD_DIR)/flags: FORCE | $(BUILD_DIR)
	@printf '%s\n' "$$STUB_FLAGS" > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv -f $@.tmp $@

$(OBJS): $(BUILD_DIR)/flags $(MAKEFILE_LIST) | prebuild
-include $(OBJS:.o=.d)

$(BUILD_DIR)/%.o : %.c | $(BUILD_DIR)
	@mkdir -p $(dir $@)
	@echo "build $<"
	@$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o : %.S | $(BUILD_DIR)
	@mkdir -p $(dir $@)
	@echo "build $<"
	@$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(ELF): $(OBJS) platforms/$(PLATFORM)/stub.ld $(filter %.o %.a,$(LDFLAGS))
	@echo "link $@"
	@$(CC) $(LDFLAGS) $(OBJS) -o $@
	@$(SIZE) $@
	-@$(OBJDUMP) -d $@ > $(ASM_OUT)

$(BIN): $(ELF)
	@$(OBJCOPY) -O binary $< $@

clean:
	rm -rf build

.PHONY: all clean FORCE prebuild
