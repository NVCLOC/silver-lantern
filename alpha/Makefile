# Silver Lantern alpha runtime (Platform Contract v0.2). Run under WSL/Linux. GPLv2.
#   make test   host regression tests (SIMULATED platform)
#   make demo   host demonstration; output in build/demo_storage
#   make arm    armv5te soft-float build: libslalpha.a (portable runtime) and
#               alpha_demo.elf (+ SIMULATED platform, newlib semihosting), stack-budget gate
#   make arm-run run alpha_demo.elf under qemu-arm user mode (emulation, not camera evidence)

ENGINE := ../engine/src
GUI    := ../gui
vpath %.c . $(ENGINE) $(GUI)

CC       ?= cc
CFLAGS   ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS := -I. -I$(ENGINE) -I$(GUI)

# The portable runtime and the engine/GUI code it links. raw_dev, cr2_decode, cr2_meta and lj92
# come in only because jpeg.c also holds the stdio RAW->JPEG helper; the runtime never calls it.
PORTABLE := sl_alpha.c sl_gui_model.c sl_gui_render.c jpeg.c film.c color.c grain.c \
            profile_io.c config.c raw_dev.c cr2_decode.c cr2_meta.c lj92.c image.c
SIM      := sl_simpf.c

HOST := build/host
ARM  := build/arm
CROSS ?= arm-none-eabi-
H_OBJ := $(addprefix $(HOST)/,$(PORTABLE:.c=.o) $(SIM:.c=.o))

all: $(HOST)/test_alpha $(HOST)/alpha_demo

$(HOST)/%.o: %.c | $(HOST)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(HOST)/test_alpha: test_alpha.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPROFILE_DIR='"$(abspath ../engine/profiles)"' -o $@ $^ -lm

$(HOST)/alpha_demo: alpha_demo.c $(H_OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

$(HOST) $(ARM):
	mkdir -p $@

test: $(HOST)/test_alpha
	./$(HOST)/test_alpha

DEMO_DIR := build/demo_storage
demo: $(HOST)/alpha_demo
	mkdir -p $(DEMO_DIR) && cp ../engine/profiles/*.film $(DEMO_DIR)/
	./$(HOST)/alpha_demo $(DEMO_DIR)

# ---- ARM (the DIGIC II toolchain flags used across the repo) ----
ARM_FLAGS := -march=armv5te -mfloat-abi=soft -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter \
             -ffunction-sections -fdata-sections -fstack-usage
STACK_LIMIT ?= 3072
A_OBJ := $(addprefix $(ARM)/,$(PORTABLE:.c=.o))

$(H_OBJ) $(A_OBJ): sl_contract.h sl_alpha.h sl_simpf.h

$(ARM)/%.o: %.c | $(ARM)
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) -c -o $@ $<

$(ARM)/libslalpha.a: $(A_OBJ)
	rm -f $@ && $(CROSS)ar rcs $@ $^

$(ARM)/alpha_demo.elf: alpha_demo.c $(ARM)/sl_simpf.o $(ARM)/libslalpha.a
	$(CROSS)gcc $(ARM_FLAGS) $(CPPFLAGS) --specs=rdimon.specs -Wl,--gc-sections -o $@ $^ -lm

# Fails when any function in the runtime's objects (sl_alpha, GUI, film, JPEG, config) uses more
# than STACK_LIMIT bytes of stack in one frame. sl_gui_render_ppm (host-only screenshot helper
# holding a whole framebuffer) is never called by the runtime and is excluded. The limit is a
# regression guard set above today's worst frame (GUI draw_detail_screen, ~2.6 KB); the camera
# task stack size is not yet known.
arm: $(ARM)/libslalpha.a $(ARM)/alpha_demo.elf
	@cat $(addprefix $(ARM)/,sl_alpha.su sl_gui_model.su sl_gui_render.su jpeg.su film.su color.su config.su profile_io.su) \
	  | sort -t'	' -k2 -n -r | awk -F'\t' -v lim=$(STACK_LIMIT) \
	  '$$1 ~ /:sl_gui_render_ppm$$/ { next } ++n<=5 { print "  stack", $$2, $$1 } $$2+0 > lim { bad=1; print "  OVER LIMIT", $$2, $$1 } END { if (bad) exit 1; print "stack budget OK (<=", lim, "bytes per frame)" }'
	@$(CROSS)size -t $(ARM)/libslalpha.a | tail -1 | awk '{ print "libslalpha.a text", $$1, "data", $$2, "bss", $$3 }'
	@$(CROSS)size $(ARM)/alpha_demo.elf | tail -1 | awk '{ print "alpha_demo.elf text", $$1, "data", $$2, "bss", $$3 }'
	@sha256sum $(ARM)/libslalpha.a $(ARM)/alpha_demo.elf
	@$(CROSS)gcc --version | head -1

ARM_DEMO_DIR := build/arm_storage
arm-run: $(ARM)/alpha_demo.elf
	mkdir -p $(ARM_DEMO_DIR) && cp ../engine/profiles/*.film $(ARM_DEMO_DIR)/
	qemu-arm -cpu arm926 $(ARM)/alpha_demo.elf $(ARM_DEMO_DIR)

clean:
	rm -rf build

.PHONY: all test demo arm arm-run clean
