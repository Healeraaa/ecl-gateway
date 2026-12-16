# ECL-Gateway 板端环境记录（hardware-check）

| 项目 | 内容 |
|---|---|
| 记录阶段 | 实施步骤 1.3 |
| 记录时间 | 2026-12-16 约 17:00（Asia/Shanghai） |
| 板端 | `root@topeet`，SSH 登录，当前目录 `/mnt/nfs` |
| 记录内容 | 内核、NFS、网络接口、串口/USB 设备 |
| 结论 | 内核和 NFS 基础正常，CAN 接口存在但尚未配置/测试，RS485 和 EC-ECL USB 设备存在但功能尚未验证 |

> 说明：本文是阶段 0 的环境快照，不是 CAN/RS485 的功能验收记录。功能验证在后续阶段继续补充。

---

## 1. 结论摘要

| 检查项 | 结论 | 证据 | 后续动作 |
|---|---|---|---|
| 内核版本 | **通过** | `uname -r` = `4.19.232` | 简历和项目文档中统一写 4.19.232，不要写 5.10 |
| 内核编译器 | **通过** | Linaro GCC 6.3.1 20170404 | 内核模块必须使用同一套 Linaro 6.3.1 工具链 |
| 内核架构 | **通过** | `aarch64 GNU/Linux` | 模块编译使用 `ARCH=arm64` |
| NFS 访问 | **通过（目录可见）** | `/mnt/nfs` 下有 `Linux_Drive_Code`、`ec_ecl` | 后续创建 `/mnt/nfs/ecl-gateway` 或项目同步目录；补查 `mount`/`df` |
| CAN 接口 | **接口存在，尚未配置/测试** | `can0`，`<NOARP,ECHO>`，当前 `DOWN` | 阶段 1 设置 bitrate、up，并用 USB-CAN 分析仪验证 |
| RS485 接口 | **设备存在，尚未验证** | `/dev/ttyS7` 存在 | 确认 UART7→ttyS7、检查 `rk_485_ctl` 驱动、用 USB-RS485 做原始收发 |
| EC-ECL USB | **设备存在，身份待确认** | `/dev/ttyACM0` 存在 | 用 `dmesg` 确认设备身份；测新服务前停止原 Qt 应用，避免抢占串口 |
| 以太网管理口 | **可用** | `eth1` UP/LOWER_UP | 当前 SSH 通过管理网访问板子 |
| 内核模块构建 | **待验证** | 本文未执行 | 执行实施步骤 1.5 的 hello 模块 |
| 板端时间 | **待确认** | 文件时间戳显示 Dec 17 01:xx，与主机记录时间不一致 | 运行 `date` 检查板端时间/RTC；日志时间戳不要混用 |

---

## 2. 内核信息

执行命令：

```bash
uname -a
cat /proc/version
uname -r
```

结果：

```text
Linux topeet 4.19.232 #1 SMP Tue Sep 15 16:37:47 CST 2026 aarch64 GNU/Linux
Linux version 4.19.232 (topeet@ubuntu) (gcc version 6.3.1 20170404 (Linaro GCC 6.3-2017.05), GNU ld (Linaro_Binutils-2017.05) 2.27.0.20161019) #1 SMP Tue Sep 15 16:37:47 CST 2026
4.19.232
```

记录：

- 内核版本：`4.19.232`；
- 架构：`aarch64`；
- 内核构建主机：`topeet@ubuntu`；
- 编译器：Linaro GCC 6.3.1，链接器 2.27.0；
- 内核构建时间：`Tue Sep 15 16:37:47 CST 2026`；
- 做内核模块时使用：
  `.../prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-`
- **简历里不能写 Linux 5.10；应写 Linux 4.19.232。**

---

## 3. NFS

执行命令：

```bash
ls /mnt/nfs
```

结果：

```text
Linux_Drive_Code  ec_ecl
```

记录：

- `/mnt/nfs` 当前可见，里面有 `Linux_Drive_Code` 和 `ec_ecl`；
- 这是在 NFS 已挂载的基础上看到的目录，说明板端能访问 NFS 共享；
- 目前还没有 `ecl-gateway` 目录；
- 后续可以在 NFS 上创建项目目录，例如 `/mnt/nfs/ecl-gateway`，用于部署 `.ko`、可执行文件和日志；
- 本次未记录 `mount` 和 `df` 输出，下一步补查：

```bash
mount | grep nfs
df -h /mnt/nfs
```

---

## 4. 网络接口

执行命令：

```bash
ip link
```

结果：

```text
1: lo: <LOOPBACK,UP,LOWER_UP> mtu 65536 qdisc noqueue state UNKNOWN ...
2: dummy0: <BROADCAST,NOARP,UP,LOWER_UP> mtu 1500 ...
3: can0: <NOARP,ECHO> mtu 16 qdisc noop state DOWN ...
    link/can
4: eth0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN ...
5: eth1: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 qdisc mq state UP ...
6: wlan0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN ...
7: p2p0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN ...
```

记录：

- `can0` 已由内核创建，类型为 `link/can`，当前状态 `DOWN`；
- 这是正常状态：CAN 接口需要设置波特率并 `ip link set can0 up` 后才工作；
- 当前没有记录 CAN 的 bitrate、错误计数或 bus-off 状态；
- `eth1` 是当前可用管理口，状态 `UP/LOWER_UP`，SSH 正常；
- `eth0` 无载波（DOWN），`wlan0`/`p2p0` 未连接，当前不影响项目；
- `dummy0` 为系统已有接口，不作为项目依赖；
- 下一步记录：

```bash
ip -details -statistics link show can0
which candump cansend
```

阶段 1 再执行：

```bash
ip link set can0 type can bitrate 500000
ip link set can0 up
```

结合 USB-CAN 分析仪验证原始帧收发。

---

## 5. 串口和 USB 设备

执行命令：

```bash
ls -l /dev/ttyS* /dev/ttyACM* 2>/dev/null
```

结果：

```text
crw-rw---- 1 root dialout 166,  0 Dec 17 01:01 /dev/ttyACM0
crw-rw---- 1 root dialout   4, 68 Dec 17 00:51 /dev/ttyS4
crw-rw---- 1 root dialout   4, 71 Dec 17 00:51 /dev/ttyS7
crw-rw---- 1 root dialout   4, 72 Dec 17 00:51 /dev/ttyS8
crw-rw---- 1 root dialout   4, 73 Dec 17 00:51 /dev/ttyS9
```

记录：

- `/dev/ttyACM0` 存在，权限 `root:dialout`，编号 `166,0`；
  - 预期是 EC-ECL 的 USB CDC 设备；
  - 需要进一步通过 `dmesg`/USB 枚举信息确认；
  - 测试新 `ecl-usb-service` 前，确认原 EC-ECL Qt 应用没有打开同一个设备。
- `/dev/ttyS7` 存在，对应 UART7 的候选设备；
  - 需要根据底板设备和串口测试确认它确实是 RS485；
  - 方向控制、现有 `rk_485_ctl` 驱动状态尚未验证。
- `/dev/ttyS4`、`/dev/ttyS8`、`/dev/ttyS9` 也存在；
  - 不要仅凭设备名猜用途，后续用设备树/原理图/原始收发确认。
- 当前以 root 登录，可以直接访问这些设备；如果网关服务以后不用 root 运行，需要处理 `dialout` 组权限；
- 文件时间戳显示 `Dec 17 00:51/01:01`，与主机记录日期不同；建议检查板端 `date` 和 RTC，后续日志时间以实际校准后的时间为准。

---

## 6. 阶段 0 剩余待办

按实施步骤 1.3～1.5，下一步建议：

- [ ] 启动 VM，确认 SDK、内核源码、Linaro 工具链和 Buildroot Qt qmake 路径；
- [ ] 初始化独立仓库 `~/Linux/EC_ECL/ecl-gateway`；
- [ ] 把当前三份设计文档复制到仓库 `docs/`；
- [ ] 创建并编译 hello 内核模块；
- [ ] 在板端 `insmod`/`rmmod`，确认模块可用；
- [ ] 创建 `/mnt/nfs/ecl-gateway` 作为 NFS 调试目录；
- [ ] 补查：

```bash
date
mount | grep nfs
df -h /mnt/nfs
dmesg | tail -n 50
ip -details -statistics link show can0
```

- [ ] 记录 CAN/RS485 验证结果后，再进入阶段 1；
- [ ] 确认原 EC-ECL Qt 应用是否在运行、是否占用 `/dev/ttyACM0`。

---

## 7. 原始输出留档

### 7.1 内核

```text
[root@topeet:/mnt/nfs]# uname -a
Linux topeet 4.19.232 #1 SMP Tue Sep 15 16:37:47 CST 2026 aarch64 GNU/Linux
[root@topeet:/mnt/nfs]# cat /proc/version
Linux version 4.19.232 (topeet@ubuntu) (gcc version 6.3.1 20170404 (Linaro GCC 6.3-2017.05), GNU ld (Linaro_Binutils-2017.05) 2.27.0.20161019) #1 SMP Tue Sep 15 16:37:47 CST 2026
[root@topeet:/mnt/nfs]# uname -r
4.19.232
```

### 7.2 NFS

```text
[root@topeet:/mnt/nfs]# ls /mnt/nfs
Linux_Drive_Code  ec_ecl
```

### 7.3 网络接口

```text
1: lo: <LOOPBACK,UP,LOWER_UP> mtu 65536 qdisc noqueue state UNKNOWN mode DEFAULT group default qlen 1000
    link/loopback 00:00:00:00:00:00 brd 00:00:00:00:00:00
2: dummy0: <BROADCAST,NOARP,UP,LOWER_UP> mtu 1500 qdisc noqueue state UNKNOWN mode DEFAULT group default qlen 1000
    link/ether 12:89:d6:6b:fb:2b brd ff:ff:ff:ff:ff:ff
3: can0: <NOARP,ECHO> mtu 16 qdisc noop state DOWN mode DEFAULT group default qlen 10
    link/can
4: eth0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN mode DEFAULT group default qlen 1000
    link/ether 5a:b5:8a:31:67:8a brd ff:ff:ff:ff:ff:ff
5: eth1: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 qdisc mq state UP mode DEFAULT group default qlen 1000
    link/ether 56:b5:8a:31:67:8a brd ff:ff:ff:ff:ff:ff
6: wlan0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN mode DEFAULT group default qlen 1000
    link/ether 88:49:2d:14:34:ee brd ff:ff:ff:ff:ff:ff
7: p2p0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc mq state DOWN mode DEFAULT group default qlen 1000
    link/ether 8a:49:2d:14:34:ee brd ff:ff:ff:ff:ff:ff
```

### 7.4 串口/USB

```text
[root@topeet:/mnt/nfs]# ls -l /dev/ttyS* /dev/ttyACM* 2>/dev/null
crw-rw---- 1 root dialout 166,  0 Dec 17 01:01 /dev/ttyACM0
crw-rw---- 1 root dialout   4, 68 Dec 17 00:51 /dev/ttyS4
crw-rw---- 1 root dialout   4, 71 Dec 17 00:51 /dev/ttyS7
crw-rw---- 1 root dialout   4, 72 Dec 17 00:51 /dev/ttyS8
crw-rw---- 1 root dialout   4, 73 Dec 17 00:51 /dev/ttyS9
```

---

## 8. 备注

- 本文只记录环境，不代表 CAN、RS485、USB 服务已经验收；
- 后续每完成一个阶段，在对应文档或测试报告中追加记录，不要覆盖本文的历史信息；
- 原 EC-ECL 工程和 STM32 固件保持不修改；
- 当前阶段不要为了测试去改硬件自收发或修改 STM32 USB 固件。
