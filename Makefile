# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# GV-USB2-Universal — Linux build (libgvusb2 + tools)
#
# Dependencies: libusb-1.0-dev (pkg-config libusb-1.0), C11 compiler.
#
#   make            build gvusb2-capture and gvusb2-webcam
#   make kernel     build the reference kernel driver (oracle) in
#                   reference/gvusb2-kernel (needs kernel headers)
#   make clean

CC      ?= cc
AR      ?= ar
PKGCONF ?= pkg-config

CFLAGS  += -std=c11 -O2 -Wall -Wextra -D_GNU_SOURCE -Isrc/libgvusb2
CFLAGS  += $(shell $(PKGCONF) --cflags libusb-1.0)
LDLIBS   = $(shell $(PKGCONF) --libs libusb-1.0) -lpthread -lm

LIB_SRCS = src/libgvusb2/core.c src/libgvusb2/reg.c src/libgvusb2/i2c.c \
           src/libgvusb2/stk1150.c src/libgvusb2/tw9910.c \
           src/libgvusb2/stream.c
LIB_OBJS = $(LIB_SRCS:.c=.o)
LIB_HDRS = src/libgvusb2/gvusb2.h src/libgvusb2/internal.h

TOOLS = gvusb2-capture gvusb2-webcam gvusb2-webcam-kernel gvusb2-mux-scan \
         gvusb2-sdt-scan gvusb2-chroma-sweep gvusb2-tune gvusb2-vbi-sweep \
         gvusb2-sdt-watch gvusb2-kernel-state gvusb2-std-transition \
         gvusb2-wire-rate gvusb2-kattach gvusb2-line-test

all: $(TOOLS)

libgvusb2.a: $(LIB_OBJS)
	$(AR) rcs $@ $^

gvusb2-capture: src/tools/gvusb2-capture.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-webcam: src/tools/gvusb2-webcam.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-mux-scan: src/tools/gvusb2-mux-scan.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-sdt-scan: src/tools/gvusb2-sdt-scan.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-chroma-sweep: src/tools/gvusb2-chroma-sweep.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-tune: src/tools/gvusb2-tune.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-vbi-sweep: src/tools/gvusb2-vbi-sweep.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-sdt-watch: src/tools/gvusb2-sdt-watch.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-kernel-state: src/tools/gvusb2-kernel-state.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-std-transition: src/tools/gvusb2-std-transition.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-wire-rate: src/tools/gvusb2-wire-rate.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)


gvusb2-kattach: src/tools/gvusb2-kattach.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-line-test: src/tools/gvusb2-line-test.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

gvusb2-webcam-kernel: src/tools/gvusb2-webcam-kernel.o libgvusb2.a
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

src/libgvusb2/%.o: src/libgvusb2/%.c $(LIB_HDRS)
	$(CC) $(CFLAGS) -c -o $@ $<

src/tools/gvusb2-webcam-kernel.o: src/tools/gvusb2-webcam-kernel.c src/tools/webcam-shared.h
	$(CC) $(CFLAGS) -c -o $@ $<

src/tools/%.o: src/tools/%.c src/libgvusb2/gvusb2.h
	$(CC) $(CFLAGS) -c -o $@ $<

kernel:
	# upstream Makefile uses $(PWD) — point it at the module dir explicitly
	$(MAKE) -C reference/gvusb2-kernel \
		PWD=$(CURDIR)/reference/gvusb2-kernel

clean:
	rm -f $(LIB_OBJS) src/tools/*.o libgvusb2.a $(TOOLS)

.PHONY: all clean kernel
