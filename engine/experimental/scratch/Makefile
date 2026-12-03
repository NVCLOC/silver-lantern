# Experimental storage-backed tile cache. Host-only; run from WSL Bash.
#   make test   -> build and run the [HOST] test suite
#   make bench  -> build and run the storage/RAM benchmark matrix
#   make cross  -> compile the portable cache and journal for armv5te
#
# GPLv2. Part of Silver Lantern.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Werror -Wno-unused-parameter
CORE    := sl_scratch.c sl_journal.c
HOST    := sl_store_file.c sl_store_sim.c
BINS    := test_scratch bench_scratch

all: $(BINS)

test_scratch: test_scratch.c $(CORE) $(HOST) sl_scratch.h sl_journal.h \
              sl_store_file.h sl_store_sim.h
	$(CC) $(CFLAGS) -o $@ test_scratch.c $(CORE) $(HOST) $(LDLIBS)

bench_scratch: bench_scratch.c $(CORE) sl_scratch.h
	$(CC) $(CFLAGS) -o $@ bench_scratch.c $(CORE) $(LDLIBS)

test: test_scratch
	./test_scratch

controls:
	python3 controls.py

bench: bench_scratch
	./bench_scratch

ARM ?= arm-none-eabi-gcc
cross:
	$(ARM) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -c \
	  sl_scratch.c -o sl_scratch.arm.o
	$(ARM) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -c \
	  sl_journal.c -o sl_journal.arm.o
	@echo "ARM cache + journal OK"

clean:
	rm -f $(BINS) *.o

.PHONY: all test controls bench cross clean
