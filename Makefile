# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# GV-USB2-Universal — Linux build (libgvusb2 + tools)
#
# Dependencies: libusb-1.0-dev (pkg-config libusb-1.0), C11 compiler.
#
#   make            build libgvusb2.a and all tools
#   make check      build and run the offline tests (no device needed)
#   make kernel     build the reference kernel driver (oracle) in
#                   reference/gvusb2-kernel (needs kernel headers)
#   make clean

CC      ?= cc
AR      ?= ar
PKGCONF ?= pkg-config

CFLAGS  ?= -O2
override CFLAGS += -std=c11 -Wall -Wextra -D_GNU_SOURCE -Isrc/libgvusb2
override CFLAGS += $(shell $(PKGCONF) --cflags libusb-1.0)
DEPFLAGS = -MMD -MP
LDLIBS   = $(shell $(PKGCONF) --libs libusb-1.0) -lpthread -lm

LIB_SRCS = src/libgvusb2/core.c src/libgvusb2/reg.c src/libgvusb2/i2c.c \
           src/libgvusb2/stk1150.c src/libgvusb2/tw9910.c \
           src/libgvusb2/stream.c src/libgvusb2/assemble.c \
           src/libgvusb2/deliver.c src/libgvusb2/audio.c
LIB_OBJS = $(LIB_SRCS:.c=.o)

# primary tools
TOOLS  = gvusb2-capture gvusb2-webcam gvusb2-webcam-kernel
# diagnostics / experiments (see dev-notes/DEV-NOTES.md)
TOOLS += gvusb2-tune gvusb2-mux-scan gvusb2-sdt-scan gvusb2-sdt-watch \
         gvusb2-chroma-sweep gvusb2-vbi-sweep gvusb2-kernel-state \
         gvusb2-std-transition gvusb2-wire-rate gvusb2-line-test \
         gvusb2-kattach

TOOL_OBJS = $(TOOLS:%=src/tools/%.o)

TESTS     = tests/test-assembler tests/test-webcam-shared
TEST_OBJS = $(TESTS:=.o)

DEPS      = $(LIB_OBJS:.o=.d) $(TOOL_OBJS:.o=.d) $(TEST_OBJS:.o=.d)

all: $(TOOLS)

libgvusb2.a: $(LIB_OBJS)
	$(AR) rcs $@ $^

# every tool links the library; the linker drops it where unused
gvusb2-%: src/tools/gvusb2-%.o libgvusb2.a
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

tests/test-%: tests/test-%.o libgvusb2.a
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

tests/%.o: override CFLAGS += -Isrc/tools

check: $(TESTS)
	@set -e; for t in $(TESTS); do ./$$t; done

%.o: %.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

kernel:
	# upstream Makefile uses $(PWD) — point it at the module dir explicitly
	$(MAKE) -C reference/gvusb2-kernel \
		PWD=$(CURDIR)/reference/gvusb2-kernel

clean:
	rm -f $(LIB_OBJS) $(TOOL_OBJS) $(TEST_OBJS) $(DEPS) libgvusb2.a \
	      $(TOOLS) $(TESTS)

.PHONY: all check clean kernel
.SECONDARY: $(TOOL_OBJS) $(TEST_OBJS)

-include $(DEPS)
