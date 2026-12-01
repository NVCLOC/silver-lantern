# Silver Lantern alpha -- standalone ARM executable for offline emulation. GPLv2.
# Run through WSL/Linux. This builds a normal ARM ELF, not a firmware image and not a
# payload: nothing here is flashed or loaded by Canon code.
#
#   make            armv5te soft-float static ELF (newlib rdimon, qemu-arm user mode)
#   make host       the same sources for the host, for byte-for-byte comparison
#   make run-arm    run the ARM ELF under qemu-arm user mode
#   make check      build both, run both, compare every produced artifact
#   make gate       ELF, relocation, stack and memory-attribution gates on the ARM ELF
#   make controls   negative controls: each gate must reject its mutant
#   make clean

BUILD    ?= build
HOSTBUILD ?= build-host
CC        ?= cc
CROSS     ?= arm-none-eabi-
CFLAGS    ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CR2       ?=

RUNTIME := ../runtime
GUI     := ../gui
ENGINE  := ../engine/src
INPUT   := ../payload/text
CPPFLAGS := -I. -I$(RUNTIME) -I$(GUI) -I$(ENGINE) -I../engine -I$(INPUT)
vpath %.c . $(RUNTIME) $(GUI) $(ENGINE) $(INPUT)

# The link set, grouped by what the code is.  tools/arm_alpha_build.py parses these three
# lists to attribute every linked byte, so the size report can separate the memory the
# emulated platform carries from the memory the portable runtime needs.  Adding a source
# file means adding it to exactly one list.
#   PORTABLE  camera-side code: runtime, 30D adapter, MPU key decoder, GUI, engine
#   EMULATED  the SIMULATED platform bodies: emulated 30D services and simulated storage
#   APP       this executable's harness (stdio artifacts and acceptance gates)
PORTABLE := sl_runtime.c sl_cr2src.c sl_30d.c sl_input.c \
            sl_gui_model.c sl_gui_render.c \
            jpeg.c film.c color.c grain.c profile_io.c config.c raw_dev.c \
            cr2_decode.c cr2_meta.c lj92.c image.c
EMULATED := sl_simpf.c sl_30d_emu.c
APP      := sl_alpha.c
SRC      := $(APP) $(PORTABLE) $(EMULATED)

OBJ      := $(addprefix $(BUILD)/,$(SRC:.c=.o))
HOST_OBJ := $(addprefix $(HOSTBUILD)/,$(SRC:.c=.o))
DEP := $(RUNTIME)/sl_contract.h $(RUNTIME)/sl_runtime.h $(RUNTIME)/sl_cr2src.h \
       $(RUNTIME)/sl_simpf.h $(RUNTIME)/sl_30d.h $(RUNTIME)/sl_30d_emu.h \
       $(GUI)/sl_gui.h $(INPUT)/sl_input.h

ARM_FLAGS  := -march=armv5te -marm -mfloat-abi=soft -ffunction-sections -fdata-sections -fstack-usage
ARM_CFLAGS := $(ARM_FLAGS) $(CFLAGS) -fno-pie
ARM_LDFLAGS := --specs=rdimon.specs -no-pie -Wl,--gc-sections -Wl,--build-id=none \
               -Wl,-Map=$(BUILD)/sl_alpha.map

all: arm

$(BUILD) $(HOSTBUILD):
	mkdir -p $@

$(BUILD)/%.o: %.c $(DEP) | $(BUILD)
	$(CROSS)gcc $(ARM_CFLAGS) $(CPPFLAGS) $(SL_INPUT_SYM) -frandom-seed=$(@F) -c -o $@ $<

$(HOSTBUILD)/%.o: %.c $(DEP) | $(HOSTBUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SL_INPUT_SYM) -frandom-seed=$(@F) -c -o $@ $<

# Both platform bodies implement sl_input_event(); give each its own name so one binary can
# hold both and sl_alpha.c can forward to the active platform (see sl_alpha.c).
$(BUILD)/sl_30d.o $(HOSTBUILD)/sl_30d.o:       SL_INPUT_SYM := -Dsl_input_event=sl_30d_input_event
$(BUILD)/sl_simpf.o $(HOSTBUILD)/sl_simpf.o:   SL_INPUT_SYM := -Dsl_input_event=sl_simpf_input_event

arm: $(BUILD)/sl_alpha.elf

$(BUILD)/sl_alpha.elf: $(OBJ)
	$(CROSS)gcc $(ARM_FLAGS) $(ARM_LDFLAGS) -o $@ $(OBJ) -lm
	@echo "  built $@"

host: $(HOSTBUILD)/sl_alpha_host

$(HOSTBUILD)/sl_alpha_host: $(HOST_OBJ)
	$(CC) $(CFLAGS) -o $@ $(HOST_OBJ) -lm
	@echo "  built $@"

stage:
	rm -rf $(BUILD)/run_arm $(HOSTBUILD)/run_host
	mkdir -p $(BUILD)/run_arm $(HOSTBUILD)/run_host
	cp ../engine/profiles/*.film $(BUILD)/run_arm/
	cp ../engine/profiles/*.film $(HOSTBUILD)/run_host/

run-arm: arm stage
	qemu-arm -cpu arm926 $(BUILD)/sl_alpha.elf $(BUILD)/run_arm $(CR2)

run-host: host stage
	./$(HOSTBUILD)/sl_alpha_host $(HOSTBUILD)/run_host $(CR2)

check:
	$(MAKE) --no-print-directory arm BUILD=$(BUILD)
	$(MAKE) --no-print-directory host HOSTBUILD=$(HOSTBUILD)
	$(MAKE) --no-print-directory stage BUILD=$(BUILD) HOSTBUILD=$(HOSTBUILD)
	qemu-arm -cpu arm926 $(BUILD)/sl_alpha.elf $(BUILD)/run_arm $(CR2)
	./$(HOSTBUILD)/sl_alpha_host $(HOSTBUILD)/run_host $(CR2)
	@set -e; for f in ALPHA_CHART.JPG ALPHA_30D_LCD.PPM ALPHA_SIMULATED_LCD.PPM $(if $(CR2),ALPHA_RAW.JPG); do \
	  cmp "$(BUILD)/run_arm/$$f" "$(HOSTBUILD)/run_host/$$f"; \
	  printf '  ARM == host: %s %s\n' "$$f" "$$(sha256sum < "$(BUILD)/run_arm/$$f" | cut -c1-16)"; \
	done

gate: arm
	python3 ../tools/arm_alpha_build.py --gate-only --build-dir $(BUILD)

controls: arm host
	python3 ../tools/arm_alpha_build.py --controls --build-dir $(BUILD) --host-build-dir $(HOSTBUILD)

clean:
	rm -rf $(BUILD) $(HOSTBUILD)

.PHONY: all arm host stage run-arm run-host check gate controls clean
