# Out-of-tree build harness: HND 17.10.188.6401 dhd  ->  4.1.45 arm64
#
#   ./build.sh            # stage A (default): plain BCA PCIe router dhd
#
# Never writes into $(KDIR): we only read the pre-built kernel tree.
# Any adaptation is applied to the *copies* under src/ (see patches/).

WORKDIR := $(shell pwd)
KDIR    ?= /home/enthlinn/bgw-cfe/work/sdk-build-41/kernel/linux-4.1
CROSS   ?= /home/enthlinn/bgw-cfe/work/toolchains/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-linux-
ARCH    ?= arm64
JOBS    ?= 8

export ARCH
export CROSS_COMPILE = $(CROSS)
# keep kbuild from picking up any host ccache/distcc surprises
export KBUILD_BUILD_USER = hnd17port
export KBUILD_BUILD_HOST = offline-build

all:
	$(MAKE) -C $(KDIR) M=$(WORKDIR) -j$(JOBS) modules

clean:
	$(MAKE) -C $(KDIR) M=$(WORKDIR) clean

.PHONY: all clean
