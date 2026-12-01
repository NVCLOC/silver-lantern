# Silver Lantern portable C GUI - host build and verification.
#   make            -> build test_gui, test_gui_coexist and gui_screenshots
#   make test       -> build and run model and coexistence tests
#   make controls   -> negative controls: mutants the coexistence tests must reject
#   make screenshots -> generate PPM screenshots to docs/evidence/gui_c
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
	rm -f test_gui test_gui_coexist gui_screenshots $(OBJ) /tmp/sl_gui_model.arm.o /tmp/sl_gui_render.arm.o /tmp/sl_gui_coexist.arm.o /tmp/sl_gui_model.arm.su /tmp/sl_gui_render.arm.su /tmp/sl_gui_coexist.arm.su

.PHONY: all test controls screenshots cross clean
