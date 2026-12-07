# Experimental HDR reconstruction. Host-only, outside the frozen photography
# surface. Run through WSL Bash from this directory (or
# `make -C engine/experimental/hdr ...`):
#
#   make test    build + run the host regression suite
#   make bench   build + run the synthetic reference benchmark, writes RESULTS.md
#   make asan    rebuild the suite with ASan/UBSan and run it
#   make clean
#
# GPLv2. Part of Silver Lantern.

CC       ?= cc
CFLAGS   ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -Werror
ROOT     := ../..
INC      := -I. -I../registration -I$(ROOT)/src
LDLIBS   := -lm
MODULE   := sl_hdr.c
REG      := ../registration/sl_register.c

all: test_hdr bench_hdr

test_hdr: test_hdr.c $(MODULE) $(REG) sl_hdr.h
	$(CC) $(CFLAGS) $(INC) -o $@ test_hdr.c $(MODULE) $(REG) $(LDLIBS)

bench_hdr: bench_hdr.c $(MODULE) sl_hdr.h
	$(CC) $(CFLAGS) $(INC) -o $@ bench_hdr.c $(MODULE) $(LDLIBS)

test: test_hdr
	./test_hdr

bench: bench_hdr
	./bench_hdr --report RESULTS.md

asan: test_hdr_asan
	./test_hdr_asan

test_hdr_asan: test_hdr.c $(MODULE) $(REG) sl_hdr.h
	$(CC) -O1 -g -std=c99 -Wall -Wextra -Wno-unused-parameter \
	  -fsanitize=address,undefined -fno-omit-frame-pointer \
	  $(INC) -o $@ test_hdr.c $(MODULE) $(REG) $(LDLIBS)

clean:
	rm -f test_hdr bench_hdr test_hdr_asan test_hdr.exe bench_hdr.exe *.o
	rm -rf *.dSYM

.PHONY: all test bench asan clean
