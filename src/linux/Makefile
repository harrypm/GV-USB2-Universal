# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
# Native V4L2 kernel driver for the GV-USB2.
#
#   make            build gvusb2.ko for the running kernel
#   make clean
# Install via DKMS: see scripts/install-driver.sh

KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

.PHONY: all clean
