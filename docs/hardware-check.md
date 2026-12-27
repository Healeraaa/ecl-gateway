# ECL-Gateway 板端环境记录（hardware-check）

| 项目 | 内容 |
|---|---|
| 记录阶段 | 实施步骤 1.3 及后续 CAN/RS485 bring-up 记录 |
| 记录时间 | 2026-12-16 约 17:00（Asia/Shanghai）；2026-12-17 更新 |
| 板端 | `root@topeet`，SSH 登录，当前目录 `/mnt/nfs` |
| 记录内容 | 内核、NFS、网络接口、串口/USB 设备 |
| 结论 | 内核和 NFS 基础正常；CAN 已确认收发正常；RS485 bring-up 完成（RX/TX 双向及 VOFA+ RawData 显示均通过）；EC-ECL USB 身份待确认 |

> 说明：本文包含阶段 0 的环境记录和 CAN/RS485 的 bring-up 验证；正式 CAN 多帧协议、Modbus RTU/TCP 和网关验收仍在后续阶段。

---

## 1. 结论摘要

| 检查项 | 结论 | 证据 | 后续动作 |
|---|---|---|---|
| 内核版本 | **通过** | `uname -r` = `4.19.232` | 简历和项目文档中统一写 4.19.232，不要写 5.10 |
| 内核编译器 | **通过** | Linaro GCC 6.3.1 20170404 | 内核模块必须使用同一套 Linaro 6.3.1 工具链 |
| 内核架构 | **通过** | `aarch64 GNU/Linux` | 模块编译使用 `ARCH=arm64` |
| NFS 访问 | **通过（目录可见）** | `/mnt/nfs` 下有 `Linux_Drive_Code`、`ec_ecl` | 后续创建 `/mnt/nfs/ecl-gateway` 或项目同步目录；补查 `mount`/`df` |
| CAN 接口 | **基础设置和收发验证通过** | `can0` UP，`ERROR-ACTIVE`，实际 bitrate 498322；标准帧 TX/RX 已测试 | 后续按 ECL-CAN 协议使用标准 11 位 ID 0x600～0x6FF |
| RS485 接口 | **bring-up 完成；RX/TX 双向已验证通过** | 现有手动方向驱动；`rs485_test` 工具；`HELLO_RS485`/`HELLO_FROM_BOARD` 双向测试通过；VOFA+ RawData 显示通过 | 后续在 Modbus RTU 主站/网关中封装方向切换逻辑 |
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

---

## 9. 后续记录：CAN 设置与 RS485 联调（2026-12-17）

### 9.1 CAN 设置结果

执行命令：

```bash
ip link set can0 down
ip link set can0 type can bitrate 500000
ip link set can0 up
ip -details -statistics link show can0
cansend can0 123#DEADBEEF
candump -L can0
```

关键观察：

```text
rockchip_canfd fe580000.can can0: bitrate error 0.3%
can0: <NOARP,UP,LOWER_UP,ECHO> ... state UP
can state ERROR-ACTIVE (berr-counter tx 0 rx 0) restart-ms 1
bitrate 498322 sample-point 0.865
re-started bus-errors arbit-lost error-warn error-pass bus-off
0          0          0          0          0          0
```

`candump -L can0` 看到：

```text
(1797517652.985503) can0 00000456#1122334455667788
(1797517656.019839) can0 00000456#1122334455667788
(1797517656.801885) can0 00000456#1122334455667788
```

分析：

- 请求 500000 bit/s，实际 498322 bit/s，误差 0.3%，属于 Rockchip CAN 时钟分频的常见结果，通常可以接受；
- 接口 UP、`ERROR-ACTIVE`，tx/rx 错误计数为 0，bus-errors/bus-off 计数为 0，当前没有总线错误；
- `candump` 看到 `0x456` 帧，说明板端从总线接收帧的通路是通的；
- `cansend can0 123#DEADBEEF` 是标准 11 位 ID，而 `00000456` 使用 8 位十六进制 ID，**看起来是扩展帧**；需要确认这是 USB-CAN 分析仪发出的扩展帧，还是总线上的其他节点；
- `cansend` 执行在 `candump` 之前，因此没抓到 `0x123` 不能说明发送失败；
- 目前还不能确认板端 TX 是否被 PC 侧看到，下一步需要同时开抓包再发送。

下一步验证：

```bash
# 终端 A：先开始抓包
candump -L can0

# 终端 B：再发送
cansend can0 123#DEADBEEF
ip -details -statistics link show can0
dmesg | tail -n 20
```

检查：

- PC 侧分析仪是否配置为 **标准 11 位帧**，是否过滤了扩展/标准帧；
- 如果 PC 能看到 `0x123#DEADBEEF`，CAN TX 验证通过；
- 如果 `can0` 的 TX errors/dropped 增加、出现 bus-off 或 error-pass，再检查终端电阻、CAN_H/CAN_L、共地和另一个节点的 ACK；
- 后续 ECL-Gateway 协议使用 **标准 11 位 ID 0x600～0x6FF**，测试时请将 USB-CAN 分析仪切换到标准帧模式。

补充（用户确认）：CAN 发送也已测试通过，CAN 基础收发验证通过。

### 9.2 RS485 联调：已定位为现有驱动的手动方向切换

2026-12-17 在板端只读检查到：

- 内核源码：`drivers/misc/485_ctrl/rs485_ctl.c`；
- 平台驱动：`rs485-ctl-gpio`，绑定设备 `rk-485-ctl`；
- misc 设备：`/dev/rs485_ctl`；
- 驱动 probe 时执行 `gpio_direction_output(ctrl_gpio, 1)`；
- `/sys/kernel/debug/gpio` 显示：

  ```text
  gpiochip0: GPIOs 0-31, parent: platform/fdd60000.gpio, gpio0:
   gpio-22  (                    |rs485_ctl           ) out hi
  ```

- `/dev/rs485_ctl` 权限为 `root:root 0600`，当前用 root 操作；
- 驱动只有 `.open` 和 `.unlocked_ioctl`，没有 `.read`/`.write`，也没有与 tty 的 TX 完成事件联动。

驱动接口（源码中定义）：

| 常量 | 值 | 用途 |
|---|---|---|
| `CMD_SWITCH_STATE` | 0 | `ioctl(fd, 0, arg)`；arg=0 接收，arg=1 发送 |
| `CMD_GET_STATE` | 1 | `ioctl(fd, 1, &state)`；读取当前方向 |

**根因判断：**

- 这块板默认 BOM 为软件方向控制，现有驱动在 probe 时把 GPIO0_C6 置为高，也就是**默认发送模式**；
- 当前 GPIO 状态确实为 `out hi`，接收器处于关闭状态；
- 如果直接向 `/dev/ttyS7` 写数据或等待 PC 发数据，而没有先通过 `/dev/rs485_ctl` 切换方向，板端就无法在接收模式下工作；
- 该驱动只是“手动 GPIO 开关”，不会自动在 `write` 前拉高、发送完成后拉低。

因此：**当前没有正常通信，优先就是方向没有切到接收/发送时序没有管理。** 这属于驱动使用方式问题，不是必须改硬件。

正确的最小测试顺序：

1. 先设置接收：

   ```c
   int dir_fd = open("/dev/rs485_ctl", O_RDWR);
   ioctl(dir_fd, 0, 0);   /* 0 = receiver */
   ```

   然后用 PC 的 USB-RS485 发数据，板端从 `/dev/ttyS7` 读；如果板端能收到，说明 A/B、tty 映射、串口参数和接收路径都正常。

2. 再测试发送：

   ```c
   ioctl(dir_fd, 0, 1);           /* 1 = sender */
   write(tty_fd, frame, length);
   tcdrain(tty_fd);               /* 等 UART 输出发送完 */
   ioctl(dir_fd, 0, 0);           /* 切回 receiver */
   ```

   注意：不要在 `write` 后立刻切回接收，否则可能截断最后一个字节；也应该用 `tcdrain`，不要用固定短延时硬凑。若用逻辑分析仪/示波器，检查 DE 是否覆盖整个发送帧后再拉低。

3. 检查串口和接线（如果设置方向后仍不通）：

   - `/dev/ttyS7` 是否对应 UART7/RS485（当前查到 `fe6b0000.serial`）；
   - PC 端 115200、8N1、无流控；
   - A+ 对 A+、B− 对 B−；不确定时交换 A/B；
   - 共地；必要时加 120 Ω 终端。

**结论：**

- 现有 `rs485_ctl` 驱动存在且已绑定，**不需要重复写一个同样的 GPIO 驱动**；
- 新项目应用层必须管理方向，或者后续评估一个真正与 UART TX 完成事件联动的自动方向驱动；
- 在 CAN 多帧模块和协议模拟器继续推进的同时，RS485 先按上述 ioctl 测试；暂不需要改硬件自收发。

### 9.3 实测结果（2026-12-17）

测试工具：

- 源码：`06.ECL-Gateway/tools/rs485_test.c`；
- 板端 NFS：`/mnt/nfs/ecl-gateway/rs485_test`；
- 交叉编译：Buildroot GCC 10.3.0（aarch64-buildroot-linux-gnu-gcc）；
- PC USB-RS485：COM17（FTDI USB Serial Port），115200 8N1。

实测步骤和结果：

1. `/mnt/nfs/ecl-gateway/rs485_test state`
   - 结果：`rs485 direction = 1 (TX)`，与驱动 probe 默认置高一致。
2. `/mnt/nfs/ecl-gateway/rs485_test dir 0`
   - 结果：`rs485 direction set to 0 (RX)`。
3. 板端执行 `rs485_test rx 5000`，PC 通过 COM17 发送 `HELLO_RS485\n`
   - 结果：板端收到 12 字节：
     `48 45 4C 4C 4F 5F 52 53 34 38 35 0A`
   - 即 ASCII `HELLO_RS485\n`。
4. 板端执行 `rs485_test tx HELLO_FROM_BOARD`
   - 结果：PC COM17 收到 `HELLO_FROM_BOARD`，共 16 字节；
   - 板端日志显示 `gpio set value 1 success` → `TX drained` → `gpio set value 0 success`。
5. `dmesg` 出现：
   `of_dma_request_slave_channel: dma-names property ... missing or empty`
   `ttyS7 - failed to request DMA, use interrupt mode`
   - 这是 UART DMA 未配置、改用中断模式的提示，不影响本次通信。
6. 上位机显示确认：
   - VOFA+ 使用 `FireWater` 时没有把 `HELLO_FROM_BOARD` 当普通 ASCII 显示；
   - 切换为 **RawData** 数据引擎后，PC 正常收到板端发送的 `HELLO_FROM_BOARD`。

结论：

- 根因确认：现有方向驱动默认是 TX，之前没有切换到 RX，导致 PC→板端接收不到；
- 使用 `/dev/rs485_ctl` 手动切换，并在发送后 `tcdrain` 再切回接收，可以正常双向通信；
- `/dev/ttyS7`、A/B 接线、115200 8N1 参数和 USB-RS485 适配器均验证通过；
- VOFA+ 的显示问题已定位为数据引擎选择问题，使用 RawData 后正常；
- 不需要修改 STM32 固件，也不需要改硬件自收发；
- 正式网关中把这段方向切换逻辑封装进 RS485/Modbus 管理模块即可。
- **RS485 bring-up 到此收尾**；正式 Modbus RTU/TCP 集成按实施步骤第 7 阶段继续。

### 9.4 CAN 节点模拟器与真实 USB-CAN 联调（2026-12-19）

测试工具：

- `06.ECL-Gateway/tools/can_node_sim.py`；
- 模拟器测试：`tests/test_can_node_sim.py`；
- 协议测试：`tests/test_proto.py`。

测试设备：

- USB-CAN 分析仪：LC/艾尔赛 USB-CAN 分析仪（VID `2E3C` / PID `5750`），配套上位机 `CAN_LIN_Tool V5.0`；
- USB-CAN 在 Windows 上枚举为 COM16（USB CDC + HID 复合设备，上位机使用 CDC 串口）；
- USB-RS485 是 COM17，不要和 CAN 混用；
- 板端 `can0` 波特率 500 kbit/s；
- 模拟器串口参数 9600 8N1、无流控；使用前关闭 `CAN_LIN_Tool` 释放 COM16。

从厂商 EXE 和总线抓帧确认的 LC 20 字节定长协议：

```text
byte 0        : 0x01
bytes 1..8    : 8 字节 ID 字段；标准帧 ID 在低 4 字节（小端）
bytes 9..10   : 帧属性；标准数据帧为 0x00 0x00
byte 11       : DLC（ECL-CAN 为 8）
bytes 12..19  : 8 字节 CAN 数据
```

- 发送 20 字节 `01 23 01 00 00 00 00 00 00 00 00 08 11..88`，板端 `candump` 收到 `can0 123#1122334455667788`；
- 板端发送 `cansend can0 124#A1B2C3D4E5F60708`，COM16 返回 20 字节 `01 24 01 00 00 F9 FF FF FF 00 00 08 A1..08`；接收帧 ID 字段后 4 字节为 `F9 FF FF FF`，解析标准帧只取低 4 字节。
- `python-can` 不能直接驱动该厂商协议，因此模拟器增加了 `--transport lc-serial`，依赖 pyserial。

已验证（离线，不依赖 USB-CAN 硬件）：

1. `python -m tools.can_node_sim --transport loopback --loopback-length 300`
   - host→node 和 node→host 均完成，window=4；输出长度、SHA-256、CRC32、elapsed_ms。
2. `--loopback-length 8211 --window 1`
   - 多窗口和 seq 回绕通过。
3. 丢包注入：
   - `--drop-ack-once`：ACK 丢失后重传恢复；
   - `--drop-cts-once`：CTS 丢失后 FIRST 重传和 CTS 重发恢复；
   - `--drop-cont-once`：CONT 丢失后 NACK/重传恢复。
4. 自动测试：Windows Python 3.12 和 VM Python 3.6.9 均通过 38 项（29 个协议 + 9 个模拟器）。
5. 回归修复：重复 ACK 不应被发送方当作新进度，否则会放大窗口重传；已加入 300 字节/window4/ACK 丢失测试。

真实 USB-CAN 多帧实测：

1. **host→node 10 字节多帧**：
   - 板端发送 FIRST `cansend can0 610#1000000A01020304`、CONT `cansend can0 610#200105060708090A`；
   - PC 模拟器收到并完成 10 字节重组；
   - 板端 `candump` 抓到模拟器发出的 CTS `611#8101040000000000` 和最终 ACK `611#8202040000000000`。
2. **node→host 10 字节主动发送**：
   - PC 模拟器使用 `--transport lc-serial --send-hex 0102030405060708090A`；
   - 板端测试脚本周期性发 host CTS/ACK，模拟器发送 FIRST `611#1000000A01020304`、CONT `611#200105060708090A`，并记录 TX complete；
   - 这里的板端 CTS/ACK 是测试用循环，不是最终 host 实现。

结论：步骤 3.3 的真实 USB-CAN 多帧收发验证通过；模拟器既可作为 node 接收 host 的多帧消息，也可主动向 host 发送多帧消息。

## 10. 内核模块 `/dev/ecl_can` 基础验证（2026-12-19）

实现：

- `kernel/ecl_can/ecl_can.c`：misc 字符设备、open/release、基础 read/write/poll/ioctl、`ifname` 模块参数；
- `kernel/ecl_can/ecl_can_uapi.h`：`ecl_can_addr`、`ecl_can_stats` 和 `ECL_CAN_IOC_*`；
- `tools/ecl_can_test.c`：基础接口测试程序。

构建：

```bash
export KDIR=~/Linux/EC_ECL/rk356x_linux/kernel
export CROSS_COMPILE=~/Linux/EC_ECL/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-
cd ~/Linux/EC_ECL/ecl-gateway
make -C "$KDIR" M="$PWD/kernel/ecl_can" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" modules
```

项目根目录也提供快捷目标：`make` 编译模块并复制到 `/home/nfs/ecl-gateway/ecl_can.ko`，`make clean` 清理本地产物。

构建结果 `vermagic: 4.19.232 SMP mod_unload aarch64`；部署到 NFS：

- `/mnt/nfs/ecl-gateway/ecl_can.ko`（板上路径）
- `/mnt/nfs/ecl-gateway/ecl_can_test`

板端结果：

```text
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
[8619.218327] ecl_can: loaded, /dev/ecl_can ready (ifname=can0)
crw-rw---- 1 root root 10, 53 /dev/ecl_can

/mnt/nfs/ecl-gateway/ecl_can_test
GET_CHANNEL default: node=0 session=0
SET/GET_CHANNEL: node=1 session=3
invalid SET_CHANNEL rejected with EINVAL
GET_STATS: zeroed
SET_TIMEOUT/SET_WINDOW/SET_RETRIES: ok
read/write/poll basic behavior: EAGAIN/0
PASS

rmmod ecl_can
[8619.334226] ecl_can: unloaded
ls: cannot access '/dev/ecl_can': No such file or directory
```

结论：步骤 4.1 的字符设备、channel 分配/释放、基础 ioctl 和模块加载/卸载验证通过。

> 5.2 实现 `write` 后，`ecl_can_test` 已改为只验证 read/poll；5.3 后 `read` 默认阻塞，该工具用 `O_NONBLOCK` 打开以验证空队列 `-EAGAIN`。上面输出中的 write EAGAIN 属于 4.1 阶段的历史记录。

## 11. CAN 接收与统计验证（4.2，2026-12-20）

> 注意：本节 4.2 阶段使用任意 8 字节 0x601 帧验证原始接收链路。5.1 引入协议编解码后，任意数据会判为未知帧；验收请使用合法 FIRST/CONT/控制帧。

实现：

- `kernel/ecl_can/ecl_can.c`：`dev_get_by_name`、`netdevice_notifier`、`can_rx_register(0x600, 0x700)`、环形接收队列、workqueue、每 channel 统计；
- `tools/ecl_can_stats_test.c`：接收统计测试工具；
- CAN 回调只拷贝 `can_frame` 入队，workqueue 校验 classic CAN、DLC=8、`dir=1` 并按 node/session 更新统计。

PC 分析仪发帧验证（板端 `can0` UP，模块使用默认 `ifname=can0`）：

```text
# 板端启动测试，保持 /dev/ecl_can fd 打开并等待 2.5s
/mnt/nfs/ecl-gateway/ecl_can_stats_test 0 0 2500 1 > /tmp/ecl_stats_pc.log 2>&1 &

# PC 通过 USB-CAN 分析仪（COM16）发送标准帧
0x601#1122334455667788
0x600#1122334455667788

# 板端读取结果
node=0 session=0 wait_ms=2500
before: rx_frames=0 rx_messages=0 length_errors=0 dropped=0
after: rx_frames=1 rx_messages=0 length_errors=0 dropped=0
PASS: rx_frames=1 expected=1
```

- PC 只发 0x600 时：`rx_frames=0`、`PASS: rx_frames=0 expected=0`；
- PC 发送 DLC=2 的 0x601 帧时：`length_errors=1`，`rx_frames=0`；
- 加载后 `/proc/net/can/rcvlist_fil` 出现一条 `can0 600 00000700 ... ecl_can` 接收项；
- can0 down 时 dmesg 出现 `ecl_can: detached from can0`，接收项消失；can0 up 后出现 `attached to can0`，接收项恢复；
- 模块在 can0 down 时加载：打印 `can0 is not up yet` 并等待；can0 up 后自动 attach；
- 连续 3 次 `rmmod/insmod`、can0 down 状态卸载、`ifname=can1` 不存在时加载均正常，无 WARN/BUG/Oops；
- 本板用 `cansend` 自己发送 0x601 时，本地回环会使 candump/驱动看到两次，故验收使用 PC 分析仪从总线外部发送，统计为 1。

说明：`rx_messages` 是完整消息数，当前阶段尚未实现消息重组和 `read()`，所以保持 0；`rx_frames` 是帧级计数。

## 12. 帧编解码验证（5.1，2026-12-22）

实现：

- `kernel/ecl_can/ecl_can_codec.h`：
  - `ecl_can_build_can_id` / `ecl_can_parse_can_id`；
  - FIRST/CONT/CTS/ACK/NACK/ABORT 编解码；
  - `ecl_can_decode_result` 区分非法 channel、非法帧、非法长度和非法序号；
- `kernel/ecl_can/ecl_can.c`：接收 workqueue 调用解码函数并更新统计；
- `tools/ecl_can_codec_test.c`：编解码单元测试。

编解码单元测试：

```text
ok: build CAN ID
...
ok: build CAN ID rejects node 16
PASS: all codec checks
```

VM 主机和 RK3568 板端均通过 31 项检查，覆盖：

- CAN ID 构造/解析和越界、CAN flags；
- FIRST/CONT 编解码、短 FIRST 补零；
- CTS/ACK/NACK/ABORT 编解码；
- DLC、未知帧、total_len、FIRST seq、CTS status、window、ABORT 字段等非法情况。

板端真实 CAN 帧验证（PC USB-CAN 分析仪发送）：

```text
合法 FIRST + CONT + ACK（另加一个 0x600 host 帧）：
before: rx_frames=0 rx_messages=0 length_errors=0 seq_errors=0 dropped=0
after:  rx_frames=3 rx_messages=0 length_errors=0 seq_errors=0 dropped=0

非法帧组：
- FIRST total_len=0
- FIRST seq=1
- 未知类型 0x30
- CTS status=1
- DLC=2
after:  rx_frames=0 rx_messages=0 length_errors=2 seq_errors=1 dropped=2
```

结论：5.1 的帧编解码和错误分类接入接收路径后验证通过。`rx_messages` 仍为 0，消息重组在 5.3 实现；完整的 CONT 期望 seq 校验也在 5.3 加入。

## 13. host→node 发送验证（5.2，2026-12-22）

PC 节点模拟器：

```text
python -m tools.can_node_sim --transport lc-serial --port COM16 \
    --node 0 --session 0 --window 4 --duration-s 60 --log-frames
```

板端发送工具：

```text
/mnt/nfs/ecl-gateway/ecl_can_tx_test 0 0 <长度>
```

正常发送结果：

| 长度 | tx_frames | tx_messages | 耗时 |
|---|---:|---:|---:|
| 1 字节 | 1 | 1 | 3 ms |
| 4 字节 | 1 | 1 | 15 ms |
| 5 字节 | 2 | 1 | 28 ms |
| 10 字节 | 2 | 1 | 26 ms |
| 100 字节 | 17 | 1 | 75 ms |
| 8211 字节 | 1369 | 1 | 5433 ms |

8211 字节时节点的 `RX complete` 也记录了对应长度，且 board 统计 `rx_frames=343`（CTS + 各窗口 ACK）。

窗口流控也验证了 window=1：100 字节消息成功，`tx_frames=17`、耗时约 257 ms。

丢包恢复：

- `--drop-cts-once`：`write` 成功，`tx_frames=3`、`retries=1`、`cts_timeouts=1`；
- `--drop-ack-once`：`write` 成功，`tx_frames=3`、`retries=1`、`ack_timeouts=1`；
- `--drop-cont-once`：`write` 成功，`tx_frames=3`、`retries=1`、`ack_timeouts=1`。

无节点响应：

```text
FAIL: write returned -1 errno=110 in 412 ms
tx_messages=0 tx_frames=4 retries=3 cts_timeouts=4
```

说明：发送路径使用 CAN 核心 `alloc_can_skb()` + `can_send(skb, 0)`，不启用本地回环；接收线程处理节点控制帧并唤醒 `write`。`rx_messages` 仍为 0，5.3 实现 node→host 重组。

## 14. node→host 接收验证（5.3，2026-12-23）

环境：

- 板端 `ecl_can` 模块 5.3，`can0` 500 kbit/s；
- PC USB-CAN 分析仪 COM16，节点模拟器 `--node 0 --session 0 --window 4`；
- 板端接收工具：`/mnt/nfs/ecl-gateway/ecl_can_rx_test`。

PC 主动发送命令示例：

```text
python -m tools.can_node_sim --transport lc-serial --port COM16 \
    --node 0 --session 0 --window 4 --duration-s 30 \
    --send-length 100 --send-delay-ms 2000 --log-frames
```

板端读取：

```text
/mnt/nfs/ecl-gateway/ecl_can_rx_test 0 0 100 10000
```

完整消息验证：

| 长度 | PC TX 耗时 | 板端 read CRC32 |
|---|---:|---|
| 1 字节 | 16 ms | `fd6d930a` |
| 4 字节 | 16 ms | `1ace8a85` |
| 5 字节 | 32 ms | `470b99f4` |
| 6 字节 | 31 ms | `b6cb3598` |
| 100 字节 | 93 ms | `391deec6` |
| 8211 字节 | 5438 ms | `b86ba9cc` |
| 16384 字节 | 10828 ms | `04dc1a8c` |

PC 侧打印的 CRC32 与板端 `read` 打印的 CRC32 均一致；5 字节用例使用 `--send-hex 0102030405`，其余大长度使用 `--send-length` 的固定模式 payload。

读语义与容错：

- 100 字节、`short` 模式：第一次读取返回 `-EMSGSIZE`，消息保留，随后完整读取成功；
- 100 字节、`nonblock` 模式：空队列读取返回 `-EAGAIN`，随后等待并读取成功；
- 100 字节、`block` 模式：直接阻塞在 `read`，消息到达后读取成功；
- 默认 `full` 模式通过 `poll` 等待消息；
- window=1：100 字节 node→host 接收成功，PC 发送耗时约 265 ms；
- 仅发送 FIRST：500 ms 后重组超时，统计为 `rx_frames=1`、`dropped=1`；
- CONT 序号错误：`seq_errors=1`，发送正确 CONT 后恢复并完成，`rx_messages=1`；
- FIRST 重发：只产生一条完整消息；
- CONT 重发：重复帧不会产生重复消息，`rx_frames=4`、`rx_messages=1`。

## 15. v0.1 双向收发与验收（5.4，2026-12-23）

测试环境：

- 板端 `ecl_can` 模块 5.3，`can0` 500 kbit/s；
- PC 节点模拟器 `--node 0 --session 0`，COM16，pyserial 3.5；
- 板端工具：`ecl_can_tx_test`、`ecl_can_rx_test`、`ecl_can_stats_test`、`ecl_can_test`。

双向矩阵：

- host→node：
  - 1/4/5/6/100/8211/16384 字节均成功；
  - 6 字节：`tx_frames=2`、写入耗时 34 ms；
  - 16384 字节：`tx_frames=2731`、写入耗时约 10.8 秒，PC 节点重组完整；
- node→host：
  - 1/4/5/6/100/8211/16384 字节均成功；
  - `read` 长度和 CRC32 与 PC 发送内容一致；
  - 16384 字节耗时约 10.8 秒。

window=1：

- host→node 100 字节正常流程成功；
- host→node 100 字节 `--drop-ack-once`：`tx_frames=18`、`retries=1`、`ack_timeouts=1`，写入耗时 362 ms，最终成功；
- node→host 100 字节 window=1 成功，PC 发送耗时约 265 ms。

读语义：

- `read` 短 buffer 返回 `-EMSGSIZE` 且保留消息；
- `O_NONBLOCK` 空读返回 `-EAGAIN`；
- `poll` 在完整消息到达后返回可读；
- 阻塞 read 在消息到达后返回。

生命周期：

```text
rmmod: can't unload module 'ecl_can': Resource temporarily unavailable
...
read len=5 crc32=470b99f4
[ 2392.108043] ecl_can: detached from can0
[ 2392.134085] ecl_can: unloaded
[ 2392.162960] ecl_can: attached to can0
[ 2392.163037] ecl_can: loaded, /dev/ecl_can ready
```

阻塞 read 期间模块因 fd 引用无法卸载，但 `rmmod` 立即返回、不会卡死；read 完成并关闭 fd 后模块成功卸载，随后重新加载正常。

重传/统计汇总：

- window=4 注入 CTS/ACK/CONT 各丢失一次：均重试 1 次后成功；
- 无节点响应：`write` 返回 `-ETIMEDOUT`，`tx_frames=4`、`retries=3`、`cts_timeouts=4`；
- 重组超时：`rx_frames=1`、`dropped=1`；
- CONT 乱序：`seq_errors=1`，补发正确 CONT 后恢复；
- 4.1 基础测试、5.1 合法/非法帧统计、Python 38 项单测通过。

## 16. 6.1 最终 ACK 丢失与重复交付验证（2026-12-24）

环境：板端 6.1 模块、`can0` 500 kbit/s、PC 节点模拟器 COM16、pyserial 3.5。

PC 端新增丢包注入：

```text
python -m tools.can_node_sim --transport lc-serial --port COM16 \
    --node 0 --session 0 --window 4 --duration-s 15 \
    --send-length 10 --send-delay-ms 1000 \
    --drop-incoming-ack-once --log-frames
```

`--drop-incoming-ack-once` 会丢弃 node 侧收到的第一个 host ACK。

多帧最终 ACK 丢失：

- 发送 10 字节消息（FIRST + CONT1），host 最终 ACK 被丢弃；
- node 重发 CONT1，host 完成缓存判定为最后窗口重复帧并重发最终 ACK；
- PC 日志显示 node `TX complete: len=10 ... elapsed_ms=140`；
- 板端统计：`rx_frames=3`、`rx_messages=1`、`seq_errors=0`、`dropped=0`。

单帧最终 ACK 丢失：

- 发送 4 字节单帧，host 单帧 ACK 被丢弃；
- node 重发 FIRST，host 缓存 payload 匹配后重发 ACK；
- PC 日志显示 node `TX complete: len=4 ... elapsed_ms=125`；
- 板端统计：`rx_frames=2`、`rx_messages=1`、`dropped=0`。

其他回归：

- 100 字节正常接收：`read` 长度 100、CRC32 `391deec6`，PC/node 一致；
- 连续发送两个不同单帧：`rx_frames=2`、`rx_messages=2`，缓存未误判；
- Python 协议/模拟器测试 39 项通过。

## 17. 6.2 多通道并发与隔离验证（2026-12-25）

环境：板端 6.2 模块、`can0` 500 kbit/s、COM16、pyserial 3.5。

`max_channels` 参数：

```text
insmod /mnt/nfs/ecl-gateway/ecl_can.ko max_channels=2
```

同时打开两个 channel 后，第 3 次 open 返回：

```text
open /dev/ecl_can: No space left on device
```

前两个 channel 的统计测试正常结束。

重复绑定：

```text
holder: /mnt/nfs/ecl-gateway/ecl_can_stats_test 1 0 5000 0
second: /mnt/nfs/ecl-gateway/ecl_can_rx_test 1 0 1 1000
SET_CHANNEL: Device or resource busy
```

host→node 并发（PC 多节点模拟器：`can_multi_node_sim.py`）：

| 端点 | 发送长度 | 结果 |
|---|---:|---|
| node1/session0 | 100 | PASS，PC 收到 len=100 |
| node2/session1 | 50 | PASS，PC 收到 len=50 |
| node1/session0 | 40 | PASS，PC 收到 len=40 |
| node1/session1 | 80 | PASS，PC 收到 len=80 |
| node1/session0 | 30 | PASS，PC 收到 len=30 |
| node2/session0 | 60 | PASS，PC 收到 len=60 |

node→host 并发（PC 原始帧发送）：

| 端点 | 接收 payload | 结果 |
|---|---|---|
| node1/session0 | `11` | 仅该 channel 收到 |
| node2/session1 | `22` | 仅该 channel 收到 |
| node1/session0 | `33` | 仅该 channel 收到 |
| node1/session1 | `44` | 仅该 channel 收到 |

PC 多节点模拟器命令：

```text
python -m tools.can_multi_node_sim --endpoints 1:0,2:1 --port COM16 --duration-s 10
```

Python 协议/模拟器测试 42 项通过。

## 18. 6.3 故障与生命周期验证（2026-12-27）

### CAN down/up

保持 `ecl_can_rx_test` 的 channel 打开，执行：

```text
ip link set can0 down
ip link set can0 type can bitrate 500000
ip link set can0 up
```

dmesg 出现 `ecl_can: detached from can0` 后重新 `attached to can0`；down 期间 `ecl_can_tx_test` 输出：

```text
FAIL: write returned -1 errno=100 in 0 ms
tx_messages=0 tx_frames=0 ... can_tx_errors=1
```

up 后新打开的 channel 发送 32 字节成功，且 down/up 期间保持打开的接收 channel 仍收到后续节点帧（payload `0x55`）。

### 接口卸载/重新注册

```text
echo fe580000.can > /sys/bus/platform/drivers/rockchip_canfd/unbind
echo fe580000.can > /sys/bus/platform/drivers/rockchip_canfd/bind
ip link set can0 type can bitrate 500000
ip link set can0 up
```

unbind 后 dmesg 记录 `ecl_can: detached from can0`，bind 并 up 后重新 `attached to can0`；原 channel 仍可读到 payload `0x77`。

### 反复加载卸载

```text
for i in 1 2 ... 20; do
    rmmod ecl_can
    insmod /mnt/nfs/ecl-gateway/ecl_can.ko
done
```

20 轮全部成功，最终 `/dev/ecl_can` 存在、`can0` UP；`dmesg` 未出现 WARNING/BUG/Oops/Call Trace。

### bus-off 统计

- 板端 250 kbit/s、PC 分析仪 500 kbit/s 时，`can0` 进入 error-warning/error-passive，但 `rockchip_canfd` 的错误恢复行为使 bus-off 未能稳定触发；
- 使用临时测试模块将 `can_stats.bus_off` 增加 2 并触发 `NETDEV_CHANGE`，统计文件读取结果为：

```text
before: ... bus_off_events=0
after:  ... bus_off_events=2
```

- `kmemleak` 在板端不存在；`/proc/slabinfo` 可读；
- Python 协议/模拟器测试 42 项通过。

## 19. 6.4 测试矩阵（CAN-01～CAN-14，2026-12-27）

### 长度与双向完整性

- host→node：
  - 7 字节：`tx_frames=2`，写入 19 ms，PC 重组 len=7；
  - 300 字节：`tx_frames=51`，写入 214 ms，PC 重组 len=300；
  - 1/4/5/6/100/8211/16384 字节的既有测试均保留；
- node→host：
  - 7 字节：`read` len=7、CRC32 与 PC 一致；
  - 300 字节：`read` len=300、CRC32 与 PC 一致；
  - 8211/16384 字节覆盖 seq 回绕（1369/2731 帧）。

### NACK / ABORT

使用 `tools/can_fault_node_sim.py` 将首个 CTS 替换为故障：

```text
--mode nack:  write 成功，tx_frames=18、retries=1、nacks=1
--mode abort: write 失败，errno=125（-ECANCELED），tx_messages=0、tx_frames=1
```

### CAN-01～CAN-14 汇总

| 用例 | 结论 |
|---|---|
| CAN-01 模块加载/卸载 | 20 轮通过，无 WARNING/BUG/Oops |
| CAN-02 1/4 字节 | 双向通过 |
| CAN-03 5/6/7 字节 | 双向通过 |
| CAN-04 100/300/8211/16384 字节 | 双向通过，CRC/长度一致 |
| CAN-05 seq 回绕 | 8211/16384 通过 |
| CAN-06 window 1/4 | 双向通过，ACK 及重试正常 |
| CAN-07 丢帧/超时 | CTS/ACK/CONT 丢失重试成功；无节点超时返回 `-ETIMEDOUT` |
| CAN-08 NACK/ABORT | NACK 重试成功；ABORT 返回 `-ECANCELED` |
| CAN-09 多 channel | node/session 隔离通过 |
| CAN-10 down/up | 写入返回 `-ENETDOWN`，up 后恢复 |
| CAN-11 bus-off | 注入 `can_stats.bus_off +2` 后 `bus_off_events=2`；硬件 bitrate 失配未稳定进入 bus-off |
| CAN-12 read 语义 | 短 buffer、O_NONBLOCK、poll 通过 |
| CAN-13 卸载等待者 | 阻塞 read 时 rmmod 返回 EBUSY，不卡死；read 退出后可卸载 |
| CAN-14 压力 | 1 小时双向连续收发通过 |

### 1 小时双向压力

- 板端 channel1 循环 `ecl_can_tx_test 1 0 300`：`TX_PASS=16484`、`TX_FAIL=0`；
- 板端 channel2 循环 `ecl_can_rx_test 2 0 300 5000`：`RX_PASS=1798`、`RX_FAIL=0`；
- PC 模拟器统计：node1s0 RX complete 16484、node2s0 TX complete 1798；
- PC 侧 4 条 `TX failed` 均发生在板端 3600 秒循环已停止后的收尾 5 秒；
- 压力期间及结束检查 dmesg 无 WARNING/BUG/Oops；
- 本轮未执行 24h 连续压测，按项目步骤先以 1 小时缩短验证。

## 20. 7.1 原 EC-ECL 解析器复用验证（2026-12-27）

### 来源与哈希

从原工程 `02.原本工程资料/EC_ECL_RK3568_Full_QT/protocol/` 原样复制到新仓库 `protocol/`，原工程未修改：

```text
protocol/protocol_parser.cpp  4c7a723fcdd135661e5dcf84cba68a6948e51aa1eba9de8f403e5fbdc44bb404
protocol/protocol_parser.hpp  dd57391064a55e2cce7322f4adbd5613901595130689e605348b01fdf6043ae7
protocol/crc16.cpp             3fd7782300366d773b0403aefb7c984798469b4fa1762cfe4959e38cafe65e26
protocol/crc16.hpp             65425f55217effb18b2933a7c9e8ab723873d8d93f1c9a4ca1ae703e2b1265a5
```

来源、原路径和复用边界记录在 `protocol/README.md`。

### 编译与运行

```bash
cd ~/Linux/EC_ECL/ecl-gateway
make -C protocol clean test
```

输出：

```text
protocol_parser_test: PASS
```

另用 `-fsanitize=address,undefined` 编译运行，结果同为 `protocol_parser_test: PASS`。

### 测试覆盖

- 原工程 `protocol_test.cpp` 的 IV 构造帧（0.1/1.2/0.2/1.3）并逐字节 feed；
- 垃圾前缀、保留跨 feed 的 `0x55` 同步字节；字段值、ECL 帧、未知设备统计；
- 最大 8211 字节帧、2048 个 float、7 字节分块 feed；
- CRC16-CCITT-FALSE 已知向量 `"123456789"` → `0x29B1`；
- CRC 错误、帧尾错误、长度过短、样本数/长度不匹配的统计，以及随后有效帧的恢复。

## 21. 7.2 ecl-usb-service 验证（2026-12-27）

### 构建

```bash
cd ~/Linux/EC_ECL/ecl-gateway
make -C usb-service clean all
```

Ubuntu 上生成 x86-64 `build/ecl-usb-service`；使用 RK3568 Buildroot 工具链交叉编译生成 aarch64 版本并复制到 `/home/nfs/ecl-gateway/ecl-usb-service`，板端执行 `--version` 输出：

```text
ecl-usb-service 0.3.0
```

板端当前没有枚举到 `/dev/ttyACM*`，真实仪器读取留到 7.3；7.2 用 PTY 模拟串口完成服务逻辑和重连验证。

板端无设备启动验证：

```bash
timeout 2 /mnt/nfs/ecl-gateway/ecl-usb-service \
  --device '/dev/ttyACM*' --socket /tmp/ecl-usb-test.sock \
  --reconnect-ms 100 --stats-interval-ms 0
```

输出包含：

```text
ecl-usb-service: listening on /tmp/ecl-usb-test.sock for /dev/ttyACM* at 115200 baud
ecl-usb-service: open device failed (1): no device matches /dev/ttyACM*
ecl-usb-service: stopping: valid_frames=0 crc_errors=0 length_errors=0 footer_errors=0 disconnects=0
```

服务收到 `timeout` 的 SIGTERM 后退出并删除了 socket；这证明板端 aarch64 可执行文件可启动，缺失设备时不会崩溃。

### 集成测试

```bash
python3 -m unittest discover -s tests -p 'test_ecl_usb_service.py' -v
```

结果：

```text
Ran 1 test ... OK
```

测试覆盖：

- 设备不存在时服务仍启动，socket 可连接并收到 `hello`/`stats`（`connected=false`）；
- 通过 `--device <tmp>/ttyACM*` + 符号链接 PTY 模拟设备出现与重枚举；
- 有效 EC-ECL 帧转 JSON `ecl_frame`，验证 `device_id`、`sample_frequency_hz`、`timestamp_ms`、`values`；
- 连续两帧一次写入、客户端断开后仍继续解析、两个客户端同时收到广播；
- CRC、帧尾、长度错误的 `stats` 计数；
- 关闭 PTY master 并移除设备路径后 `disconnects` 增加，换成新 PTY 后 `reconnects` 增加并恢复收帧；
- `SIGTERM` 后服务正常退出并删除 socket。

`ASan/UBSan` 构建下同一集成测试也通过；全部 Python 测试共 43 项通过。

## 22. 7.3 真实仪器与 USB 重枚举联调（2026-12-27）

### 真实设备

- 设备节点：`/dev/ttyACM0`；
- dmesg：

```text
usb 2-1: New USB device found, idVendor=0483, idProduct=5740
usb 2-1: Product: STM32 Virtual ComPort
cdc_acm 2-1:1.0: ttyACM0: USB ACM device
```

- 串口配置：115200 8N1，非阻塞 raw；
- 原 EC-ECL Qt 进程：未运行（`ps | grep -E 'ec_ecl|qt'` 无输出）；
- 没有修改原 Qt 工程或 STM32 固件。

STM32 默认不主动发流，按原 Qt 工程默认配置参数发送：

```bash
printf 'ceiod:0,2,3,1,3\nceiof:0.000000,0.000000,500.000000,-500.000000,30.000000,3.000000\n' > /dev/ttyACM0
```

### 真实数据

板端运行：

```bash
nohup /mnt/nfs/ecl-gateway/ecl-usb-service \
  --device /dev/ttyACM0 --socket /run/ecl-gateway/usb.sock \
  --stats-interval-ms 1000 > /tmp/ecl-usb-73.log 2>&1 &
```

配置后服务日志：

```text
[2026-12-28 05:13:11] ecl-usb-service: stats input_bytes=12345 valid_frames=3 iv_frames=2 ecl_frames=1 ...
[2026-12-28 05:13:21] ecl-usb-service: stats input_bytes=24690 valid_frames=6 iv_frames=4 ecl_frames=2 ...
[2026-12-28 05:13:31] ecl-usb-service: stats input_bytes=37035 valid_frames=9 iv_frames=6 ecl_frames=3 ...
```

真实帧字段：

```text
{"type":"ecl_frame","device_id":1,"sample_frequency_hz":100,"timestamp_ms":369430,"values":[...]}
```

板端真实 Unix socket 读取使用 `tools/ecl_usb_client.c`（rootfs 无 Python）：

```bash
/mnt/nfs/ecl-gateway/ecl-usb-client /run/ecl-gateway/usb.sock 10 5000
```

返回 `hello`、`stats` 以及真实 `ecl_frame`。

### 最小 Python 客户端

板端 rootfs 没有 Python，因此 Python 客户端在 Ubuntu 上使用同一套服务代码和 PTY 模拟器验证：

```bash
python3 tools/ecl_usb_sim.py --link /tmp/ecl-usb-73-sim/ttyACM0 --interval-ms 100 --duration-s 12 &
./build/ecl-usb-service --device '/tmp/ecl-usb-73-sim/ttyACM*' \
  --socket /tmp/ecl-usb-73-sim/usb.sock --stats-interval-ms 5000 &
python3 tools/ecl_usb_client.py --socket /tmp/ecl-usb-73-sim/usb.sock --max-lines 6 --timeout 5
```

`PY_CLIENT_RC=0`，输出包含 `hello`、`stats` 和 4 条 `ecl_frame`（`device_id=2`、`sample_frequency_hz=1000`）。

### USB 拔出与重枚举

使用 sysfs 模拟，避免依赖物理插拔：

```bash
echo 2-1 > /sys/bus/usb/drivers/usb/unbind
sleep 3
echo 2-1 > /sys/bus/usb/drivers/usb/bind
```

服务日志：

```text
device disconnected: device hangup; retrying in 1000 ms
open device failed (1): open(/dev/ttyACM0): No such file or directory
...
reconnected to /dev/ttyACM0
```

在拔出前启动的 `ecl-usb-client` 没有退出，继续收到经过服务的 stats；统计结果：

```text
"connected":false 12 次
"connected":true  16 次
"disconnects":1
"reconnects":1
5 条 ecl_frame（含重连后真实帧）
```

测试完成后已停止服务并清理 `/run/ecl-gateway/usb.sock`，`/dev/ttyACM0` 仍存在。
