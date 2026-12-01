# Silver Lantern portable runtime (Platform Contract v0.2). Run under WSL/Linux. GPLv2.
#   make test      host regression tests (SIMULATED platform + 30D adapter over emulated
#                  services); SL_TEST_CR2=<30D .CR2> adds RAW jobs
#   make controls  negative controls: runtime and adapter mutants that `test` must reject
#   make demo      host demonstration; output in build/demo_storage (SL_TEST_CR2 adds a RAW job)
#   make arm       armv5te soft-float build: libslruntime.a (portable runtime) and
#                  runtime_demo.elf (+ SIMULATED platform, newlib semihosting), the adapter
#                  object, and the stack and libc gates
#   make arm-run   runtime_demo.elf under qemu-arm user mode; its JPEGs must equal the host demo's
#                  (emulation, not camera evidence)
#   make coexist   lifecycle emulation of SL as a guest of Canon's shooting tasks (host)
#   make coexist-arm-run  the same emulation built for ARM, under qemu-arm
#   make normal-input  normal-operation 30D key map: routing and custom-menu navigation
#   make interleave    Canon events injected at every SL preemption point (SL-015..018; ASan)
#   make interleave-opt / interleave-controls / interleave-repro   the same at -O0/-O2/-O3/-Os /
#                      its mutants / against the 4b97028 sources (must fail)

ENGINE := ../engine/src
GUI    := ../gui
INPUT  := ../payload/text
vpath %.c . $(ENGINE) $(GUI) $(INPUT)

CC       ?= cc
CFLAGS   ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS := -I. -I$(ENGINE) -I$(GUI) -I$(INPUT)

# The portable runtime and the engine/GUI code it links. cr2_decode and image come in with
# raw_dev's stdio developer, which the runtime never calls (dropped by --gc-sections on ARM).
PORTABLE := sl_runtime.c sl_coexist.c sl_input_30d.c sl_cr2src.c sl_fio.c sl_gui_model.c sl_gui_render.c sl_gui_display.c jpeg.c film.c color.c grain.c \
            profile_io.c config.c raw_dev.c cr2_decode.c cr2_meta.c lj92.c image.c
# The SIMULATED platform and the 30D MPU key decoder it feeds (host and ARM demo only).
SIM      := sl_simpf.c sl_input.c

HOST := build/host
ARM  := build/arm
CROSS ?= arm-none-eabi-
H_PORTABLE := $(addprefix $(HOST)/,$(PORTABLE:.c=.o))
H_SIM      := $(addprefix $(HOST)/,$(SIM:.c=.o))
H_ADAPTER  := $(addprefix $(HOST)/,sl_30d.o sl_30d_emu.o sl_cf_emu.o)
H_OBJ      := $(H_PORTABLE) $(H_SIM)

all: $(HOST)/test_runtime $(HOST)/runtime_demo $(HOST)/test_30d $(HOST)/test_cf $(HOST)/test_input_30d

$(HOST)/%.o: %.c | $(HOST)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(HOST)/test_runtime: test_runtime.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPROFILE_DIR='"$(abspath ../engine/profiles)"' -o $@ $^ -lm

$(HOST)/test_coexist: test_coexist.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

coexist: $(HOST)/test_coexist
	rm -rf build/coexist_storage && mkdir -p build/coexist_storage
	./$(HOST)/test_coexist build/coexist_storage

coexist-controls: $(HOST)/test_coexist
	bash controls_coexist.sh

$(HOST)/runtime_demo: runtime_demo.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

# The 30D adapter over emulated camera services. sl_30d.c is the only sl_input_event client
# in this binary, so sl_simpf.o (the simulator's client) is deliberately not linked.
$(HOST)/test_30d: test_30d.c $(H_ADAPTER) $(H_PORTABLE) $(HOST)/sl_input.o \
                  sl_30d.h sl_30d_emu.h sl_fio.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(filter %.c %.o,$^) -lm

# The file adapter over the emulated CF volume, and the runtime over that adapter.
$(HOST)/test_cf: test_cf.c $(H_ADAPTER) $(H_PORTABLE) $(HOST)/sl_input.o \
                 sl_30d.h sl_30d_emu.h sl_cf_emu.h sl_fio.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPROFILE_DIR='"$(abspath ../engine/profiles)"' \
	      -o $@ $(filter %.c %.o,$^) -lm

# The three subsystems together: 30D adapter over emulated services, the coexistence
# policy, and the GUI ownership model, sharing one display authority. The adapter's
# storage is off (R-23), so this test grafts a SIMULATED in-memory file service.
$(HOST)/test_integrated: test_integrated.c $(H_ADAPTER) $(H_PORTABLE) $(HOST)/sl_gui_coexist.o $(HOST)/sl_input.o
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

# Normal-operation key map: real coexist policy + real GUI model, fed raw MPU classes.
$(HOST)/test_input_30d: test_input_30d.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

normal-input: $(HOST)/test_input_30d
	./$(HOST)/test_input_30d

$(HOST) $(ARM):
	mkdir -p $@

# Deterministic preemption tests (SL-015..018): the real policy and 30D adapter with the
# policy's interleaving seams, AddressSanitizer on every object so released memory is caught.
# IL_OPT=-O0/-O2/-O3/-Os rebuilds the whole set at that level (make interleave-opt runs all).
IL     ?= build/interleave
IL_OPT ?= -O1
IL_FLAGS := $(IL_OPT) -g -std=c99 -Wall -Wextra -Wno-unused-parameter -fsanitize=address \
            -fno-omit-frame-pointer -DSL_CX_TEST_SEAMS
IL_SRC := $(PORTABLE) sl_30d.c sl_30d_emu.c sl_input.c
IL_OBJ  = $(addprefix $(IL)/,$(IL_SRC:.c=.o))

$(IL):
	mkdir -p $@

$(IL)/%.o: %.c | $(IL)
	$(CC) $(IL_FLAGS) $(CPPFLAGS) -c -o $@ $<

$(IL)/test_cx_interleave: test_cx_interleave.c $(IL_OBJ)
	$(CC) $(IL_FLAGS) $(CPPFLAGS) -o $@ $^ -lm

interleave: $(IL)/test_cx_interleave
	./$(IL)/test_cx_interleave

interleave-opt:
	set -e; for o in -O0 -O2 -O3 -Os; do \
	  $(MAKE) --no-print-directory interleave IL=build/interleave$$o IL_OPT=$$o | tail -2; done

interleave-controls: $(IL)/test_cx_interleave
	IL=$(IL) bash controls_interleave.sh

# The same test against the 4b97028 policy and adapter: must reproduce SL-015..018.
interleave-repro:
	bash repro_4b97028.sh

test: $(HOST)/test_runtime $(HOST)/test_30d $(HOST)/test_cf $(HOST)/test_input_30d $(HOST)/test_integrated
	./$(HOST)/test_runtime build/test_storage
	./$(HOST)/test_30d
	./$(HOST)/test_cf
	./$(HOST)/test_input_30d
	./$(HOST)/test_integrated

integrated: $(HOST)/test_integrated
	./$(HOST)/test_integrated

controls: $(HOST)/test_runtime $(HOST)/test_30d $(HOST)/test_cf $(HOST)/test_input_30d $(HOST)/test_integrated
	bash controls.sh
	bash controls_30d.sh
	bash controls_cf.sh
	bash controls_integrated.sh

# Demo storage: the profiles, plus the CR2 named by SL_TEST_CR2 (private files stay outside Git).
DEMO_CR2 := $(if $(SL_TEST_CR2),SAMPLE.CR2)
define stage_storage
	rm -rf $(1) && mkdir -p $(1) && cp ../engine/profiles/*.film $(1)/
	$(if $(SL_TEST_CR2),cp '$(SL_TEST_CR2)' $(1)/SAMPLE.CR2)
endef

DEMO_DIR := build/demo_storage
demo: $(HOST)/runtime_demo
	$(call stage_storage,$(DEMO_DIR))
	./$(HOST)/runtime_demo $(DEMO_DIR) $(DEMO_CR2)

# ---- ARM (the DIGIC II toolchain flags used across the repo) ----
ARM_FLAGS := -march=armv5te -mfloat-abi=soft -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter \
             -ffunction-sections -fdata-sections -fstack-usage
STACK_LIMIT ?= 1024
A_OBJ := $(addprefix $(ARM)/,$(PORTABLE:.c=.o))

$(H_OBJ) $(A_OBJ) $(IL_OBJ) $(ARM)/sl_simpf.o $(HOST)/sl_30d.o $(HOST)/sl_30d_emu.o $(HOST)/sl_cf_emu.o: sl_contract.h sl_runtime.h sl_cr2src.h sl_simpf.h sl_fio.h sl_coexist.h $(GUI)/sl_gui_display.h
$(HOST)/sl_30d.o $(HOST)/sl_30d_emu.o $(HOST)/sl_cf_emu.o $(ARM)/sl_30d.o $(ARM)/sl_fio.o: sl_30d.h sl_30d_emu.h sl_fio.h
$(HOST)/sl_cf_emu.o: sl_cf_emu.h
$(HOST)/sl_gui_coexist.o: $(GUI)/sl_gui_coexist.h $(GUI)/sl_gui_display.h
$(HOST)/sl_input_30d.o $(ARM)/sl_input_30d.o: sl_input_30d.h
$(HOST)/test_30d: sl_30d.h sl_30d_emu.h sl_fio.h
$(HOST)/test_cf: sl_30d.h sl_30d_emu.h sl_cf_emu.h sl_fio.h
# Order-only: headers must exist but are not link inputs ($^ stays object files).
$(HOST)/test_integrated: | $(GUI)/sl_gui_coexist.h $(GUI)/sl_gui_display.h sl_30d.h sl_coexist.h

$(ARM)/%.o: %.c | $(ARM)
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) -c -o $@ $<

$(ARM)/libslruntime.a: $(A_OBJ)
	rm -f $@ && $(CROSS)ar rcs $@ $^

$(ARM)/runtime_demo.elf: runtime_demo.c $(ARM)/sl_simpf.o $(ARM)/sl_input.o $(ARM)/libslruntime.a
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) --specs=rdimon.specs -Wl,--gc-sections -o $@ $^ -lm

# Stack gate: fails when any function on the runtime's paths (runtime, CR2 source, GUI, film,
# JPEG, config, RAW decode) uses more than STACK_LIMIT bytes in one frame. sl_gui_render_ppm
# (host-only screenshot helper holding a whole framebuffer) is never called and is excluded.
# 1 KB matches the GUI's per-frame target; the camera task stack size is not yet known.
STACK_SU := sl_runtime sl_coexist sl_input_30d sl_cr2src sl_gui_model sl_gui_render sl_gui_display jpeg film color config profile_io raw_dev cr2_meta lj92 sl_30d sl_fio
# Libc gate: the runtime's own objects call no file I/O or allocator (only the contract).
LIBC_OK := ^(sl_|mem(cpy|set|move)$$|str(len|cmp)$$|v?snprintf$$|__aeabi_|$$)
# sl_30d.c and sl_fio.c are compiled for the target too: the adapters must stay libc-free
# and stack-bounded, even though the emulated services (sl_30d_emu.c, sl_cf_emu.c) are
# host-only.
arm: $(ARM)/libslruntime.a $(ARM)/runtime_demo.elf $(ARM)/sl_30d.o $(ARM)/sl_fio.o
	@cat $(addprefix $(ARM)/,$(STACK_SU:=.su)) \
	  | sort -t'	' -k2 -n -r | awk -F'\t' -v lim=$(STACK_LIMIT) \
	  '$$1 ~ /:sl_gui_render_ppm$$/ { next } ++n<=5 { print "  stack", $$2, $$1 } $$2+0 > lim { bad=1; print "  OVER LIMIT", $$2, $$1 } END { if (bad) exit 1; print "stack budget OK (<=", lim, "bytes per frame)" }'
	@bad=$$($(CROSS)nm -u $(ARM)/sl_runtime.o $(ARM)/sl_coexist.o $(ARM)/sl_cr2src.o $(ARM)/sl_30d.o $(ARM)/sl_fio.o | awk 'NF==2 {print $$2}' | sort -u | grep -vE '$(LIBC_OK)' || true); \
	  if [ -n "$$bad" ]; then echo "  libc gate FAILED: $$bad"; exit 1; fi; echo "libc gate OK (runtime and adapters: contract only, no file I/O or allocator)"
	@$(CROSS)size -t $(ARM)/libslruntime.a | tail -1 | awk '{ print "libslruntime.a text", $$1, "data", $$2, "bss", $$3 }'
	@$(CROSS)size $(ARM)/runtime_demo.elf | tail -1 | awk '{ print "runtime_demo.elf text", $$1, "data", $$2, "bss", $$3 }'
	@sha256sum $(ARM)/libslruntime.a $(ARM)/runtime_demo.elf
	@$(CROSS)gcc --version | head -1

$(ARM)/test_coexist.elf: test_coexist.c $(ARM)/sl_simpf.o $(ARM)/sl_input.o $(ARM)/libslruntime.a
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) --specs=rdimon.specs -Wl,--gc-sections -o $@ $^ -lm

coexist-arm-run: $(ARM)/test_coexist.elf
	rm -rf build/arm_coexist_storage && mkdir -p build/arm_coexist_storage
	qemu-arm -cpu arm926 $(ARM)/test_coexist.elf build/arm_coexist_storage
	@sha256sum $(ARM)/test_coexist.elf

ARM_DEMO_DIR := build/arm_storage
arm-run: $(ARM)/runtime_demo.elf demo
	$(call stage_storage,$(ARM_DEMO_DIR))
	qemu-arm -cpu arm926 $(ARM)/runtime_demo.elf $(ARM_DEMO_DIR) $(DEMO_CR2)
	@for f in $(DEMO_DIR)/*.JPG; do cmp "$$f" "$(ARM_DEMO_DIR)/$${f##*/}" || exit 1; \
	  echo "  ARM == host: $${f##*/} $$(sha256sum < "$$f" | cut -c1-16)"; done

clean:
	rm -rf build

.PHONY: all test integrated controls demo arm arm-run coexist coexist-controls coexist-arm-run \
        interleave interleave-opt interleave-controls interleave-repro clean
