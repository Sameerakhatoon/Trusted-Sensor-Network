# SPDX-License-Identifier: GPL-2.0-only
# Out-of-tree build: make -C <kernel build dir> M=$PWD
obj-m += gw_status.o

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
