# Silver Lantern freestanding ARM runtime (offline verification image). GPLv2.
#
#   make            armv5te soft-float freestanding ELF: no crt0, no libc, no libm,
#                   no semihosting.  Target support is arm_alpha/freestanding/ft_*.c.
#   make host       the same product, platform and entry for the host reference run
#   make check      build both, run qemu-arm and host, require identical output bytes
#   make clean
#
# The authoritative driver is tools/freestanding_check.py (two builds, ELF/closure/memory/
# stack/reproducibility gates, run comparison, records).  This Makefile only builds and runs.

BUILD     ?= build-freestanding
HOSTBUILD ?= build-freestanding-host
CC        ?= cc
CROSS     ?= arm-none-eabi-
CFLAGS    ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
QEMU      ?= qemu-arm

RUNTIME := ../../runtime
GUI     := ../../gui
ENGINE  := ../../engine/src
ENGINEH := ../../engine
INPUT   := ../../payload/text

PORTABLE := sl_coexist.c sl_runtime.c sl_cr2src.c sl_denoise_stream.c            \
            sl_30d.c sl_30d_pixel.c sl_fio.c sl_store.c sl_input_30d.c sl_input.c \
            sl_gui_model.c sl_gui_render.c sl_gui_display.c sl_gui_d30.c         \
            jpeg.c film.c color.c grain.c profile_io.c config.c                  \
            raw_dev.c cr2_decode.c cr2_meta.c lj92.c image.c
# Storage is not simulated in this image: no CF volume and no FIO service.  Unsupported
# features stay disabled (see docs/FREESTANDING_RUNTIME.md).
EMULATED := sl_30d_emu.c sl_gui_coexist.c
SUPPORT  := ft_libc.c ft_console.c ft_entry.c
MATH     := ft_math.c

PRODUCT_DEFINES := -DSL_ENGINE_NO_HOST_IO
CPPFLAGS := $(PRODUCT_DEFINES) -I. -I$(RUNTIME) -I$(GUI) -I$(ENGINE) -I$(ENGINEH) -I$(INPUT)
vpath %.c . $(RUNTIME) $(GUI) $(ENGINE) $(INPUT)

DEP := $(RUNTIME)/sl_contract.h $(RUNTIME)/sl_coexist.h $(RUNTIME)/sl_runtime.h \
       $(RUNTIME)/sl_30d.h $(RUNTIME)/sl_30d_emu.h $(RUNTIME)/sl_30d_memmap.h \
       $(RUNTIME)/sl_fio.h $(RUNTIME)/sl_store.h $(RUNTIME)/sl_input_30d.h \
       $(RUNTIME)/sl_cr2src.h $(RUNTIME)/sl_denoise_stream.h \
       $(RUNTIME)/sl_30d_pixel.h $(RUNTIME)/sl_gui_d30.h \
       $(GUI)/sl_gui.h $(GUI)/sl_gui_display.h $(GUI)/sl_gui_coexist.h \
       $(ENGINE)/film.h $(ENGINE)/color.h $(ENGINE)/fixed.h $(INPUT)/sl_input.h

ARM_CFLAGS := -march=armv5te -marm -mfloat-abi=soft -ffreestanding -fno-builtin -fno-pie \
              -ffunction-sections -fdata-sections -fstack-usage $(CFLAGS)
ARM_LDFLAGS := -nostdlib -nostartfiles -no-pie -Wl,-T,link.ld -Wl,--gc-sections \
               -Wl,--build-id=none -Wl,-Map=$(BUILD)/sl_rt_ft.map
HOST_CFLAGS := $(CFLAGS) -ffreestanding -fno-builtin -fno-pie -DSL_FT_HOST

ARM_SRC  := $(PORTABLE) $(EMULATED) $(SUPPORT) $(MATH)
HOST_SRC := $(PORTABLE) $(EMULATED) $(SUPPORT)
ARM_OBJ  := $(addprefix $(BUILD)/,start.o $(ARM_SRC:.c=.o))
HOST_OBJ := $(addprefix $(HOSTBUILD)/,ft_host.o $(HOST_SRC:.c=.o))

all: arm

# Match the ARM alpha's code-size settings for the slice proposal.
$(BUILD)/sl_runtime.o $(BUILD)/sl_cr2src.o: ARM_CFLAGS += -Os
$(BUILD)/sl_runtime.o $(BUILD)/sl_cr2src.o: Makefile

arm: $(BUILD)/sl_rt_ft.elf

$(BUILD) $(HOSTBUILD):
	mkdir -p $@

$(BUILD)/start.o: start.S | $(BUILD)
	$(CROSS)gcc $(ARM_CFLAGS) -c -o $@ $<

$(BUILD)/%.o: %.c $(DEP) ft_support.h | $(BUILD)
	$(CROSS)gcc $(ARM_CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -c -o $@ $<

$(BUILD)/sl_rt_ft.elf: $(ARM_OBJ)
	$(CROSS)gcc $(ARM_CFLAGS) $(ARM_LDFLAGS) -o $@ $(ARM_OBJ) -lgcc
	@echo "  built $@"

host: $(HOSTBUILD)/sl_rt_ft_host

$(HOSTBUILD)/%.o: %.c $(DEP) ft_support.h | $(HOSTBUILD)
	$(CC) $(HOST_CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(HOSTBUILD)/sl_rt_ft_host: $(HOST_OBJ)
	$(CC) $(HOST_CFLAGS) -no-pie -o $@ $(HOST_OBJ) -lm
	@echo "  built $@"

run-arm: arm
	$(QEMU) -cpu arm926 $(BUILD)/sl_rt_ft.elf > $(BUILD)/run.txt
	@echo "  qemu-arm exit 0; transcript $(BUILD)/run.txt"

run-host: host
	./$(HOSTBUILD)/sl_rt_ft_host > $(HOSTBUILD)/run.txt
	@echo "  host exit 0; transcript $(HOSTBUILD)/run.txt"

check: arm host
	$(QEMU) -cpu arm926 $(BUILD)/sl_rt_ft.elf > $(BUILD)/run.txt
	./$(HOSTBUILD)/sl_rt_ft_host > $(HOSTBUILD)/run.txt
	cmp $(BUILD)/run.txt $(HOSTBUILD)/run.txt
	@echo "  ARM freestanding == host reference: transcript and LCD frame identical"

clean:
	rm -rf $(BUILD) $(HOSTBUILD)

.PHONY: all arm host run-arm run-host check clean
