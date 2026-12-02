# Experimental multi-frame super-resolution.  Host-only; not part of the
# frozen alpha.  Run from this directory through WSL Bash:
#
#   make test     # regression suite + negative controls
#   make bench    # simulated-reference benchmark, writes RESULTS.md
#   make          # sr_test, sr_bench, sr_cli
#
# GPLv2. Part of Silver Lantern.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDLIBS  := -lm
ENGINE  := ../..
BUILD   := build
INC     := -I. -I$(ENGINE)/src

COMMON_SRC := color.c image.c tile.c film.c grain.c expo.c
COMMON_OBJ := $(addprefix $(BUILD)/,$(COMMON_SRC:.c=.o))
RAW_SRC    := raw_dev.c cr2_decode.c cr2_meta.c lj92.c
RAW_OBJ    := $(addprefix $(BUILD)/,$(RAW_SRC:.c=.o))
SR_OBJ     := $(BUILD)/sr.o $(BUILD)/sr_eval.o $(COMMON_OBJ)

all: sr_test sr_bench sr_cli

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/sr.o: sr.c sr.h | $(BUILD)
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

clean:
	rm -rf $(BUILD) sr_test sr_bench sr_cli

.PHONY: all test bench clean
