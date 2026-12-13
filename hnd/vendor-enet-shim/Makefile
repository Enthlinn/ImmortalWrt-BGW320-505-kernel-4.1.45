obj-m := bgw_vendoren_shim.o
KDIR ?= /home/enthlinn/bgw-cfe/work/sdk-build-41/kernel/linux-4.1
CROSS_COMPILE ?= /home/enthlinn/bgw-cfe/work/toolchains/gcc-5.5.0-nolibc/aarch64-linux/bin/aarch64-linux-
ARCH ?= arm64
all:
	$(MAKE) -C $(KDIR) M=$(PWD) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
