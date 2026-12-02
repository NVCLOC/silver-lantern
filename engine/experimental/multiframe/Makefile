# Experimental streaming multi-frame NR. Outside the frozen photography surface.
# Run from this directory (or use `make -C engine/experimental/multiframe ...`).
#
#   make test    build + run the host regression suite
#   make bench   build + run the averaging comparison / memory / throughput bench
#   make cross   compile the portable core for armv5te soft-float (DIGIC II sanity)
#   make clean
#
# The core (sl_multiframe.c) uses no libm and no host I/O; the metrics and the
# two host drivers use double/printf and link -lm.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS ?= -I. -I../../src
LDLIBS   := -lm

HOST_SRC := sl_multiframe.c sl_multiframe_metrics.c

all: test_multiframe bench_multiframe

test_multiframe: test_multiframe.c $(HOST_SRC) sl_multiframe.h sl_multiframe_metrics.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ test_multiframe.c $(HOST_SRC) $(LDLIBS)

bench_multiframe: bench_multiframe.c $(HOST_SRC) sl_multiframe.h sl_multiframe_metrics.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ bench_multiframe.c $(HOST_SRC) $(LDLIBS)

test: test_multiframe
	./test_multiframe

bench: bench_multiframe
	./bench_multiframe

CROSS ?= arm-none-eabi-gcc
cross:
	@command -v $(CROSS) >/dev/null 2>&1 || { echo "$(CROSS) not found"; exit 2; }
	$(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra \
	  -I../../src -c sl_multiframe.c -o /tmp/sl_multiframe.arm.o
	@echo "multiframe ARM build OK"

clean:
	rm -f test_multiframe bench_multiframe *.o

.PHONY: all test bench cross clean
