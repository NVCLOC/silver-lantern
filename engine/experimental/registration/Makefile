# Experimental subpixel registration — standalone host build and ARM cross sanity.
# Run through WSL Bash from this directory (or `make -C engine/experimental/registration`).
# GPLv2. Part of Silver Lantern.
ROOT      := ../..
CC        ?= cc
CROSS     ?= arm-none-eabi-gcc
CFLAGS    ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDLIBS    := -lm

MODULE_SRC := sl_register.c
HOST_DEPS  := $(ROOT)/src/image.c $(ROOT)/src/cr2_decode.c \
              $(ROOT)/src/cr2_meta.c $(ROOT)/src/lj92.c
TEST_BIN   := test_register

all: $(TEST_BIN)

$(TEST_BIN): test_register.c $(MODULE_SRC) $(HOST_DEPS)
	$(CC) $(CFLAGS) -o $@ test_register.c $(MODULE_SRC) $(HOST_DEPS) $(LDLIBS)

test: $(TEST_BIN)
	./$(TEST_BIN)

bench: $(TEST_BIN)
	./$(TEST_BIN) --bench

# The estimator itself must compile for the DIGIC II target and keep a small
# stack frame. This is a cross-compile sanity check, not camera evidence.
cross:
	@mkdir -p build
	$(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra \
	  -fstack-usage -c $(MODULE_SRC) -o build/sl_register.arm.o
	@awk -F'\t' 'NF >= 2 && $$2 + 0 > 1024 { print "stack too large: " $$0; bad = 1 } \
	  END { if (bad) exit 1; print "ARMv5 stack gate OK (all frames <= 1024 B)" }' \
	  build/sl_register.arm.su

clean:
	rm -rf build $(TEST_BIN) $(TEST_BIN).exe

.PHONY: all test bench cross clean
