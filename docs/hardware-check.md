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
