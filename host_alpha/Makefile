# Host Alpha integration app (GUI + config + engine)
CC ?= cc
CFLAGS ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDFLAGS ?=
LDLIBS ?= -lm

GUI_DIR := ../gui
ENG_DIR := ../engine/src
# Objects live here, never in ../engine/src or ../gui (those directories have their own builds).
BUILD   := build
vpath %.c . $(GUI_DIR) $(ENG_DIR)

GUI_SRC := sl_gui_model.c sl_gui_render.c
ENG_SRC := color.c image.c film.c grain.c expo.c denoise.c profile_io.c preview.c simulator.c \
           tile.c calib.c lut3d.c align.c cr2_meta.c lj92.c jpeg.c config.c config_apply.c \
           platform_host.c cr2_decode.c raw_dev.c film_jpeg.c config_file.c
OBJS := $(addprefix $(BUILD)/,host_alpha.o $(GUI_SRC:.c=.o) $(ENG_SRC:.c=.o))

all: sl_host_alpha

sl_host_alpha: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS) $(LDLIBS)

$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(GUI_DIR) -I$(ENG_DIR) -I../engine -MMD -MP -c -o $@ $<

$(BUILD):
	mkdir -p $@

-include $(OBJS:.o=.d)

clean:
	rm -rf $(BUILD) sl_host_alpha

.PHONY: all clean
