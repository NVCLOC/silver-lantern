# Silver Lantern integrated alpha -- the one offline executable of the embedded application. GPLv2.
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
# Product profile (docs/EMBEDDED_ARCHITECTURE.md, section 4): the frozen engine compiles out
# its host FILE and host-heap output modes, so the product closure needs neither stdio nor a
# host allocator.  The desktop engine (engine/Makefile, host_alpha) does not define it.
PRODUCT_DEFINES := -DSL_ENGINE_NO_HOST_IO
CPPFLAGS := $(PRODUCT_DEFINES) -I. -I$(RUNTIME) -I$(GUI) -I$(ENGINE) -I../engine -I$(INPUT)
vpath %.c . $(RUNTIME) $(GUI) $(ENGINE) $(INPUT)

# The link set, grouped by what the code is (docs/EMBEDDED_ARCHITECTURE.md).
# tools/arm_alpha_build.py parses these three lists to attribute every linked byte and to
# compute the product's own dependency closure, so emulator memory and harness I/O are never
# mistaken for product requirements.  Adding a source file means adding it to exactly one list.
#   PORTABLE  the product: coexistence policy, runtime, 30D adapter with its file adapter and
#             storage arbiter, key decoders, GUI, engine.  What a camera build would link.
#   EMULATED  SIMULATED services and Canon-side model: 30D services, CF volume, stock menu.
#   APP       this executable's harness: plays Canon's tasks, checks the gates, writes files.
PORTABLE := sl_coexist.c sl_runtime.c sl_cr2src.c sl_denoise_stream.c             sl_30d.c sl_fio.c sl_store.c sl_input_30d.c sl_input.c             sl_gui_model.c sl_gui_render.c sl_gui_display.c             jpeg.c film.c color.c grain.c profile_io.c config.c raw_dev.c             cr2_decode.c cr2_meta.c lj92.c image.c
EMULATED := sl_30d_emu.c sl_cf_emu.c sl_gui_coexist.c
APP      := sl_alpha.c
SRC      := $(APP) $(PORTABLE) $(EMULATED)

OBJ      := $(addprefix $(BUILD)/,$(SRC:.c=.o))
HOST_OBJ := $(addprefix $(HOSTBUILD)/,$(SRC:.c=.o))
DEP := $(RUNTIME)/sl_contract.h $(RUNTIME)/sl_runtime.h $(RUNTIME)/sl_cr2src.h        $(RUNTIME)/sl_coexist.h $(RUNTIME)/sl_denoise_stream.h $(RUNTIME)/sl_30d.h        $(RUNTIME)/sl_fio.h $(RUNTIME)/sl_store.h $(RUNTIME)/sl_input_30d.h        $(RUNTIME)/sl_30d_emu.h $(RUNTIME)/sl_cf_emu.h        $(GUI)/sl_gui.h $(GUI)/sl_gui_display.h $(GUI)/sl_gui_coexist.h $(INPUT)/sl_input.h

ARM_FLAGS  := -march=armv5te -marm -mfloat-abi=soft -ffunction-sections -fdata-sections -fstack-usage
# Extra flags for analysis builds only (tools/resource_report.py uses -fno-inline so the
# call graph follows source boundaries). Empty for the production image.
ARM_ANALYSIS ?=
ARM_CFLAGS := $(ARM_FLAGS) $(ARM_ANALYSIS) $(CFLAGS) -fno-pie
ARM_LDFLAGS := --specs=rdimon.specs -no-pie -Wl,--gc-sections -Wl,--build-id=none \
               -Wl,-Map=$(BUILD)/sl_alpha.map

all: arm

$(BUILD) $(HOSTBUILD):
	mkdir -p $@

$(BUILD)/%.o: %.c $(DEP) | $(BUILD)
	$(CROSS)gcc $(ARM_CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -c -o $@ $<

$(HOSTBUILD)/%.o: %.c $(DEP) | $(HOSTBUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -c -o $@ $<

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
	@set -e; for f in ALPHA_CHART.JPG ALPHA_30D_LCD.PPM $(if $(CR2),ALPHA_RAW.JPG); do \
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
