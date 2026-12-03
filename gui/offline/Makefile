# WSL Bash, host output only.
CC ?= cc
BUILD ?= build
CFLAGS ?= -Os -std=c99 -Wall -Wextra -Wpedantic -Werror
CORE = ui.c draw.c
HEADERS = ui.h page.h ../sl_gui.h ../sl_gui_catalog.h ../sl_gui_bitmaps.h

all: $(BUILD)/libslui.so

$(BUILD):
	mkdir -p $@

$(BUILD)/libslui.so: $(CORE) host.c $(HEADERS) ../sl_gui_display.c ../sl_gui_display.h | $(BUILD)
	$(CC) $(CFLAGS) -shared -fPIC $(CORE) host.c ../sl_gui_display.c -o $@

$(BUILD)/test_ui: $(CORE) test_ui.c $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $(CORE) test_ui.c -o $@

test: all $(BUILD)/test_ui
	$(BUILD)/test_ui
	python3 test_simulator.py --library $(abspath $(BUILD))/libslui.so

controls: all
	python3 controls.py $(abspath $(BUILD))/libslui.so

screenshots: all
	python3 test_simulator.py --library $(abspath $(BUILD))/libslui.so --export ../../docs/evidence/r78_offline_ui

simulator: all
	python3 simulator.py --library $(abspath $(BUILD))/libslui.so

.PHONY: all test controls screenshots simulator

