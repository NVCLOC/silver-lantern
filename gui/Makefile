# Silver Lantern portable C GUI - host build and verification.
#   make            -> build test_gui, test_gui_coexist and gui_screenshots
#   make test       -> build and run model and coexistence tests
#   make controls   -> negative controls: mutants the coexistence tests must reject
#   make screenshots -> generate PPM screenshots to docs/evidence/gui_c
#   make diagnostic  -> preview through the evidenced 30D diagnostic display surface
#   make cross      -> ARM cross-compile sanity (armv5te soft-float)

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wpedantic -Wno-unused-parameter
LDFLAGS ?=
LDLIBS  ?= -lm

SRC := sl_gui_model.c sl_gui_render.c sl_gui_display.c sl_gui_coexist.c
OBJ := $(SRC:.c=.o)

all: test_gui test_gui_coexist gui_screenshots

test_gui: test_gui.c $(OBJ)
	$(CC) $(CFLAGS) -I. -o $@ test_gui.c $(OBJ) $(LDFLAGS) $(LDLIBS)

test_gui_coexist: test_gui_coexist.c $(OBJ)
	$(CC) $(CFLAGS) -I. -o $@ test_gui_coexist.c $(OBJ) $(LDFLAGS) $(LDLIBS)

gui_screenshots: gui_screenshots.c $(OBJ)
	$(CC) $(CFLAGS) -I. -o $@ gui_screenshots.c $(OBJ) $(LDFLAGS) $(LDLIBS)

sl_gui_model.o: sl_gui_catalog.h
sl_gui_render.o: sl_gui_bitmaps.h

%.o: %.c sl_gui.h sl_gui_display.h sl_gui_coexist.h
	$(CC) $(CFLAGS) -I. -c -o $@ $<

test: test_gui test_gui_coexist
	./test_gui
	./test_gui_coexist

controls: test_gui_coexist
	bash controls.sh

screenshots: gui_screenshots
	mkdir -p ../docs/evidence/gui_c
	./gui_screenshots ../docs/evidence/gui_c

# Host-only preview of the canonical GUI through the display surface evidenced
# in the 30D volatile diagnostic context (560x200 window, packed 4bpp, fill only).
diag_preview: diag_preview.c sl_gui_model.o sl_gui_render.o
	$(CC) $(CFLAGS) -I. -o $@ diag_preview.c sl_gui_model.o sl_gui_render.o $(LDFLAGS) $(LDLIBS)

diagnostic: diag_preview
	./diag_preview --check
	mkdir -p ../docs/evidence/gui_diag
	./diag_preview ../docs/evidence/gui_diag
	python3 ../tools/ppm_to_png.py ../docs/evidence/gui_diag/*.ppm

CROSS ?= arm-none-eabi-gcc
CROSS_SIZE ?= arm-none-eabi-size
cross:
	@for f in $(SRC); do \
	  echo "  CC $$f"; \
	  $(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -O2 -Wall -Wextra -Wpedantic -I. -fstack-usage -c $$f -o /tmp/$$(basename $$f .c).arm.o || exit 1; \
	done; \
	$(CROSS_SIZE) -A /tmp/sl_gui_model.arm.o /tmp/sl_gui_render.arm.o /tmp/sl_gui_coexist.arm.o | grep -E 'filename|\.text|\.data|\.bss|\.rodata|Total' || true; \
	echo "===stack usage (.su)==="; \
	cat /tmp/sl_gui_model.arm.su /tmp/sl_gui_render.arm.su /tmp/sl_gui_coexist.arm.su; \
	echo "ARM build OK"

clean:
	rm -f test_gui test_gui_coexist gui_screenshots diag_preview $(OBJ) /tmp/sl_gui_model.arm.o /tmp/sl_gui_render.arm.o /tmp/sl_gui_coexist.arm.o /tmp/sl_gui_model.arm.su /tmp/sl_gui_render.arm.su /tmp/sl_gui_coexist.arm.su

.PHONY: all test controls screenshots diagnostic cross clean
