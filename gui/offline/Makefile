# WSL Bash, host output only.
CC ?= cc
BUILD ?= build
CFLAGS ?= -Os -std=c99 -Wall -Wextra -Wpedantic -Werror
CORE = ui.c draw.c
HEADERS = ui.h page.h ../sl_gui.h ../sl_gui_catalog.h ../sl_gui_bitmaps.h
ENGINE = ../../engine/src
RUNTIME = ../../runtime
INPUT = ../../payload/text
RUNTIME_SRC = $(addprefix $(RUNTIME)/,sl_runtime.c sl_cr2src.c sl_denoise_stream.c sl_simpf.c)
ENGINE_SRC = $(addprefix $(ENGINE)/,jpeg.c film.c color.c grain.c profile_io.c config.c raw_dev.c cr2_decode.c cr2_meta.c lj92.c image.c)
PRODUCT_SRC = develop.c $(RUNTIME_SRC) $(ENGINE_SRC) ../sl_gui_model.c ../sl_gui_render.c $(INPUT)/sl_input.c
PRODUCT_HEADERS = develop.h $(wildcard $(RUNTIME)/*.h $(ENGINE)/*.h $(INPUT)/*.h)

all: $(BUILD)/libslui.so

$(BUILD):
	mkdir -p $@

$(BUILD)/libslui.so: $(CORE) host.c $(HEADERS) ../sl_gui_display.c ../sl_gui_display.h \
                    $(PRODUCT_SRC) $(PRODUCT_HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -Wno-unused-parameter -DSL_UI_RUNTIME -I.. -I$(ENGINE) -I$(RUNTIME) -I$(INPUT) \
	    -shared -fPIC $(CORE) host.c ../sl_gui_display.c $(PRODUCT_SRC) -o $@ -lm

$(BUILD)/test_ui: $(CORE) test_ui.c $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $(CORE) test_ui.c -o $@

test: all $(BUILD)/test_ui
	$(BUILD)/test_ui
	python3 test_simulator.py --library $(abspath $(BUILD))/libslui.so
	python3 test_develop_runtime.py --library $(abspath $(BUILD))/libslui.so

controls: all
	python3 controls.py $(abspath $(BUILD))/libslui.so

screenshots: all
	python3 test_simulator.py --library $(abspath $(BUILD))/libslui.so --export ../../docs/evidence/r78_offline_ui

simulator: all
	python3 camera_sim.py --library $(abspath $(BUILD))/libslui.so

.PHONY: all test controls screenshots simulator
