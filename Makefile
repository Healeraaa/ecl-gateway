# ECL-Gateway 根目录便捷 Makefile。
#
# 常用命令（在项目根目录执行）：
#   make          编译内核模块并复制到 NFS 目录
#   make clean    清理内核模块编译产物
#   make install  同 make（编译并复制）
#
# 也可以在 kernel/ecl_can 目录直接执行 make / make clean。

.PHONY: all clean install

all:
	$(MAKE) -C kernel/ecl_can all

clean:
	$(MAKE) -C kernel/ecl_can clean

install:
	$(MAKE) -C kernel/ecl_can install
