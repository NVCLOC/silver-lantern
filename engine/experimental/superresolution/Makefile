# Experimental multi-frame super-resolution.  Host-only; not part of the
# frozen alpha.  Run from this directory through WSL Bash:
#
#   make                 # CPU-only: sr_test, sr_bench, sr_cli
#   make test            # regression suite + negative controls
#   make bench           # simulated-reference benchmark, writes RESULTS.md
#   make vulkan          # Linux test binary with the optional Vulkan backend
#   make test-vk         # run the suite (falls back to CPU with no ICD)
#   make shaders         # regenerate the embedded SPIR-V headers
#
# GPLv2. Part of Silver Lantern.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDLIBS  := -lm

VULKAN  ?= 0
ENGINE  := ../..
INC     := -I. -I$(ENGINE)/src

ifeq ($(VULKAN),1)
BUILD      := build/vk
CFLAGS     += -DSL_SR_ENABLE_VULKAN
INC        += -Igpu/vulkan -Igpu/vulkan/third_party/vulkan/include
VK_SRC     := gpu/vulkan/sr_vk.c gpu/vulkan/vk_loader.c
VK_OBJ     := $(addprefix $(BUILD)/,$(VK_SRC:.c=.o))
LDLIBS     += -ldl
else
BUILD      := build
VK_OBJ     :=
endif

COMMON_SRC := color.c image.c tile.c film.c grain.c expo.c
COMMON_OBJ := $(addprefix $(BUILD)/,$(COMMON_SRC:.c=.o))
RAW_SRC    := raw_dev.c cr2_decode.c cr2_meta.c lj92.c
RAW_OBJ    := $(addprefix $(BUILD)/,$(RAW_SRC:.c=.o))
SR_OBJ     := $(BUILD)/sr.o $(BUILD)/sr_eval.o $(COMMON_OBJ)

all: sr_test sr_bench sr_cli

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/sr.o: sr.c sr.h $(if $(filter 1,$(VULKAN)),gpu/vulkan/sr_vk.h) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/sr_eval.o: sr_eval.c sr_eval.h sr.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/sr_test.o: sr_test.c sr.h sr_eval.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/sr_bench.o: sr_bench.c sr.h sr_eval.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/sr_cli.o: sr_cli.c sr.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/%.o: $(ENGINE)/src/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

ifeq ($(VULKAN),1)
sr_test_vk: $(BUILD)/sr_test.o $(SR_OBJ) $(VK_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

sr_vk_test: $(BUILD)/gpu/vulkan/sr_vk_test.o $(SR_OBJ) $(VK_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/gpu/vulkan/sr_vk.o: gpu/vulkan/sr_vk.c gpu/vulkan/sr_vk.h $(wildcard gpu/vulkan/spirv/*.h) | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/gpu/vulkan/vk_loader.o: gpu/vulkan/vk_loader.c gpu/vulkan/vk_loader.h | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/gpu/vulkan/sr_vk_test.o: gpu/vulkan/sr_vk_test.c sr.h sr_eval.h | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@
endif

vulkan:
	$(MAKE) VULKAN=1 sr_test_vk sr_vk_test

test-vk:
	$(MAKE) VULKAN=1 sr_test_vk sr_vk_test
	./sr_test_vk
	./sr_vk_test

sr_test: $(BUILD)/sr_test.o $(SR_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

sr_bench: $(BUILD)/sr_bench.o $(SR_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

sr_cli: $(BUILD)/sr_cli.o $(SR_OBJ) $(RAW_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

test: sr_test
	./sr_test

bench: sr_bench
	./sr_bench --report RESULTS.md

shaders:
	./gpu/vulkan/compile_shaders.sh

clean:
	rm -rf build build/vk build-win gpu/vulkan/build \
	       sr_test sr_bench sr_cli sr_test_vk sr_vk_test \
	       sr_gpu_bench.exe sr_vk_test.exe sr_test_vk.exe

.PHONY: all test bench vulkan test-vk shaders clean
