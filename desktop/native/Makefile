# Host tests for the darkroom sequence adapters. Run through WSL Bash:
#   make test                              synthetic scene
#   SL_TEST_CR2=/path/IMG_0001.CR2 make test   genuine EOS 30D content
# Sources and include paths come from desktop/darkroom/engine.py (the bridge
# build), so this test links exactly what the bridge links. GPLv2.

ROOT   := ../..
PY     ?= python3
CC     ?= cc
CFLAGS ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CFLAGS += -DSL_SR_ENABLE_VULKAN
LDLIBS ?= -lm -ldl
ENGINE := $(PY) -c "import sys; sys.path.insert(0, '$(ROOT)'); from desktop.darkroom import engine as e;
SRCS   := $(shell $(ENGINE) print(' '.join(str(p) for p in e._source_paths() if p.name not in ('bridge.c', 'bridge_common.c', 'bridge_preview.c', 'bridge_develop.c')))")
INCS   := $(shell $(ENGINE) print(' '.join('-I' + str(d) for d in e._include_dirs()))")

HEADERS := $(shell $(ENGINE) print(' '.join(str(p) for p in e._header_paths()))")

test_sequence: test_sequence.c $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) $(INCS) -o $@ test_sequence.c $(SRCS) $(LDLIBS)

test_hidpi: test_hidpi.c $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) $(INCS) -o $@ test_hidpi.c $(SRCS) $(LDLIBS)

test_cr2_frame: test_cr2_frame.c $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) $(INCS) -o $@ test_cr2_frame.c $(SRCS) $(LDLIBS)

test_hdr_seq: test_hdr_seq.c $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) $(INCS) -o $@ test_hdr_seq.c $(SRCS) -lm

# SL_TEST_CR2_DIR=<dir of CR2s> adds the genuine dcraw comparison.
test: test_sequence test_hidpi test_cr2_frame test_hdr_seq
	./test_sequence
	./test_hidpi
	./test_cr2_frame
	./test_hdr_seq

clean:
	rm -f test_sequence test_hidpi test_cr2_frame test_hdr_seq hidpi_test.tif hidpi_test.dng

.PHONY: test clean
