# Sequence output policy (experimental, host + ARM sanity). Outside the frozen
# photography surface. Run through WSL Bash from this directory.
#   make test    host checks, including agreement with the module limits
#   make cross   armv5te soft-float compile of the policy
# GPLv2. Part of Silver Lantern.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Werror
CROSS   ?= arm-none-eabi-gcc

test_seq_policy: test_seq_policy.c sl_seq_policy.c sl_seq_policy.h
	$(CC) $(CFLAGS) -I../../src -o $@ test_seq_policy.c sl_seq_policy.c

test: test_seq_policy
	./test_seq_policy

cross:
	$(CROSS) -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -Werror \
	  -c sl_seq_policy.c -o /tmp/sl_seq_policy.arm.o
	@echo "sequence policy ARM build OK"

clean:
	rm -f test_seq_policy test_seq_policy.exe *.o

.PHONY: test cross clean
