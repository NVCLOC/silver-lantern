# Host Alpha integration app (GUI + config + engine)
CC ?= cc
CFLAGS ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
LDFLAGS ?=
LDLIBS ?= -lm

GUI_DIR := ../gui
ENG_DIR := ../engine/src
ENG_HOST := ../engine/src

GUI_SRC := $(GUI_DIR)/sl_gui_model.c $(GUI_DIR)/sl_gui_render.c
GUI_OBJ := $(GUI_SRC:.c=.o)

ENG_CORE := $(ENG_DIR)/color.c $(ENG_DIR)/image.c $(ENG_DIR)/film.c $(ENG_DIR)/grain.c $(ENG_DIR)/expo.c \
            $(ENG_DIR)/denoise.c $(ENG_DIR)/profile_io.c $(ENG_DIR)/preview.c $(ENG_DIR)/simulator.c \
            $(ENG_DIR)/tile.c $(ENG_DIR)/calib.c $(ENG_DIR)/lut3d.c $(ENG_DIR)/align.c \
            $(ENG_DIR)/cr2_meta.c $(ENG_DIR)/lj92.c $(ENG_DIR)/jpeg.c \
            $(ENG_DIR)/config.c $(ENG_DIR)/config_apply.c
ENG_HOST_SRC := $(ENG_HOST)/platform_host.c $(ENG_HOST)/cr2_decode.c $(ENG_HOST)/raw_dev.c $(ENG_HOST)/film_jpeg.c $(ENG_HOST)/config_file.c
ENG_OBJ := $(ENG_CORE:.c=.o) $(ENG_HOST_SRC:.c=.o)

SRCS := host_alpha.c $(GUI_SRC) $(ENG_CORE) $(ENG_HOST_SRC)
OBJS := host_alpha.o $(GUI_OBJ) $(ENG_OBJ)

all: sl_host_alpha

sl_host_alpha: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS) $(LDLIBS)

host_alpha.o: host_alpha.c
	$(CC) $(CFLAGS) -I$(GUI_DIR) -I$(ENG_DIR) -I../engine -c -o $@ $<

$(GUI_DIR)/%.o: $(GUI_DIR)/%.c $(GUI_DIR)/sl_gui.h
	$(CC) $(CFLAGS) -I$(GUI_DIR) -c -o $@ $<

$(ENG_DIR)/%.o: $(ENG_DIR)/%.c
	$(CC) $(CFLAGS) -I$(ENG_DIR) -I../engine -c -o $@ $<

$(ENG_HOST)/%.o: $(ENG_HOST)/%.c
	$(CC) $(CFLAGS) -I$(ENG_DIR) -I../engine -c -o $@ $<

clean:
	rm -f sl_host_alpha host_alpha.o $(GUI_OBJ) $(ENG_OBJ)

.PHONY: all clean