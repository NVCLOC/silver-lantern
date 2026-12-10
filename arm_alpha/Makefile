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
#   make accept     the independent acceptance suite (host) over the same product objects
#   make accept-arm run the same suite from an armv5te ELF under qemu-arm
#   make accept-check  both, with identical transcripts required
#   make accept-controls  behavioural controls: the suite must reject each mutant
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
# mistaken for product requirements.  Adding a source file means adding it to exactly one of
# these lists.  (The separate ACCEPT application below is not linked into the image.)
#   PORTABLE  the product: coexistence policy, runtime, 30D adapter with its file adapter and
#             storage arbiter, key decoders, GUI, engine.  What a camera build would link.
#   EMULATED  SIMULATED services and Canon-side model: 30D services, CF volume, stock menu.
#   APP       this executable's harness: plays Canon's tasks, checks the gates, writes files.
PORTABLE := sl_coexist.c sl_runtime.c sl_cr2src.c sl_denoise_stream.c             sl_30d.c sl_30d_pixel.c sl_fio.c sl_store.c sl_input_30d.c sl_input.c             sl_gui_model.c sl_gui_render.c sl_gui_display.c sl_gui_d30.c             jpeg.c film.c color.c grain.c profile_io.c config.c raw_dev.c             cr2_decode.c cr2_meta.c lj92.c image.c
EMULATED := sl_30d_emu.c sl_cf_emu.c sl_gui_coexist.c
APP      := sl_alpha.c
SRC      := $(APP) $(PORTABLE) $(EMULATED)

# The independent acceptance suite is a second application over the same PORTABLE and
# EMULATED objects. It is not part of the alpha image: it adds no runtime, platform or
# product behaviour, and the image's link set and gates are unchanged. Its source list is
# separate so that the build script's group map still describes sl_alpha.elf only.
ACCEPT   := accept_minimal.c
LIB_SRC  := $(PORTABLE) $(EMULATED)

# The acceptance suite's own object lives outside the image's build directories: the build
# driver requires every object in $(BUILD) to belong to the sl_alpha.elf link set, and the
# suite is deliberately not part of that image.
ACCEPTBUILD  ?= $(BUILD)-accept
ACCEPTHOST   ?= $(HOSTBUILD)-accept

OBJ      := $(addprefix $(BUILD)/,$(SRC:.c=.o))
HOST_OBJ := $(addprefix $(HOSTBUILD)/,$(SRC:.c=.o))
LIB_OBJ  := $(addprefix $(BUILD)/,$(LIB_SRC:.c=.o))
HOST_LIB_OBJ := $(addprefix $(HOSTBUILD)/,$(LIB_SRC:.c=.o))
ACCEPT_OBJ   := $(ACCEPTHOST)/$(ACCEPT:.c=.o)
ARM_ACCEPT_OBJ := $(ACCEPTBUILD)/$(ACCEPT:.c=.o)
DEP := $(RUNTIME)/sl_contract.h $(RUNTIME)/sl_runtime.h $(RUNTIME)/sl_cr2src.h        $(RUNTIME)/sl_coexist.h $(RUNTIME)/sl_denoise_stream.h $(RUNTIME)/sl_30d.h        $(RUNTIME)/sl_fio.h $(RUNTIME)/sl_store.h $(RUNTIME)/sl_input_30d.h        $(RUNTIME)/sl_30d_pixel.h $(RUNTIME)/sl_30d_emu.h $(RUNTIME)/sl_cf_emu.h $(RUNTIME)/sl_gui_d30.h        $(GUI)/sl_gui.h $(GUI)/sl_gui_display.h $(GUI)/sl_gui_coexist.h $(INPUT)/sl_input.h $(INPUT)/sl_menu.h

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
	$(CROSS)gcc $(ARM_CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -MMD -MP -c -o $@ $<

# JPEG 4:2:2 added code to the shared implementation. Keep the alpha text ceiling.
$(BUILD)/jpeg.o: ARM_CFLAGS += -Os

$(HOSTBUILD)/%.o: %.c $(DEP) | $(HOSTBUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -MMD -MP -c -o $@ $<

# Header dependencies (engine headers are not in $(DEP)); -MMD does not change any object.
-include $(wildcard $(BUILD)/*.d $(HOSTBUILD)/*.d $(ACCEPTBUILD)/*.d $(ACCEPTHOST)/*.d)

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

# ---- independent acceptance suite (accept_minimal.c) ------------------------------------
# Same product and emulator objects as sl_alpha.elf. The suite is a separate executable
# because it must judge the alpha with its own oracle, not with the alpha's own checks.

accept: $(ACCEPTHOST)/accept_minimal
	./$(ACCEPTHOST)/accept_minimal

$(ACCEPTHOST) $(ACCEPTBUILD):
	mkdir -p $@

$(ACCEPTHOST)/accept_minimal.o: accept_minimal.c $(DEP) | $(ACCEPTHOST)
	$(CC) $(CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -MMD -MP -c -o $@ $<

$(ACCEPTBUILD)/accept_minimal.o: accept_minimal.c $(DEP) | $(ACCEPTBUILD)
	$(CROSS)gcc $(ARM_CFLAGS) $(CPPFLAGS) -frandom-seed=$(@F) -MMD -MP -c -o $@ $<

$(ACCEPTHOST)/accept_minimal: $(ACCEPT_OBJ) $(HOST_LIB_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ -lm
	@echo "  built $@"

accept-arm: $(ACCEPTBUILD)/accept_minimal.elf

$(ACCEPTBUILD)/accept_minimal.elf: $(ARM_ACCEPT_OBJ) $(LIB_OBJ)
	$(CROSS)gcc $(ARM_FLAGS) --specs=rdimon.specs -no-pie -Wl,--gc-sections \
	    -Wl,--build-id=none -o $@ $^ -lm
	@echo "  built $@"

accept-check: $(ACCEPTHOST)/accept_minimal $(ACCEPTBUILD)/accept_minimal.elf
	./$(ACCEPTHOST)/accept_minimal > $(ACCEPTHOST)/accept.txt
	qemu-arm -cpu arm926 $(ACCEPTBUILD)/accept_minimal.elf > $(ACCEPTBUILD)/accept.txt
	@cmp $(ACCEPTHOST)/accept.txt $(ACCEPTBUILD)/accept.txt
	@echo "  ARM == host: acceptance transcript identical"

accept-controls: $(ACCEPTHOST)/accept_minimal
	bash controls_accept.sh

clean:
	rm -rf $(BUILD) $(HOSTBUILD) $(ACCEPTBUILD) $(ACCEPTHOST)

.PHONY: all arm host stage run-arm run-host check gate controls accept accept-arm \
        accept-check accept-controls clean
