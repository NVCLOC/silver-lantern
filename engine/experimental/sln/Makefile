# Silver Lantern Negative (.SLN) host tools. GPLv2.
#  make            -> build ./sln
#  make test       -> build + run the container suite
#  SL_TEST_CR2_DIR=/path/to/cr2 make test   -> also round-trip genuine EOS 30D CR2s
#  make sanitize   -> run the suite under ASan/UBSan

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS := -I. -I../../src
LDLIBS  :=

CORE := sln_format.o sha256.o
SUPPORT := cr2_meta.o lj92.o
OBJ := $(CORE) $(SUPPORT)

all: sln

sln: sln_cli.c $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ sln_cli.c $(OBJ) $(LDLIBS)

tests/test_sln: tests/test_sln.c $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ tests/test_sln.c $(OBJ) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

cr2_meta.o: ../../src/cr2_meta.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

lj92.o: ../../src/lj92.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

test: sln tests/test_sln
	./tests/test_sln

# -fno-sanitize=shift: cr2_meta.c's pre-existing `p[3] << 24` on a signed int is
# reported by UBSan; the container code itself uses unsigned shifts throughout.
sanitize: clean
	$(MAKE) CFLAGS="-O1 -g -std=c99 -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize=shift -fno-omit-frame-pointer" test

clean:
	rm -f sln tests/test_sln $(OBJ)

.PHONY: all test sanitize clean
