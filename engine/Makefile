# Silver Lantern host engine build. GPLv2.
#  make            -> build host CLI `sl` and the test runner
#  make test       -> build + run the test suite
#  make cross      -> cross-compile the engine objects for ARM (DIGIC II sanity)
#
# The engine sources are portable C89/C99; the same files compile for the camera.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDLIBS  := -lm

SRC := src/color.c src/image.c src/film.c src/grain.c src/expo.c \
       src/denoise.c src/profile_io.c src/preview.c src/simulator.c \
       src/tile.c src/calib.c src/lut3d.c src/align.c src/cr2_meta.c src/lj92.c \
       src/jpeg.c src/config.c src/config_apply.c src/lv_film.c
HOST_SRC := src/platform_host.c src/cr2_decode.c src/raw_dev.c src/film_jpeg.c src/config_file.c
OBJ := $(SRC:.c=.o) $(HOST_SRC:.c=.o)

all: sl tests/run slsim

sl: cli.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ cli.c $(OBJ) $(LDLIBS)

tests/run: tests/run.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/run.c $(OBJ) $(LDLIBS)

tests/test_jpeg_stream: tests/test_jpeg_stream.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/test_jpeg_stream.c $(OBJ) $(LDLIBS)

tests/test_film_stream: tests/test_film_stream.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/test_film_stream.c $(OBJ) $(LDLIBS)

tests/test_film_jpeg: tests/test_film_jpeg.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/test_film_jpeg.c $(OBJ) $(LDLIBS)

tests/test_jpeg_golden: tests/test_jpeg_golden.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/test_jpeg_golden.c $(OBJ) $(LDLIBS)

tests/test_lv_film: tests/test_lv_film.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/test_lv_film.c $(OBJ) $(LDLIBS)

slsim: sim_cli.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ sim_cli.c $(OBJ) $(LDLIBS)

bench: bench.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ bench.c $(OBJ) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

-include $(OBJ:.o=.d)

tests/validate_raw: tests/validate_raw.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/validate_raw.c $(OBJ) $(LDLIBS)

test: tests/run tests/test_jpeg_stream tests/test_film_stream tests/test_film_jpeg tests/test_jpeg_golden tests/test_lv_film tests/config_test
	./tests/run
	./tests/test_jpeg_stream
	./tests/test_film_stream
	./tests/test_film_jpeg
	./tests/test_jpeg_golden
	./tests/test_lv_film
	./tests/config_test

config-test: tests/config_test
	./tests/config_test

tests/config_test: tests/config_test.c src/config.c src/config_file.c src/film.c src/color.c src/grain.c
	$(CC) $(CFLAGS) -I./src -o $@ tests/config_test.c src/config.c src/config_file.c src/film.c src/color.c src/grain.c $(LDLIBS)

# ARM cross sanity: proves every engine source compiles for armv5te soft-float
# (the DIGIC II target). PPM file I/O (image.c) is host-only; on the camera it is
# replaced by Canon FIO_*, so it is excluded here.
CROSS ?= arm-none-eabi-gcc
CROSS_SRC := src/color.c src/film.c src/grain.c src/expo.c src/denoise.c src/profile_io.c src/preview.c src/simulator.c src/tile.c src/calib.c src/lut3d.c src/align.c src/cr2_meta.c src/lj92.c src/raw_dev.c src/film_jpeg.c src/jpeg.c src/config.c src/config_apply.c src/lv_film.c
CROSS_OUT ?= /tmp/sl_cross
cross:
	@mkdir -p $(CROSS_OUT)
	@for f in $(CROSS_SRC); do \
	  $(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -fstack-usage -c $$f -I src -o $(CROSS_OUT)/$$(basename $$f .c).arm.o \
	    && echo "  $$f OK" || { echo "  $$f FAIL"; exit 1; }; done; \
	echo "ARM build OK"
	@echo "--- lj92 stack usage ---"
	@cat $(CROSS_OUT)/lj92.arm.su
	@awk -F'[	 ]+' '$$1 ~ /:scan_jpeg_file$$/ { if ($$2+0 >= 1024) { print "scan_jpeg_file stack too large:", $$2; exit 1 } else { print "scan_jpeg_file stack OK:", $$2 } found=1 } END { if (!found) { print "scan_jpeg_file not found in .su"; exit 1 } }' $(CROSS_OUT)/lj92.arm.su

clean:
	rm -f sl slsim bench tests/run tests/test_jpeg_stream tests/test_film_stream tests/test_film_jpeg tests/test_jpeg_golden tests/test_lv_film tests/config_test tests/validate_raw $(OBJ) $(OBJ:.o=.d) tests/*.o

.PHONY: all test cross clean config-test
