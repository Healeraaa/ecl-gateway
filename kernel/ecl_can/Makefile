# kernel/ecl_can/Makefile
#
# 这一个文件承担两种用法：
# 1. 被内核 Kbuild 包含时（KERNELRELEASE 非空）：只声明要编译的模块；
# 2. 在 kernel/ecl_can 目录直接执行 make 时：自动调用内核构建系统，
#    并把生成的 ecl_can.ko 复制到 NFS 目录。
#
# 直接执行：
#   make             编译并复制 ecl_can.ko
#   make clean       清理编译产物
#   make install     同 make
# 也可以指定参数：
#   make KDIR=/path/to/kernel
#   make NFS_DIR=/mnt/nfs/ecl-gateway

ifneq ($(KERNELRELEASE),)

# Kbuild 模式：内核顶层 Makefile 包含本文件时只会看到这一行。
obj-m += ecl_can.o

else

# 直接执行 make 的模式。
KDIR ?= $(HOME)/Linux/EC_ECL/rk356x_linux/kernel
CROSS_COMPILE ?= $(HOME)/Linux/EC_ECL/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-
ARCH ?= arm64

# 目标开发板把 VM 的 /home/nfs 挂载为 /mnt/nfs，
# 所以在 VM 上复制到 /home/nfs/ecl-gateway，
# 板端看到的路径就是 /mnt/nfs/ecl-gateway/ecl_can.ko。
NFS_DIR ?= /home/nfs/ecl-gateway

.PHONY: all modules install clean help

all: modules
	install -d "$(NFS_DIR)"
	install -m 0644 "$(CURDIR)/ecl_can.ko" "$(NFS_DIR)/ecl_can.ko"
	@echo "installed ecl_can.ko to $(NFS_DIR)/ecl_can.ko"
	@echo "board path (when /home/nfs is mounted): /mnt/nfs/ecl-gateway/ecl_can.ko"

modules:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH="$(ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" modules

install: all

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH="$(ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" clean

help:
	@echo "Usage: make [all|modules|install|clean] [NFS_DIR=...]"
	@echo "  all        : build ecl_can.ko and copy it to NFS"
	@echo "  modules    : build ecl_can.ko only"
	@echo "  install    : alias of all"
	@echo "  clean      : remove local kernel build artifacts"

endif
