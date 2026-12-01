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
#   make alpha     OFFLINE embedded alpha integration target: runtime + 30D adapter +
#                  GUI + MPU input over the emulated service body; prints one line per gate
#   make alpha-arm the same target built armv5te and run under qemu-arm
#   make alpha-symbols  symbol gate: linked ELF fully resolved, core objects contract/libc only

ENGINE := ../engine/src
GUI    := ../gui
INPUT  := ../payload/text
vpath %.c . $(ENGINE) $(GUI) $(INPUT)

CC       ?= cc
CFLAGS   ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS := -I. -I$(ENGINE) -I$(GUI) -I$(INPUT)

# The portable runtime and the engine/GUI code it links. cr2_decode and image come in with
# raw_dev's stdio developer, which the runtime never calls (dropped by --gc-sections on ARM).
PORTABLE := sl_runtime.c sl_coexist.c sl_cr2src.c sl_gui_model.c sl_gui_render.c jpeg.c film.c color.c grain.c \
            profile_io.c config.c raw_dev.c cr2_decode.c cr2_meta.c lj92.c image.c
# The SIMULATED platform and the 30D MPU key decoder it feeds (host and ARM demo only).
SIM      := sl_simpf.c sl_input.c

HOST := build/host
ARM  := build/arm
CROSS ?= arm-none-eabi-
H_PORTABLE := $(addprefix $(HOST)/,$(PORTABLE:.c=.o))
H_SIM      := $(addprefix $(HOST)/,$(SIM:.c=.o))
H_ADAPTER  := $(addprefix $(HOST)/,sl_30d.o sl_30d_emu.o)
H_OBJ      := $(H_PORTABLE) $(H_SIM)

all: $(HOST)/test_runtime $(HOST)/runtime_demo $(HOST)/test_30d

$(HOST)/%.o: %.c | $(HOST)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(HOST)/test_runtime: test_runtime.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPROFILE_DIR='"$(abspath ../engine/profiles)"' -o $@ $^ -lm

$(HOST)/test_coexist: test_coexist.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

coexist: $(HOST)/test_coexist
	rm -rf build/coexist_storage && mkdir -p build/coexist_storage
	./$(HOST)/test_coexist build/coexist_storage

$(HOST)/runtime_demo: runtime_demo.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

# The 30D adapter over emulated camera services. sl_30d.c is the only sl_input_event client
# in this binary, so sl_simpf.o (the simulator's client) is deliberately not linked.
$(HOST)/test_30d: test_30d.c $(H_ADAPTER) $(H_PORTABLE) $(HOST)/sl_input.o
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

# Offline embedded alpha integration target. Same link set as test_30d, with the
# acceptance harness instead of the unit tests. No firmware, bootflag or flash path.
$(HOST)/alpha_integration: alpha_integration.c $(H_ADAPTER) $(H_PORTABLE) $(HOST)/sl_input.o
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(filter %.c %.o,$^) -lm

alpha-host: $(HOST)/alpha_integration
	./$(HOST)/alpha_integration

alpha: alpha-host

$(HOST) $(ARM):
	mkdir -p $@

test: $(HOST)/test_runtime $(HOST)/test_30d
	./$(HOST)/test_runtime build/test_storage
	./$(HOST)/test_30d

controls: $(HOST)/test_runtime $(HOST)/test_30d
	bash controls.sh
	bash controls_30d.sh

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

$(H_OBJ) $(A_OBJ) $(ARM)/sl_simpf.o $(HOST)/sl_30d.o $(HOST)/sl_30d_emu.o: sl_contract.h sl_runtime.h sl_cr2src.h sl_simpf.h
$(HOST)/sl_30d.o $(HOST)/sl_30d_emu.o $(ARM)/sl_30d.o: sl_30d.h sl_30d_emu.h
$(HOST)/alpha_integration $(ARM)/alpha_integration.elf: sl_contract.h sl_runtime.h sl_30d.h sl_30d_emu.h

$(ARM)/%.o: %.c | $(ARM)
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) -c -o $@ $<

$(ARM)/libslruntime.a: $(A_OBJ)
	rm -f $@ && $(CROSS)ar rcs $@ $^

$(ARM)/runtime_demo.elf: runtime_demo.c $(ARM)/sl_simpf.o $(ARM)/sl_input.o $(ARM)/libslruntime.a
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) --specs=rdimon.specs -Wl,--gc-sections -o $@ $^ -lm

# The offline alpha integration target, armv5te. sl_30d_emu.c is the labelled SIMULATED
# service body; it uses semihosting stdio only. No camera or persistent interface is used.
$(ARM)/alpha_integration.elf: alpha_integration.c $(ARM)/sl_30d.o $(ARM)/sl_30d_emu.o $(ARM)/sl_input.o $(ARM)/libslruntime.a
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) --specs=rdimon.specs -Wl,--gc-sections -o $@ $(filter %.c %.o %.a,$^) -lm

alpha-arm: $(ARM)/alpha_integration.elf
	qemu-arm -cpu arm926 $(ARM)/alpha_integration.elf
	@sha256sum $(ARM)/alpha_integration.elf
	@$(CROSS)size $(ARM)/alpha_integration.elf | tail -1 | awk '{ print "alpha_integration.elf text", $$1, "data", $$2, "bss", $$3 }'

# Stack gate: fails when any function on the runtime's paths (runtime, CR2 source, GUI, film,
# JPEG, config, RAW decode) uses more than STACK_LIMIT bytes in one frame. sl_gui_render_ppm
# (host-only screenshot helper holding a whole framebuffer) is never called and is excluded.
# 1 KB matches the GUI's per-frame target; the camera task stack size is not yet known.
STACK_SU := sl_runtime sl_coexist sl_cr2src sl_gui_model sl_gui_render jpeg film color config profile_io raw_dev cr2_meta lj92 sl_30d
# Libc gate: the runtime's own objects call no file I/O or allocator (only the contract).
LIBC_OK := ^(sl_|mem(cpy|set|move)$$|str(len|cmp)$$|v?snprintf$$|__aeabi_|$$)
# sl_30d.c is compiled for the target too: the adapter must stay libc-free and stack-bounded,
# even though the emulated services (sl_30d_emu.c) are host-only.
arm: $(ARM)/libslruntime.a $(ARM)/runtime_demo.elf $(ARM)/sl_30d.o
	@cat $(addprefix $(ARM)/,$(STACK_SU:=.su)) \
	  | sort -t'	' -k2 -n -r | awk -F'\t' -v lim=$(STACK_LIMIT) \
	  '$$1 ~ /:sl_gui_render_ppm$$/ { next } ++n<=5 { print "  stack", $$2, $$1 } $$2+0 > lim { bad=1; print "  OVER LIMIT", $$2, $$1 } END { if (bad) exit 1; print "stack budget OK (<=", lim, "bytes per frame)" }'
	@bad=$$($(CROSS)nm -u $(ARM)/sl_runtime.o $(ARM)/sl_coexist.o $(ARM)/sl_cr2src.o $(ARM)/sl_30d.o | awk 'NF==2 {print $$2}' | sort -u | grep -vE '$(LIBC_OK)' || true); \
	  if [ -n "$$bad" ]; then echo "  libc gate FAILED: $$bad"; exit 1; fi; echo "libc gate OK (runtime and adapter objects: contract only, no file I/O or allocator)"
	@$(CROSS)size -t $(ARM)/libslruntime.a | tail -1 | awk '{ print "libslruntime.a text", $$1, "data", $$2, "bss", $$3 }'
	@$(CROSS)size $(ARM)/runtime_demo.elf | tail -1 | awk '{ print "runtime_demo.elf text", $$1, "data", $$2, "bss", $$3 }'
	@sha256sum $(ARM)/libslruntime.a $(ARM)/runtime_demo.elf
	@$(CROSS)gcc --version | head -1

# Alpha symbol gate. The linked target must be fully resolved (no undefined symbols), and
# the core runtime/adapter/GUI objects must reference only the contract and the allowlisted
# libc helpers. The image must contain no process-spawn or persistence symbol: the offline
# target has no installer, no shell and no rename/remove path. (The rdimon semihosting
# library itself carries generic _read/_write/f* plumbing; SL code never references it, and
# the core gate below checks that.)
alpha-symbols: $(ARM)/alpha_integration.elf
	@undef=$$($(CROSS)nm -u $(ARM)/alpha_integration.elf | sed -E 's/^[[:space:]]*U[[:space:]]+//' | grep -v '^$$' | sort -u); \
	  if [ -n "$$undef" ]; then echo "alpha symbol gate FAILED (linked ELF undefined): $$undef"; exit 1; fi; \
	  echo "alpha symbol gate OK: linked ELF has no undefined symbols"
	@forbidden=$$($(CROSS)nm $(ARM)/alpha_integration.elf | grep -E ' (T|t|U|u|W|w) (system|popen|execv|execve|execl|execle|execlp|rename|remove|unlink|symlink|truncate|chmod|mount)$$' || true); \
	  if [ -n "$$forbidden" ]; then echo "alpha symbol gate FAILED (process/persistence symbol in image): $$forbidden"; exit 1; fi; \
	  echo "alpha symbol gate OK: no process-spawn or persistence symbol in the offline image"
	@bad=$$($(CROSS)nm -u $(ARM)/sl_runtime.o $(ARM)/sl_coexist.o $(ARM)/sl_cr2src.o $(ARM)/sl_gui_model.o $(ARM)/sl_30d.o \
	  | awk 'NF==2 {print $$2}' | sort -u | grep -vE '$(LIBC_OK)' || true); \
	  if [ -n "$$bad" ]; then echo "alpha symbol gate FAILED (unexpected core undefined): $$bad"; exit 1; fi; \
	  echo "alpha symbol gate OK: core objects use the contract and allowlisted libc only"
	@host_only=$$($(CROSS)nm $(ARM)/alpha_integration.elf | grep -E ' (T|t) (sl_gui_render_ppm)$$' || true); \
	  if [ -n "$$host_only" ]; then echo "alpha symbol gate FAILED (host-only helper linked): $$host_only"; exit 1; fi; \
	  echo "alpha symbol gate OK: host-only PPM screenshot helper is not in the image"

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

.PHONY: all test controls demo arm arm-run coexist coexist-arm-run clean \
        alpha-host alpha alpha-arm alpha-symbols
