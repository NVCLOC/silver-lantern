# Experimental film look engine (host). Outside the frozen photography surface.
# Run from this directory or with `make -C engine/experimental/film ...`.
#
#   make test    build + run the host regression suite (tiles, grain, LUTs)
#   make slfx    build the host render CLI
#   make bench   timing / tile-consistency bench on a synthetic frame
#   make cross   compile the portable core for armv5te soft-float (DIGIC II sanity)
#   make clean
#
# sl_fx.c is portable C99 + libm at setup only; sl_cube.c and the CLI are host I/O.

CC       ?= cc
CFLAGS   ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS ?= -I../../src
LDLIBS   := -lm

CORE_SRC   := sl_fx.c sl_fx16.c sl_cube.c sl_lutf.c
ENGINE_SRC := ../../src/color.c ../../src/image.c ../../src/film.c ../../src/grain.c \
              ../../src/profile_io.c ../../src/lut3d.c
RAW_SRC    := ../../src/cr2_decode.c ../../src/cr2_meta.c ../../src/lj92.c ../../src/raw_dev.c

all: test_fx slfx

test_fx: test_fx.c $(CORE_SRC) sl_fx.h sl_fx16.h sl_cube.h sl_lutf.h $(ENGINE_SRC)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ test_fx.c $(CORE_SRC) $(ENGINE_SRC) $(LDLIBS)

slfx: sl_fx_cli.c $(CORE_SRC) sl_fx.h sl_cube.h $(ENGINE_SRC) $(RAW_SRC)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ sl_fx_cli.c $(CORE_SRC) $(ENGINE_SRC) $(RAW_SRC) $(LDLIBS)

bench: bench_fx
	./bench_fx

bench_fx: bench_fx.c $(CORE_SRC) sl_fx.h $(ENGINE_SRC)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ bench_fx.c $(CORE_SRC) $(ENGINE_SRC) $(LDLIBS)

test: test_fx
	./test_fx

# Address/undefined-behaviour check of the core and tests.
asan:
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(CFLAGS) \
	  $(CPPFLAGS) -o test_fx_asan test_fx.c $(CORE_SRC) $(ENGINE_SRC) $(LDLIBS)
	./test_fx_asan

# The estimator core must stay free of host I/O; sl_cube.c is host-only by design.
CROSS ?= arm-none-eabi-gcc
cross:
	@command -v $(CROSS) >/dev/null 2>&1 || { echo "$(CROSS) not found"; exit 2; }
	$(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -fstack-usage \
	  -I../../src -c sl_fx.c -o /tmp/sl_fx.arm.o
	@echo "film fx ARM build OK"

clean:
	rm -f test_fx test_fx_asan slfx bench_fx *.o

.PHONY: all test bench cross clean asan
