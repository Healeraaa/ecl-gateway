# ECL-Gateway 从零到完成实施步骤指南

| 项目 | 内容 |
|---|---|
| 项目 | ECL-Gateway —— EC-ECL 工业仪表多协议边缘网关 |
| 版本 | v0.1 |
| 日期 | 2026-12-15 |
| 配套文档 | `can-transport-protocol.md`、`ECL-Gateway-任务书.md`、`ECL-Gateway-开发指南.md` |
| 目标 | 用 8 周左右从零完成一个可编译、可演示、可测试、可写进简历的独立项目 |

> 使用方式：**按阶段顺序做，每一步做完就执行验证并 `git commit`。** 不要跳过验证开始下一步。卡在某一步超过 2 天，先按本指南的“回退/裁剪”处理，不要把整个项目拖进死胡同。
>
> 标记：`[MVP]` = 必须完成；`[扩展]` = 时间允许再做，可以砍。
>
> 重要约束：**不修改 STM32 USB 固件，不修改原 EC-ECL 工程，不做硬件自收发改造，不重复造现有 `rk_485_ctl` 驱动的轮子。** 新项目是独立仓库 `ecl-gateway`。

## 前置条件

- 板端已经能启动 Linux 4.19.232 + Buildroot，能通过 SSH/串口操作；
- NFS 已经可用，板端能访问 `/mnt/nfs`（如果还没做，先完成之前的 NFS 挂载配置）；
- 能编译并加载一个最小内核模块（本文阶段 0 会验证）；
- 手上有 USB-CAN 分析仪、USB-RS485、EC-ECL 仪器和相应线材；
- 你愿意按阶段交付，不追求一次性把所有功能写完。

---

## 0. 先看整体路线

```text
第 1 周：环境、硬件、CAN/RS485 链路、协议和 PC 模拟器
第 2～3 周：ecl_can 内核模块，从字符设备骨架到完整多帧协议
第 4 周：EC-ECL USB 服务
第 5 周：RS485/Modbus RTU、网关守护进程和 Modbus TCP
第 6 周：Qt HMI
第 7 周：Buildroot、启动服务、独立镜像
第 8 周：完整测试、文档、演示、简历和面试
```

时间不够时的底线：

- 必保：CAN 多帧模块、EC-ECL USB 服务、网关、不依赖串口冲突的 HMI、RS485/Modbus RTU、文档和演示；
- 可砍：MQTT、第二路 CAN、HMI 复杂趋势图、完整窗口调优、自研 RS485 驱动（如果现有驱动可用）；
- 绝不能砍：原项目不改、STM32 不改、CAN 模块能编能跑能测、最终演示可复现。

每次开发建议流程：

```text
打开板子/串口/日志 → 复现当前状态 → 改一点 → 编译 → 部署 → 测一个点 → 看 dmesg/日志 → commit
```

---

## 1. 阶段 0：环境、仓库和最小内核模块（约 2 天）

### 1.1 通读三份文档

- 本指南：按步骤执行；
- 任务书：明确范围和验收；
- 开发指南：查协议、接口、内核和测试细节。

读完先确认：**新项目叫 ECL-Gateway，独立仓库 `ecl-gateway`；原 EC-ECL 工程和 STM32 固件不动。**

### 1.2 确认硬件和设备

- RK3568 板子能启动、能 SSH/串口登录；
- VM 能启动，NFS 共享可用，板端 `/mnt/nfs` 可访问；
- USB-CAN 分析仪和 PC 端软件可用；
- USB-RS485 和 PC 端 Modbus 从站模拟工具可用；
- EC-ECL 仪器 USB 线可用；
- 确认 CAN、RS485 接线和端子。

### 1.3 记录板端环境

用你已有的板端 SSH 密钥登录，执行：

```bash
uname -a
cat /proc/version
uname -r
ls /mnt/nfs
ip link
ls -l /dev/ttyS* /dev/ttyACM* 2>/dev/null
```

记录到新项目的 `docs/hardware-check.md`。

重点确认：

- 内核版本是 **4.19.232**，不是 5.10；
- CAN 接口是不是 `can0`；
- RS485 是哪个 `/dev/ttyS*`（预期 UART7 → `/dev/ttyS7`）；
- EC-ECL USB 设备枚举成 `/dev/ttyACM*` 中的哪一个；
- NFS 是否可用。

### 1.4 初始化独立仓库

在 VM 上：

```bash
mkdir -p ~/Linux/EC_ECL/ecl-gateway
cd ~/Linux/EC_ECL/ecl-gateway
git init
mkdir -p docs kernel/ecl_can protocol usb-service daemon ui tools deploy tests
```

把本工作区 `06.ECL-Gateway` 下的三份文档复制到新仓库的 `docs/`（用你平时 Windows→VM 的同步方式）。建议在 VM 里初始化 Git，后续再把 Windows 文档同步过来。

创建 `.gitignore`：

```gitignore
build/
*.o
*.ko
*.mod.c
*.mod.o
*.symvers
*.order
*.pyc
__pycache__/
*.swp
```

创建 `README.md`：

```markdown
# ECL-Gateway

独立项目：基于 RK3568 Linux 的 EC-ECL 工业仪表多协议边缘网关。

- 不修改原 EC-ECL 工程和 STM32 USB 固件
- 自定义 CAN 多帧内核模块 + EC-ECL USB 数据服务 + RS485/Modbus RTU + Modbus TCP + Qt HMI

文档见 `docs/`。
```

提交：

```bash
git add .
git commit -m "chore: initialize ecl-gateway repository"
```

### 1.5 先编译一个最小内核模块

创建 `kernel/ecl_can/ecl_can.c`：

```c
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>

static int __init ecl_can_init(void)
{
    pr_info("ecl_can: hello from RK3568\n");
    return 0;
}

static void __exit ecl_can_exit(void)
{
    pr_info("ecl_can: bye\n");
}

module_init(ecl_can_init);
module_exit(ecl_can_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Chen Haojie");
MODULE_DESCRIPTION("ECL-Gateway CAN multi-frame transport");
```

创建 `kernel/ecl_can/Makefile`：

```makefile
obj-m += ecl_can.o
```

编译：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
export KDIR=~/Linux/EC_ECL/rk356x_linux/kernel
export CROSS_COMPILE=~/Linux/EC_ECL/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-
make -C "$KDIR" M="$PWD/kernel/ecl_can" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" modules
```

确认生成 `ecl_can.ko`。部署到板端（NFS 目录），执行：

```bash
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
dmesg | tail -n 10
rmmod ecl_can
dmesg | tail -n 10
```

**本阶段验收：**

- [ ] 新仓库建立，原项目未改；
- [ ] 板端内核确认是 4.19.232；
- [ ] 模块能加载、能卸载，`dmesg` 能看到 hello/bye；
- [ ] 板端、VM、NFS、USB 设备、CAN 接口信息记录下来；
- [ ] 已 commit。

**如果失败：**

- 检查工具链路径和 `ARCH=arm64`；
- 检查内核是否带模块支持；
- 看 `dmesg` 的 `version magic` 或 invalid module format；
- 确认没有用 Qt 的 Buildroot GCC 编译内核模块。

---

## 2. 阶段 1：CAN/RS485 物理链路（约 1～2 天）

### 2.1 CAN 链路

接线：

- RK3568 CAN1 的 CAN_H、CAN_L、GND 接 USB-CAN 分析仪；
- CAN 总线两端各 120 Ω 终端电阻；
- 使用经典 CAN，不是 CAN FD。

板端：

```bash
ip link set can0 down
ip link set can0 type can bitrate 500000
ip link set can0 up
ip -details -statistics link show can0
```

PC 端打开 USB-CAN 分析仪，设置相同波特率。先做原始帧收发：

```bash
# 板端发送
cansend can0 123#DEADBEEF

# 板端监听
candump -L can0
```

让 PC 软件发一帧标准帧，板端 `candump` 应能看到；反过来，板端发，PC 能收到。

> 如果收不到：先查终端电阻、CAN_H/CAN_L、共地、波特率、分析仪模式；不要急着写驱动。

### 2.2 RS485 物理链路

按原理图和实际板子确认：

- UART7 → `/dev/ttyS7`；
- SIT3485E；
- 方向控制 `RS485_DIR_GPIO0_C6`，R295 0Ω，Q17/R288/R298/R300 DNP；
- 默认是**软件方向控制**，不是硬件自收发。

接线：Board A/B/GND → USB-RS485 A/B/GND。先在 PC 打开串口助手，板端设置串口：

```bash
stty -F /dev/ttyS7 115200 cs8 -cstopb -parenb raw -echo
```

从板端发送：

```bash
printf 'hello-rs485' > /dev/ttyS7
```

PC 看是否收到；PC 发数据，板端用 `cat /dev/ttyS7` 或串口工具看。

检查现有 RS485 驱动：

```bash
dmesg | grep -i -E '485|rs485'
ls /sys/bus/platform/drivers | grep -i 485
find /sys -iname '*485*' 2>/dev/null | head
```

在 VM 内核源码里查找：

```bash
grep -RIn "topeet,rs485_ctl\|rs485_ctl" ~/Linux/EC_ECL/rk356x_linux/kernel 2>/dev/null | head
```

**现在只做验证和记录，不写新驱动。** 把结论写进 `docs/hardware-check.md`：

- 默认 BOM 是否非自收发；
- 现有驱动是否存在；
- 原始数据能否收发；
- 如果方向控制不通，记录现象，留到第 7 阶段处理。

### 2.3 本阶段验收

- [ ] PC 和板子 CAN 原始帧互通；
- [ ] `ip -details -statistics link show can0` 无异常错误计数；
- [ ] RS485 至少单向数据验证，方向和驱动状态有结论；
- [ ] 记录测试接线、波特率、设备名；
- [ ] 没有改 STM32、没有改原工程、没有改硬件；
- [ ] 已 commit。

---

## 3. 阶段 2：协议文档和 PC 模拟器（约 3 天）

### 3.1 固定协议版本

**产物（2026-12-17 已完成）**：[`docs/can-transport-protocol.md`](can-transport-protocol.md)（ECL-CAN v0.1 冻结版）。

协议已固定为：

- CAN 经典帧、11 位 ID；
- ID：`0x600 + (node << 4) + (session << 1) + dir`；
- 16 节点、每节点 8 会话、host/node 双向；
- FIRST `0x10`、CONT `0x20`；
- 控制帧 CTS `0x81`、ACK `0x82`、NACK `0x83`、ABORT `0x84`；
- 最大 payload 16384；
- 默认 window 4、timeout 100 ms、max retries 3；
- 单帧消息只发 FIRST，接收方直接回 ACK（`next_seq_expected=1`），不使用 CTS/CONT；
- NACK.byte1 = `next_seq_expected`；
- 默认最多 3 次重传（首次发送 + 最多 3 次重传，共最多 4 次尝试）；
- 流控、重传、seq 回绕、错误码；完整规则以协议文档为准。

**先固定这一版，驱动和模拟器都按它写。** 以后要改，必须同时改协议文档、内核模块、PC 模拟器和测试。

### 3.2 写协议工具和单元测试

在 `tools/` 下实现一个纯 Python 参考实现（可以先不接硬件）：

```text
tools/proto.py
  - can_id(node, session, direction)
  - build_first(node, session, payload) -> bytes[8]
  - build_cont(node, session, seq, chunk) -> bytes[8]
  - build_ctrl(node, session, direction, ctrl) -> bytes[8]
  - parse_frame(can_id, data) -> 结构
  - HostSession / NodeSession 状态机
```

先用 mock bus 做自测：

- 1、4、5、6、100、8211、16384 字节；
- 窗口 1 和 4；
- seq 回绕（>256 帧）；
- ACK 丢失、NACK、超时重传；
- 两个节点、两个会话并发。

这一步的目标是**在没有板子的情况下证明协议逻辑正确**，同时得到后续内核模块的对照实现。

**当前产物（2026-12-17 已完成）**：

- `tools/proto.py`：帧编解码 + HostSession/NodeSession 状态机；
- `tests/test_proto.py`：29 个 mock-bus 单元测试；
- 测试命令：`python3 -m unittest discover -s tests -v`；
- 结果：VM Python 3.6.9 和本机 Python 3.12 均通过 29 项协议测试；
- 覆盖：1/4/5/6/100/300/8211/16384 字节、window 1/4、seq 回绕、CTS/ACK 丢失、NACK、超时重传、单帧 ACK 缓存、双节点/双会话并发。

### 3.3 写 PC 节点模拟器

在 `tools/can_node_sim.py` 中把 NodeSession 接到 USB-CAN：

- 接收 host 的 FIRST/CONT；
- 发送 CTS/ACK；
- 支持 node→host 主动发送（用于测试）；
- 记录消息长度、CRC/哈希/耗时；
- 支持窗口、超时、丢包注入等测试参数。

**当前产物（2026-12-19）**：

- `tools/can_node_sim.py`：`lc-serial`/`python-can`/loopback 传输、`NodeSession` 响应、`--send-hex` 主动发送、长度/SHA-256/CRC32/耗时记录、窗口/超时/丢包注入；
- `tests/test_can_node_sim.py`：9 个模拟器单元测试；
- 离线自测：300/8211 字节、window 1/4，以及 ACK/CTS/CONT 丢包恢复均通过；
- LC USB-CAN 接入方式已确认：**LC/艾尔赛 USB-CAN 分析仪**、`CAN_LIN_Tool V5.0`、USB CDC **COM16**、**9600 8N1**、厂商 **20 字节定长协议**、CAN 500 kbit/s；
- 真实 USB-CAN 实测：
  - host→node：10 字节多帧，`NodeSession` 回 CTS/ACK，板端抓到 0x611 控制帧；
  - node→host：10 字节主动发送，`NodeSession` 发 FIRST/CONT 并完成 TX；
- 分析仪只提供厂商 EXE，没有 `python-can` 接口；模拟器新增 `--transport lc-serial`（pyserial）直接说厂商 20 字节协议；
- `lc-serial` 依赖 pyserial：`python -m pip install -r tools/requirements.txt`；
- Windows Python 3.12 和 VM Python 3.6.9 均通过 38 项测试（29 协议 + 9 模拟器）。

如果 USB-CAN 分析仪在 Windows 上只提供厂商软件，也可以：

- 先用厂商软件手动收发标准帧验证协议；
- 用 `python-can`/SDK 的情况再实现自动模拟；
- 但自动化测试最终需要一个可复现的节点模拟工具。

**本阶段验收：**

- [x] 协议文档 v0.1 完成；
- [x] Python 参考实现通过长度、窗口、重传、回绕自测；
- [x] PC 模拟器能通过 USB-CAN 收发至少一条多帧消息；
- [x] 记录分析仪型号、驱动/软件和运行方式；
- [ ] 已 commit。

---

## 4. 阶段 3：内核模块字符设备和 CAN 基础（约 2 天）

### 4.1 从 hello 模块升级为 `/dev/ecl_can`

在 `kernel/ecl_can/ecl_can.c` 中实现：

- 注册 misc 字符设备，设备名 `ecl_can`；
- `open/release`：分配/释放 channel 结构；
- `read/write/poll/ioctl` 先做基本返回（例如 `-EINVAL`/`-EAGAIN`）；
- 定义 `ecl_can_addr`、`ecl_can_stats` 等 ioctl 结构（可参考开发指南 5.1）；
- 模块参数 `ifname` 默认 `can0`；
- 模块加载/卸载日志。

测试：

```bash
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
ls -l /dev/ecl_can
rmmod ecl_can
```

**当前产物（2026-12-19 已完成）**：

- `kernel/ecl_can/ecl_can.c`：misc 字符设备 `ecl_can`、open/release 分配/释放 channel、4.1 阶段 read/write 返回 `-EAGAIN`、poll 返回 0、基础 ioctl（write 在 5.2 实现）；
- `kernel/ecl_can/ecl_can_uapi.h`：`ecl_can_addr`、`ecl_can_stats` 和 ioctl 编号；
- `kernel/ecl_can/Makefile`：`obj-m += ecl_can.o`；
- `tools/ecl_can_test.c`：基础接口测试工具；
- 模块参数：`ifname` 默认 `can0`，权限 0444；
- 快捷构建：项目根目录 `make` 自动编译并复制到 `/home/nfs/ecl-gateway/ecl_can.ko`（板端 `/mnt/nfs/ecl-gateway/ecl_can.ko`）；`make clean` 清理编译产物；
- 板端测试：`insmod /mnt/nfs/ecl-gateway/ecl_can.ko` 后出现 `/dev/ecl_can`（`crw-rw---- root root 10,53`）；`ecl_can_test` 验证默认 node/session、SET/GET_CHANNEL、非法 channel、GET/RESET stats、SET_TIMEOUT/SET_WINDOW/SET_RETRIES、read/poll 基础返回，结果 `PASS`；`rmmod ecl_can` 后 `/dev/ecl_can` 消失，dmesg 记录加载/卸载正常。

### 4.2 接入 CAN 接口和接收统计

实现：

- `dev_get_by_name(&init_net, ifname)` 获取 CAN 设备；
- `netdevice_notifier` 处理 CAN 接口 up/down；
- `can_rx_register` 注册 `0x600` 范围的 filter（mask `0x700`）；
- CAN 回调中只拷贝 `can_frame` 并入队，不在回调中做协议处理；
- 用 workqueue 处理队列；
- 通过 ioctl `GET_STATS` 暴露 `rx_frames` / `rx_messages` 等计数；
- 只处理 `dir=1` 的帧（node→host），避免收到自己发的 host 帧时误处理。

测试：

- PC 用 `cansend`/分析仪发 `0x601` 标准帧；
- 板端驱动 `GET_STATS` 计数增加；
- PC 发 `0x600` host 方向帧，驱动不应误当作节点帧；
- 反复加载/卸载，检查 `dmesg` 无残留和崩溃。

**当前产物（2026-12-20 已完成）**：

- `kernel/ecl_can/ecl_can.c`：`dev_get_by_name(&init_net, ifname)` 获取 CAN 设备；
- `netdevice_notifier` 处理 `NETDEV_UP/DOWN/CHANGE/UNREGISTER`，接口 down 时注销 CAN 接收，up 时自动重新注册；
- `can_rx_register(0x600, mask=0x700)` 注册接收过滤器；
- CAN 回调只校验 classic CAN 长度并拷贝 `can_frame` 到 256 帧环形队列；
- 独立 workqueue 从队列取出帧，校验 standard data frame、DLC=8、`dir=1`，按 channel 的 node/session 更新 `rx_frames`；长度错误计入 `length_errors`；只接收 0x600～0x6FF 且 dir=1 的帧；
- 每个打开的 channel 由全局链表管理，workqueue 和 ioctl 通过 mutex 保护 channel/stats；
- `tools/ecl_can_stats_test.c`：保持 fd 打开，设置 channel、清零统计、等待外部发帧后读取 `GET_STATS`；
- 实测：PC USB-CAN 分析仪发 0x601 + 0x600，板端 `rx_frames=1`、`rx_messages=0`、`length_errors=0`、`dropped=0`；只发 0x600 时 `rx_frames=0`；
- PC 发送 DLC=2 的 0x601 帧时，`length_errors=1`、`rx_frames=0`；
- 验证：can0 down/up 时 dmesg 出现 `detached/attached`；模块在 can0 down 时加载会等待，can0 up 后自动 attach；重复卸载/加载 3 次、can0 down 时卸载、`ifname=can1` 不存在时加载均无 WARN/BUG；
- 说明：`rx_messages` 表示完整消息数，要在后续消息重组并交付 `read()` 后递增；本步骤它保持 0，`rx_frames` 是帧级计数。
- 5.1 引入协议编解码后，接收端需要收到合法 FIRST/CONT/控制帧才计入 `rx_frames`；任意 8 字节数据会被判为未知帧。

### 4.3 本阶段验收

- [x] `/dev/ecl_can` 存在，ioctl 可用（4.1 已完成）；
- [x] CAN 回调能收到 0x600～0x6FF 范围内的节点帧（4.2）；
- [x] 统计计数正确（4.2，帧级；完整消息数待 5.3）；
- [x] 接口 down/up 不崩溃；
- [ ] 已 commit。

> 这一阶段不要急着实现多帧状态机。先证明“字符设备 + CAN 接收 + 统计”可靠，再写协议逻辑。

---

## 5. 阶段 4：单通道 CAN 多帧最小闭环（约 4～5 天）

### 5.1 实现帧编解码

在模块中实现：

- `can_id` → `(node, session, dir)` 解析；
- 字节 0 判 FIRST/CONT/控制帧；
- FIRST 的长度、payload 前 4 字节；
- CONT 的 seq、6 字节 payload；
- 数据帧和控制帧的最小校验；
- 非法长度、非法 channel、seq 错误统计。

可以先只做 node 0/session 0、host→node 方向，window=1，便于调试。

**当前产物（2026-12-22 已完成）**：

- `kernel/ecl_can/ecl_can_codec.h`：内核和用户态测试共用的纯 C 编解码接口；
- CAN ID：`ecl_can_build_can_id()` 和 `ecl_can_parse_can_id()`，支持 16 节点×8 会话×双向，拒绝非法 ID/标志；
- 数据帧编解码：
  - FIRST：`0x10`、seq=0、2 字节大端 `total_len`、前 4 字节 payload；
  - CONT：`0x20`、seq、6 字节 payload；
- 控制帧编解码：CTS `0x81`、ACK `0x82`、NACK `0x83`、ABORT `0x84`，校验 window、status 和 ABORT 字段；
- 解码错误分类：`BAD_CHANNEL`、`BAD_FRAME`、`BAD_LENGTH`、`BAD_SEQUENCE`；
- workqueue 接收路径已接入解码：合法帧计 `rx_frames`；长度错误计 `length_errors`；FIRST seq 非 0 计 `seq_errors`；未知帧/非法控制帧计 `dropped`；非法 channel 计全局丢帧；
- `tools/ecl_can_codec_test.c`：31 项编解码检查，在 VM 主机和板端均通过；
- 板端 PC 发帧验证：
  - 合法 FIRST + CONT + ACK，并额外发送 0x600 host 帧：`rx_frames=3`、错误计数全 0；
  - 非法 total_len、DLC 错误、seq 错误、未知类型、非法 CTS：`rx_frames=0`、`length_errors=2`、`seq_errors=1`、`dropped=2`；
- 说明：完整的 CONT 期望 seq 校验需要接收重组状态，将在 5.3 实现；当前 `rx_messages` 仍为 0。

### 5.2 实现 host→node 发送

目标流程：

```text
用户 write(整条 EC-ECL 帧)
  → 内核保存 payload
  → 发 FIRST
  → 等 node CTS
  → 发 CONT
  → 等 node ACK
  → write 返回
```

先实现：

- FIRST 发送；
- 等 CTS；
- 逐帧发送 CONT；
- 等 ACK；
- 简单超时/重试；
- `GET_STATS` 增加 tx_frames/tx_messages/retries。

PC 端的 NodeSession 要能：

- 收到 FIRST 后回 CTS；
- 收 CONT、重组；
- 回 ACK；
- 打印长度和校验结果。

先用短消息（1/4/5 字节）验证，再逐步到 100/8211 字节。

**当前产物（2026-12-22 已完成）**：

- `kernel/ecl_can/ecl_can.c` 的 `write` 已实现 host→node 阻塞发送：
  - 复制 1..16384 字节 payload；同一 channel 同时只允许一个发送，忙时返回 `-EBUSY`；
  - 单帧消息（≤4 字节）发 FIRST 后等待 ACK；多帧发送 FIRST 后等待 CTS；
  - 根据 CTS 携带的 window 发送 CONT 窗口，收到 ACK 后继续下一窗口；
  - 最后一个 ACK 到达后返回写入长度，并累加 `tx_messages`；
  - 发送过程禁止通过 ioctl 修改 channel；
  - 发送使用 CAN 核心的 `alloc_can_skb()` + `can_send(skb, 0)`，不启用本地回环；
  - 接收 workqueue 处理 CTS/ACK/NACK/ABORT 并通过 waitqueue 唤醒阻塞的 `write`；
  - 发送超时会重发 FIRST 或当前窗口，最多 `max_retries` 次；
  - 更新 `tx_frames`、`tx_messages`、`retries`、`cts_timeouts`、`ack_timeouts`、`nacks`、`can_tx_errors`；
- 新增 `tools/ecl_can_tx_test.c`：写入确定性 payload 并打印写入耗时和发送统计；
- 使用 PC `can_node_sim` 节点模拟器（node 0/session 0/window 4）验证：
  - 长度 1/4/5/10/100/8211 字节均成功，节点侧记录对应完整消息；
  - 8211 字节：board `tx_frames=1369`、`tx_messages=1`、`rx_frames=343`，耗时约 5.4 秒；
  - window=1 的 100 字节发送也成功：`tx_frames=17`、耗时约 257 ms；
  - `--drop-cts-once`：重试 1 次、`cts_timeouts=1` 后成功；
  - `--drop-ack-once`：重试 1 次、`ack_timeouts=1` 后成功；
  - `--drop-cont-once`：重试 1 次、`ack_timeouts=1` 后成功；
  - 无节点响应：`write` 返回 `-ETIMEDOUT`（errno 110），`tx_frames=4`、`retries=3`、`cts_timeouts=4`；
- `rx_messages` 仍为 0，node→host 消息接收与重组在 5.3 实现。

### 5.3 实现 node→host 接收

目标流程：

```text
node 发 FIRST
  → host 检查长度/channel
  → host 发 CTS
  → node 发 CONT
  → host 重组
  → host 发 ACK
  → read 返回完整消息
```

先用 PC 模拟器发短消息；确认 `read` 能拿到正确字节，再逐步加大长度。

**当前产物（2026-12-23 已完成）**：

- `kernel/ecl_can/ecl_can.c` 已实现 node→host 接收：
  - 每个 channel 保存独立的 RX 重组状态和完整消息 FIFO（最多 64 条）；
  - 接收 workqueue 处理 FIRST/CONT，按 channel window 发送 CTS、窗口 ACK 和最终 ACK；
  - 处理 FIRST 重发、CONT 重复帧、CONT 乱序 NACK、接收重组超时 ABORT；
  - 非法 FIRST 长度回 ABORT LENGTH，FIRST seq 非 0 回 NACK SEQUENCE；
  - 接收重组超时 500 ms，超时释放缓冲并累加 `dropped`；
  - 完整消息入队后递增 `rx_messages`；`rx_frames` 继续统计所有合法节点帧；
  - `read` 支持阻塞、`O_NONBLOCK`、`poll`；buffer 不足返回 `-EMSGSIZE` 且保留消息；
  - `read` 等待期间释放 channel 锁；`SET_CHANNEL` 在发送、接收重组或未读消息存在时返回 `-EBUSY`；
  - 控制帧发送失败计入 `can_tx_errors`；
- 新增 `tools/ecl_can_rx_test.c`，支持 `full`/`block`/`short`/`nonblock` 读取模式；
- `tools/can_node_sim.py` 增加 `--send-length`，用于主动发送大长度 node→host 消息；
- 使用 PC 节点模拟器验证：
  - 长度 1/4/5/6/100/8211/16384 字节均成功，板端 `read` 长度和 CRC32 与 PC 发送内容一致；
  - 16384 字节约 10.8 秒；8211 字节约 5.4 秒；
  - 100 字节短 buffer：先返回 `-EMSGSIZE`，随后完整读取成功；
  - 100 字节 O_NONBLOCK：空队列返回 `-EAGAIN`，随后读取成功；
  - 阻塞 read、poll 读取均成功；
  - window=1 的 100 字节 node→host 接收成功，PC 发送耗时约 265 ms；
  - 只发 FIRST：500 ms 后重组超时，`rx_frames=1`、`dropped=1`；
  - CONT 乱序：`seq_errors=1`，随后发送正确 CONT 可恢复并完成；
  - FIRST 重发：不会产生重复消息；
  - CONT 重发：重复 CONT 被识别，`rx_frames=4`、`rx_messages=1`，最终只产生一条消息。

### 5.4 本阶段测试

- 1、4、5、6、100 字节；
- 8211 字节 EC-ECL 帧；
- 16384 字节测试 payload；
- PC→板、板→PC 两个方向；
- `read` buffer 过小、`poll`、`O_NONBLOCK` read；
- 模块卸载时无等待者卡死；
- 记录重传次数和耗时。

**当前产物（2026-12-23 已完成）**：

- 双向测试矩阵完成：
  - host→node：1/4/5/6/100/8211/16384 字节，PC 节点模拟器均重组出完整消息；
  - node→host：1/4/5/6/100/8211/16384 字节，板端 `read` 长度和 CRC32 与 PC 发送内容一致；
  - 16384 字节 host→node 为 2731 帧、约 10.8 秒；node→host 约 10.8 秒；
- window=1：
  - host→node 100 字节正常流程通过；
  - host→node 100 字节注入一次 ACK 丢失：`tx_frames=18`、`retries=1`、`ack_timeouts=1`，重试后成功；
  - node→host 100 字节 window=1 流程通过；
- 读语义：阻塞 `read`、`poll`、`O_NONBLOCK`、短 buffer `-EMSGSIZE` 均验证通过；
- 生命周期：阻塞 read 期间 `rmmod ecl_can` 立即返回 “Resource temporarily unavailable”，不会卡死；消息到达且 read 退出后 `rmmod` 成功，随后 `insmod` 正常；
- 回归：4.1 基础测试、5.1 合法/非法帧统计、Python 协议/模拟器 38 项单测通过；
- 重传和耗时记录：5.2 的 CTS/ACK/CONT 丢包重试与超时统计、5.3 的重组超时/乱序/重复帧统计、5.4 的 window=1 ACK 丢失重试。

**本阶段验收：**

- [x] host→node 多帧消息成功，PC 端重组一致；
- [x] node→host 多帧消息成功，`read` 返回一致；
- [x] window=1 下超时/ACK 流程跑通；
- [x] 统计正确；
- [x] 已 commit，建议打 tag：`v0.1-can-window1`。

---

## 6. 阶段 5：完整流控、重传和多通道（约 3～4 天）

### 6.1 窗口流控

- 将 window 从 1 扩展到 4（再支持 1～8 可配置）；
- host 连续发最多 window 个 CONT，等一个累计 ACK；
- node 每收满一个窗口或消息结束回 ACK；
- 处理 ACK 丢失、重传最后窗口；
- 处理 NACK/ABORT；
- 处理最终 ACK 丢失/重复交付（可按开发指南 4.8 做最近完成状态缓存，或在上层按 EC-ECL 时间戳去重）。

**当前产物（2026-12-24 已完成）**：

- window 1～8 已在 5.2/5.3 支持，默认 4；host 连续发送最多 window 个 CONT，等待累计 ACK，node 每收满窗口或消息结束回 ACK；
- host 发送端 ACK 丢失时重传当前窗口；window=1 注入 ACK 丢失已验证（`tx_frames=18`、`retries=1`、`ack_timeouts=1`）；
- host 接收端新增最近完成消息缓存（1 秒）：
  - 单帧：缓存本帧 payload，缓存期内收到相同 FIRST 时只重发 ACK，不重复交付；
  - 多帧：缓存 `total_frames/window`，缓存期内收到最后窗口范围内的重复 CONT 时重发最终 ACK，不重复交付；
  - 新消息开始时清理旧缓存；`SET_CHANNEL` 时清理旧缓存；过期后按新消息处理；
- `tools/can_node_sim.py` 增加 `--drop-incoming-ack-once`，用于模拟 host 给 node 的 ACK 丢失；
- 实测：
  - 10 字节多帧最终 ACK 丢失：node 重发最后窗口，host 缓存重发 ACK，node 完成耗时 140 ms，host `rx_frames=3`、`rx_messages=1`；
  - 4 字节单帧 ACK 丢失：node 重发 FIRST，host 缓存重发 ACK，node 完成耗时 125 ms，host `rx_frames=2`、`rx_messages=1`；
  - 100 字节正常接收：`read` 长度 100、CRC32 `391deec6`；
  - 连续两个不同单帧消息：`rx_frames=2`、`rx_messages=2`，未被缓存错误合并；
  - Python 协议/模拟器测试 39 项通过；
- NACK/ABORT 处理沿用 5.2/5.3 实现（sequence NACK 在 5.3 已验证）。

### 6.2 多通道

- 支持多个 channel：`node` 0～15、`session` 0～7；
- 每个 channel 有自己的 TX/RX 状态和统计；
- 通过 ioctl `SET_CHANNEL` 绑定；
- 至少测试两个节点/两个会话并发，不串包；
- `max_channels` 可配置，MVP 支持 8 个并发 channel。

**当前产物（2026-12-25 已完成）**：

- `max_channels` 模块参数：默认 8，可在 `insmod` 时配置；达到上限后 `open()` 返回 `-ENOSPC`；
- 每个 channel 独立维护 TX/RX 状态、完成缓存、读队列和统计；
- 显式绑定唯一性：
  - `SET_CHANNEL` 检查其他已绑定 channel，占用相同 `(node, session)` 时返回 `-EBUSY`；
  - 未显式绑定的默认 channel 使用 0/0；有显式 0/0 绑定时显式绑定优先，多个默认 channel 时仅最早一个参与 0/0 匹配；
- 多节点/多会话测试：
  - `max_channels=2`：第 3 个 fd 打开返回 “No space left on device”，前两个 channel 正常；
  - 重复绑定 node1/session0：第二个 fd 的 `SET_CHANNEL` 返回 `Device or resource busy`；
  - host→node 并发：node1/session0 发 100 字节、node2/session1 发 50 字节，两个 write 均成功，PC 两端分别重组出对应长度；
  - 会话隔离：同一 node1 的 session0/session1 并发发送 40/80 字节，PC 端分别收到；
  - 节点隔离：node1/node2 的 session0 并发发送 30/60 字节，PC 端分别收到；
  - node→host 隔离：node1/session0 与 node2/session1 分别收到 payload `11`/`22`；同一 node1 的 session0/session1 分别收到 `33`/`44`；
- 新增 `tools/can_multi_node_sim.py`，可在同一个 LC USB-CAN 上模拟多个 `node:session` 端点；
- Python 协议/模拟器测试 42 项通过。

### 6.3 故障与生命周期

- CAN `down/up`；
- 总线错误/bus-off；
- 接口卸载/重新注册；
- 打开/关闭/卸载模块时清理 timer/workqueue/注册器；
- 反复 load/unload；
- 用 `kmemleak` 或 `slabinfo` 观察泄漏（如果板端支持）。

**当前产物（2026-12-27 已完成）**：

- `bus_off_events` 接入 CAN 设备统计：
  - 读取 `can_priv.can_stats.bus_off` 增量，在 `NETDEV_CHANGE/UP/DOWN/UNREGISTER` 时更新当前所有 channel；
  - attach 时记录基线，避免把绑定前的历史 bus-off 计入；
  - 先释放 `ecl_can_netdev_lock`，再获取 `ecl_can_channels_lock` 累加，避免与发送路径的锁顺序反转；
- CAN down/up：
  - 已打开 channel 在 down/up 期间保留；
  - down 时 `write` 立即返回 `-ENETDOWN`（errno 100），并记录 `can_tx_errors=1`；
  - up 后模块自动重新 attach，发送/接收恢复正常（已验证 down/up 后收到 0x55，以及 up 后 32 字节发送成功）；
- 接口卸载/重新注册：
  - 通过 platform driver `rockchip_canfd` 的 unbind/bind 实测；
  - unbind 触发 `ecl_can: detached from can0`，bind 后接口重新出现，`ip link set can0 up` 触发 `ecl_can: attached to can0`；
  - 已打开 channel 跨重新注册存活，并成功收到 payload `0x77`；
- 生命周期：
  - 连续 20 次 `rmmod ecl_can` + `insmod ecl_can.ko` 全部成功；
  - 结束时 `/dev/ecl_can` 存在，`can0` 为 UP，`dmesg` 无 WARNING/BUG/Oops/Call Trace；
  - kmemleak 在板端不可用；`/proc/slabinfo` 可用；
- bus-off：
  - 尝试用 250 kbit/s 板端 + 500 kbit/s 分析仪制造总线错误，驱动进入 error-warning/error-passive，但受 `rockchip_canfd` 错误恢复路径影响未稳定进入 bus-off；
  - 用临时测试模块向 `can_stats.bus_off` 注入 +2 并触发 NETDEV_CHANGE，channel 统计得到 `bus_off_events=2`，验证了统计链路；
- 既有 4.1/5.1/5.4 生命周期测试继续有效；Python 协议/模拟器测试 42 项通过。

### 6.4 测试矩阵

按开发指南第 11 节执行 CAN-01～CAN-14，至少覆盖：

- 1/4/5/6/7/100/300/8211/16384 字节；
- seq 回绕；
- window 1/4；
- ACK/CTS 丢失；
- NACK/ABORT；
- 多通道并发；
- 接口 down/up；
- 短 buffer、O_NONBLOCK、poll；
- 反复加载/卸载；
- 24h 压力（可以先缩短到 1h，最后再补 24h）。

**当前产物（2026-12-27 测试完成）**：

| 用例 | 覆盖内容 | 结果 |
|---|---|---|
| CAN-01 | 模块加载/卸载，20 轮循环 | 通过，`/dev/ecl_can`/`can0` 正常，dmesg 无 WARNING/BUG/Oops |
| CAN-02 | 1/4 字节单帧双向 | 通过 |
| CAN-03 | 5/6/7 字节 FIRST+CONT 双向 | 通过，padding 忽略、长度一致 |
| CAN-04 | 100/300/8211/16384 字节双向 | 通过，PC 重组/板端 read 与 CRC 一致 |
| CAN-05 | seq 回绕（8211/16384） | 通过，1369/2731 帧正确完成 |
| CAN-06 | window=1/4 | 通过，累计 ACK 正常 |
| CAN-07 | CTS/ACK/CONT 丢失/超时 | 通过，重试成功；无节点响应返回 `-ETIMEDOUT` |
| CAN-08 | NACK/ABORT | 通过：NACK 重试成功；ABORT 返回 `-ECANCELED`（errno 125） |
| CAN-09 | 多 channel 并发 | 通过，node/session 隔离，不串包 |
| CAN-10 | CAN 接口 down/up | 通过，down 写入返回 `-ENETDOWN`，up 后恢复 |
| CAN-11 | bus-off 统计 | 通过（注入 `can_stats.bus_off +2` 后 `bus_off_events=2`）；板端 bitrate 失配未能稳定触发硬件 bus-off |
| CAN-12 | read 短 buffer、O_NONBLOCK、poll | 通过 |
| CAN-13 | 阻塞 read 时 rmmod | 通过，rmmod 返回 EBUSY 不卡死；read 退出后可卸载 |
| CAN-14 | 1 小时双向连续收发 | 通过：host→node 16484 条/0 失败，node→host 1798 条/0 失败，dmesg 无警告；24h 压测尚未执行 |

详细日志与命令见 [hardware-check.md](hardware-check.md)。

**本阶段验收：**

- [x] 多帧流控完整；
- [x] 超时/重传/错误统计正确；
- [x] 多 channel 不串包；
- [x] 接口异常后能恢复；
- [x] 模块卸载无残留；
- [x] 已打 tag：`v0.2-can`。

---

## 7. 阶段 6：EC-ECL USB 服务（约 3～4 天）

### 7.1 复用原解析器

- 从原项目复制 `protocol_parser.cpp/.hpp`、`crc16.cpp/.hpp` 到新仓库 `protocol/`；
- 保留来源说明；
- 修改原工程是禁止的；
- 写一个小测试程序，喂入真实/构造的 EC-ECL 帧，确认解析出 device_id、sample_frequency_hz、timestamp_ms、values；
- 验证 CRC、长度、帧尾错误统计。

**当前产物（2026-12-27 完成）**：

- `protocol/protocol_parser.cpp/.hpp`、`protocol/crc16.cpp/.hpp` 已从原工程 `02.原本工程资料/EC_ECL_RK3568_Full_QT/protocol/` 逐字节复制；
- `protocol/README.md` 记录原工程路径、复制日期、四个文件的 SHA-256 和复用边界；原工程未修改；
- `tests/protocol_parser_test.cpp` 使用构造的 IV/ECL 帧验证：
  - `device_id`、`sample_frequency_hz`、`timestamp_ms`、`values`（含负 float）；
  - 垃圾前缀、单字节分块、多个连续帧、未知设备；
  - 最大 8211 字节帧（2048 个 float）；
  - CRC16-CCITT-FALSE 已知向量 `"123456789"` → `0x29B1`；
  - CRC 错误、帧尾错误、长度过短、样本数与长度不一致的错误统计及恢复；
- `protocol/Makefile` 提供 `make -C protocol test`；普通构建和 ASan/UBSan 构建均 `PASS`。

### 7.2 实现 `ecl-usb-service`

- 打开 `/dev/ttyACM0`（可配置），设置串口；
- 读取字节流，喂给 `ProtocolParser`；
- 将 `ProtocolFrame` 转 JSON/内部结构；
- 通过 Unix socket（例如 `/run/ecl-gateway/usb.sock`）发布；
- 统计有效帧、CRC 错误、长度错误、断连；
- USB 断开/重枚举自动重连。

**当前产物（2026-12-27 完成）**：

- 新增 C++17 独立服务 `usb-service/`：
  - `main.cpp` 解析 `--device/--socket/--baud/--reconnect-ms/--stats-interval-ms`；
  - `serial_device.cpp` 使用非阻塞 raw termios，默认 115200 8N1，支持 9600～921600 常用波特率；
  - `usb_service.cpp` 复用 `ProtocolParser`，通过 Unix domain socket 发布 JSON Lines；
- 设备不存在时服务仍创建 socket 并周期重试；`--device` 支持 `/dev/ttyACM*` 通配符，重枚举后可选到新 ttyACM；
- 向上游客户端广播 `hello`、`ecl_frame`、`stats` 三类 JSON Lines；支持多客户端、慢客户端断开、`SIGTERM` 后删除 socket；
- 统计包含 `valid_frames`、`iv_frames`、`ecl_frames`、`CRC`、`length_errors`、`footer_errors`、`discarded_bytes`、`disconnects`、`reconnects`、`open_failures`；
- 新增 `tests/test_ecl_usb_service.py`，使用 `os.openpty()` 和符号链接模拟 USB 串口、拔线、重枚举、多客户端和错误统计；普通构建与 ASan/UBSan 均通过；
- 新增 `usb-service/README.md` 说明命令行和 IPC JSON 协议；已交叉编译 aarch64 到 NFS。

### 7.3 联调

- 先关掉原 EC-ECL Qt 应用，避免抢串口；
- 接上真实仪器；
- 用一个最小 Python 客户端连接 Unix socket，确认能收到数据；
- 拔掉/重新插入 USB，确认服务不退出、能重连；
- 记录串口设备名和实际波特率。

**当前产物（2026-12-27 完成）**：

- 真实 STM32 Virtual ComPort 已枚举为 `/dev/ttyACM0`（VID:PID `0483:5740`，序列号 `386839643130`）；
- 原 Qt 应用未运行、未修改；串口参数记录为 `/dev/ttyACM0`、115200 8N1；
- 仪器默认不主动流式输出，按原工程默认参数发送 `ceiod:0,2,3,1,3` / `ceiof:0.000000,0.000000,500.000000,-500.000000,30.000000,3.000000` 后开始输出；
- 板端 `ecl-usb-service --device /dev/ttyACM0 --socket /run/ecl-gateway/usb.sock` 统计从 0 增长到 `input_bytes=37035`、`valid_frames=9`，实际收到 `device_id=1`、`sample_frequency_hz=100` 的 IV 帧；
- 板端 rootfs 没有 Python，真实板端 Unix socket 使用 `tools/ecl_usb_client.c` 直接读取 JSON Lines；另在 Ubuntu 上用 `tools/ecl_usb_sim.py`（PTY 模拟器）运行 `tools/ecl_usb_client.py` 最小 Python 客户端，`PY_CLIENT_RC=0`，收到 `hello`、`stats` 和 4 条 `ecl_frame`；
- 通过 USB sysfs `unbind`/`bind`（设备 `2-1`）模拟拔出/重枚举：
  - 服务日志出现 `device hangup`、`open failed`、`reconnected to /dev/ttyACM0`；
  - 客户端保持连接（`clients=1`），看到 `connected=false` 和 `connected=true` 的 stats；
  - 最终 `disconnects=1`、`reconnects=1`，重连后继续收到真实 IV 帧（客户端 25 秒内共收到 5 条 `ecl_frame`）；
- 测试完成后服务已停止，`/run/ecl-gateway/usb.sock` 已清理，`/dev/ttyACM0` 仍在。

**本阶段验收：**

- [x] 新服务能读取真实仪器或模拟数据；
- [x] 解析字段与老程序一致；
- [x] USB 拔插可恢复；
- [x] 原 Qt 应用未修改；
- [x] STM32 固件未修改；
- [x] 已 commit，打 tag：`v0.3-usb-service`。

---

## 8. 阶段 7：RS485 方向控制和 Modbus RTU（约 3～4 天）

### 8.1 先做硬件/驱动结论

- 用逻辑分析仪/示波器或串口测试确认 GPIO0_C6 方向；
- 查现有 `rk_485_ctl` 驱动是否在控制方向；
- **已确认（2026-12-17）**：当前板端存在 `/dev/rs485_ctl` 手动方向驱动，probe 默认置为发送，没有 tty 自动方向联动；先按“复用现有驱动、应用层管理方向”的方案做；同日已用 `rs485_test` 工具完成 RX/TX 双向验证，VOFA+ 在 RawData 模式下可正常显示板端原始 ASCII；RS485 bring-up 到此收尾，正式 Modbus RTU/TCP 仍在后续阶段集成；
- 如果现有驱动缺失/方向不对，按开发指南 6.3 做最小驱动；
  - 时间盒：最多 2 天；
  - 绝不能为了写驱动把硬件改成自收发；
  - 必须用波形或连续事务验证，不要只用“看起来能收”判断。

### 8.2 实现 Modbus RTU 主站

- 设备 `/dev/ttyS7`，115200 8N1；
- 支持读保持寄存器（0x03）、可选 0x04/0x06/0x10；
- 超时、重试、从站异常、CRC 错误统计；
- 可以使用 `libmodbus`，也可以自己实现最小 RTU；
- 轮询 1 个从站开始，逐步加多从站。

### 8.3 测试

- PC 端 USB-RS485 + Modbus Slave/pymodbus；
- 读寄存器、写寄存器；
- 从站离线/恢复；
- 1000 次连续事务；
- 观察方向时序，确认无首尾字节截断。

**本阶段验收：**

- [ ] RS485 方向控制有明确结论（复用或自研）；
- [ ] Modbus RTU 读写成功；
- [ ] 从站离线/恢复正常；
- [ ] 1000 次事务无错误；
- [ ] 记录使用现有驱动还是自研驱动；
- [ ] 已 commit，打 tag：`v0.4-rs485`。

---

## 9. 阶段 8：网关守护进程 `ecl-gatewayd`（约 4～5 天）

### 9.1 先搭骨架

- 选择 C++17 + QtCore 或纯 POSIX；以你熟悉、能最快跑通为准；
- 实现：
  - 读取 JSON 配置；
  - 日志（文件 + 轮转）；
  - 本地 Unix socket IPC；
  - 节点/标签数据结构；
  - `SIGTERM` 优雅退出。

### 9.2 按顺序接数据源

1. **USB 服务客户端**：连接 `usb.sock`，收到 EC-ECL 帧，生成节点；
2. **CAN 管理器**：打开 `/dev/ecl_can`，通过 ioctl 配 channel，收发消息，生成 CAN 节点；
3. **Modbus RTU 管理器**：轮询 UART7 从站，生成 RS485 节点；
4. **本地 IPC 查询**：让测试客户端能 `get_nodes/get_stats`；
5. **Modbus TCP 服务**：MBAP + 功能码 03/04，可以先只读；确认端口 502 权限，开发用 1502；
6. **配置/日志/告警/重连**：最后补齐。

### 9.3 配置和日志

使用开发指南 8.4 的 JSON 结构；至少能配置：

- CAN 接口/通道；
- EC-ECL USB 服务和 socket；
- RS485 串口/从站；
- IPC socket；
- Modbus TCP 监听；
- 日志目录。

要求：

- 配置错误时打印明确错误；
- 节点离线显示 `stale/bad`；
- 网关重启后 HMI 能重连；
- 日志不能无限增长。

### 9.4 测试

- 用 Python/`nc` 测本地 IPC；
- 用 `mbpoll`/pymodbus 测 Modbus TCP；
- EC-ECL 数据能到 Modbus TCP；
- CAN 节点数据能到 TCP；
- RS485 节点数据能到 TCP；
- 断开 CAN/RS485/USB 后不崩溃，恢复后能继续。

**本阶段验收：**

- [ ] 网关能同时汇聚 USB/CAN/RS485；
- [ ] 本地 IPC 可用；
- [ ] Modbus TCP 可读；
- [ ] 超时/重连/日志/配置都可用；
- [ ] 已 commit，打 tag：`v0.5-gateway`。

---

## 10. 阶段 9：Qt HMI `ecl-gateway-ui`（约 4 天）

### 10.1 搭界面

- 独立 Qt Widgets 应用，不复用原工程 UI 目录；
- 读 `/run/ecl-gateway/gateway.sock`；
- 总览页：网关状态、EC-ECL 状态、CAN/RS485 状态；
- EC-ECL 页：数值/采样率/时间戳/简单波形；
- CAN 页：节点、收发统计、超时/重传/错误；
- RS485 页：从站、寄存器/状态；
- 日志/告警页；
- 使用 `QAbstractTableModel` + `QTableView`，波形用 `QPainter` 或独立绘图控件。

### 10.2 联调

- 网关断开后 HMI 显示离线并能重连；
- 高频数据不阻塞 UI；
- 窗口关闭/重开正常；
- 不直接打开 `/dev/ttyACM*`、`/dev/ecl_can`、`/dev/ttyS7`；
- 不用 QtCharts 等额外依赖（除非已确认目标系统有）。

**本阶段验收：**

- [ ] HMI 能显示 EC-ECL、CAN、RS485 数据；
- [ ] 能显示统计/告警/日志；
- [ ] 网关闭/启后自动重连；
- [ ] UI 不卡死；
- [ ] 已 commit，打 tag：`v0.6-ui`。

---

## 11. 阶段 10：Buildroot 与部署（约 2～3 天）

### 11.1 准备 overlay

建议 `deploy/overlay/`：

```text
opt/ecl-gateway/bin/ecl-usb-service
opt/ecl-gateway/bin/ecl-gatewayd
opt/ecl-gateway/bin/ecl-gateway-ui
etc/ecl-gateway/gateway.json
etc/init.d/S99ecl-gateway
lib/modules/4.19.232/extra/ecl_can.ko
var/log/ecl-gateway/
```

注意：

- 内核模块必须用内核工具链编译；
- 应用/HMI 用 Buildroot 工具链；
- 模块版本与板端 `uname -r` 一致；
- 不覆盖原 EC-ECL 的 overlay 和源码，使用新 overlay/新镜像名；
- 原 EC-ECL 仓库保持干净。

### 11.2 启动脚本

`S99ecl-gateway` 按顺序：

1. `insmod` 模块（若未加载）；
2. 配置并 `ip link set can0 up`；
3. 启动 `ecl-usb-service`；
4. 启动 `ecl-gatewayd`；
5. 根据显示环境启动 `ecl-gateway-ui`，或交给桌面/手动启动。

确保日志有地方写，启动失败能看到原因。

### 11.3 构建和烧录

- 按 SDK 现有流程编译 Buildroot 和镜像；
- 生成新项目镜像或新 overlay；
- 保留原镜像备份；
- 板端冷启动，检查模块/服务/HMI；
- 不依赖 NFS 手动运行来“假装部署成功”。

**本阶段验收：**

- [ ] 冷启动后模块、服务、HMI 正常；
- [ ] 日志、配置、权限正确；
- [ ] 原 EC-ECL 镜像/工程未被覆盖；
- [ ] 新镜像可以重复构建；
- [ ] 已 commit，打 tag：`v0.7-deploy`。

---

## 12. 阶段 11：完整测试、文档、演示（约 4～5 天）

### 12.1 测试

按开发指南第 11 节跑：

- CAN 全部测试项（1/4/5/6/100/8211/16384、窗口、重传、并发、故障、模块卸载）；
- USB 服务测试；
- RS485/Modbus 测试；
- 网关/HMI 测试；
- 部署测试；
- 24 h 长稳；
- 记录 CPU/内存、错误计数；
- 记录已知问题，不要隐瞒。

### 12.2 文档

- 更新 `README.md`：架构图、依赖、构建命令、运行方式、演示步骤；
- `docs/can-transport-protocol.md` 最终版；
- `docs/test-plan.md` 和实际测试报告；
- `docs/modbus-mapping.md`；
- 截图/波形/演示视频；
- 代码 commit 历史清晰，重要节点有 tag；
- 如需展示，推送到 GitHub/Gitee 私有/公开仓库（注意不要提交密钥和敏感信息）。

### 12.3 交付检查

- [ ] `README` 能让别人按步骤构建；
- [ ] 协议文档和代码一致；
- [ ] 测试报告有实际命令和结果；
- [ ] 24h 长稳通过；
- [ ] 演示视频 3～5 分钟；
- [ ] 原项目、STM32、原镜像未改；
- [ ] 已打 tag：`v1.0`。

---

## 13. 阶段 12：简历、面试和收尾（约 3 天）

### 13.1 修改简历

- 把简历里原来的 `Linux 5.10` 改成 **Linux 4.19.232**；
- 新项目单独列为 **ECL-Gateway**，不要挂在原 EC-ECL 项目下面；
- 项目描述用任务书 13.2 的模板，数字用实测值替换；
- 技术关键词：独立仓库、CAN 多帧内核模块、字符设备、流控、超时重传、RS485/Modbus RTU、Modbus TCP、Qt HMI、Buildroot；
- 写清楚“不改 STM32 固件/不把网关塞进原工程”的工程取舍；
- 不要写“我实现了全部 ISO-TP”，你实现的是自定义 ECL-CAN 多帧协议。

### 13.2 面试准备

至少练熟：

- 3 分钟项目介绍；
- 10 分钟技术讲解（架构 → CAN 协议 → 驱动并发 → 测试数据）；
- 为什么独立项目、为什么不用 MCU、为什么不用 ISO-TP/用户态、为什么用字符设备；
- 流控状态机、超时、重传、seq 回绕、ACK 丢失、多通道；
- CAN 回调/workqueue/timer/lock 规则；
- RS485 方向控制如何保证不截断最后一位；
- 如何测试、如何定位问题、怎么保证稳定性；
- 项目里最难的问题和解决过程。

### 13.3 收尾

- 不再开新功能，冻结代码；
- 保存最终镜像、源码 tag、测试报告和演示视频；
- 推送 Git 仓库（清理密钥、日志、临时文件）；
- 简历、项目描述、面试材料保持技术表述真实。

---

## 14. 卡住时的回退线

| 情况 | 处理方式 |
|---|---|
| 第 3 周末 CAN 模块仍不能双向收发 | 先砍窗口流控，保留 window=1；先让 FIRST/CONT 和 ACK 跑通；记录问题并继续做 USB/网关 |
| 第 4 周 USB 服务没有真实仪器 | 先用 PC 生成 EC-ECL 帧或使用模拟数据，保证服务逻辑和协议解析通过；最后再用真实仪器演示 |
| RS485 现有驱动不可用 | 按开发指南 6.3 做最小驱动，最多 2 天；超过则先用用户态方向验证并在报告中写明限制；不要把项目卡死在 RS485 |
| HMI 进度慢 | 先做“总览 + EC-ECL + CAN 统计”三个页面；波形和 RS485 页面可以延后 |
| 第 6 周末还没到网关 | 冻结扩展项，优先完成“CAN 模块 + 网关 + HMI + 演示”；不要继续加新功能 |
| 第 7 周部署有问题 | 允许 NFS 下演示，但最终文档必须写清“部署未完成部分”；同时保留一个可工作的镜像 |
| 时间不够 | 严格按 `[MVP]` 做，砍掉 MQTT、第二路 CAN、自研 RS485 驱动、复杂趋势图和扩展测试 |

---

## 15. 每天/每周的固定动作

### 每天开始

```bash
# 确认板子还在、网络和 NFS 正常
ssh root@<板子IP> 'uname -r; ip link show can0; ls /mnt/nfs'
```

- 打开 `dmesg -w` 或日志窗口；
- 确认 PC 模拟器/USB-CAN/USB-RS485 连接；
- 确认原 EC-ECL Qt 应用没有抢占 USB。

### 每天结束

```bash
git status
git add <修改的文件>
git commit -m "feat/fix/docs: 清晰描述"
```

- 记录“今天解决了什么、还缺什么、明天第一步”；
- 重要决策写进 `docs/decision-log.md`（可选）。

### 每个里程碑

- 打 tag；
- 更新任务书/测试报告中的实际结果；
- 截图或录一个小视频；
- 记录已知问题。

---

## 16. 常用命令速查

### 编译内核模块

```bash
cd ~/Linux/EC_ECL/ecl-gateway
export KDIR=~/Linux/EC_ECL/rk356x_linux/kernel
export CROSS_COMPILE=~/Linux/EC_ECL/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-
make -C "$KDIR" M="$PWD/kernel/ecl_can" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" modules
```

### 板端加载和 CAN

```bash
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
ls -l /dev/ecl_can
ip link set can0 type can bitrate 500000
ip link set can0 up
ip -details -statistics link show can0
candump -L can0
cansend can0 610#1000000A01020304
```

### 板端串口

```bash
stty -F /dev/ttyS7 115200 cs8 -cstopb -parenb raw -echo
```

### 重要检查

```bash
uname -r
lsmod
dmesg | tail -n 30
cat /proc/devices | grep ecl
cat /proc/interrupts | grep -i can
```

### 运行服务

```bash
/opt/ecl-gateway/bin/ecl-usb-service
/opt/ecl-gateway/bin/ecl-gatewayd
/opt/ecl-gateway/bin/ecl-gateway-ui
```

---

## 17. 常见坑和禁止事项

1. **不要**为了做 RS485 驱动去把板子改成硬件自收发；默认非自收发正好验证软件方向，但先复用现有驱动；
2. **不要**修改 STM32 USB 固件，也不要改原 EC-ECL 工程目录；
3. **不要**让新 HMI 直接打开 `/dev/ttyACM*`，也不要在新 USB 服务运行时启动原 Qt 应用；
4. **不要**在 CAN 中断/回调中睡眠、拿互斥锁或做耗时协议处理；回调只入队，workqueue 处理；
5. **不要**在持有锁时等 ACK，否则 workqueue 无法处理 ACK，必然卡死；
6. **不要**把业务逻辑/Modbus 解析/CAN 多帧全部塞进内核；内核只做传输，网关做协议和业务；
7. **不要**用固定 `sleep` 控制 RS485 方向，必须保证发送完成后再切回接收；
8. **不要**用 CAN FD 设计参数，板载 TJA1040T 是经典 CAN；
9. **不要**在没有测试的情况下改 CAN ID、长度、窗口或错误码；一旦改了，协议文档、模块、模拟器三处必须同时改；
10. **不要**把内核模块用 Qt 的 GCC 编译；
11. **不要**在简历中写 Linux 5.10；板子是 4.19.232；
12. **不要**在最后阶段继续加新功能，先把项目讲透、测稳、能演示。

---

## 18. 最终完成标志

完成以下全部项，项目才算结束：

- [ ] 独立仓库 `ecl-gateway`，有 README、协议文档、测试报告；
- [ ] 原 EC-ECL 工程、STM32 固件、原镜像未修改；
- [ ] `ecl_can.ko` 可编译、可加载、可卸载；
- [ ] CAN 多帧协议通过全部核心测试；
- [ ] EC-ECL USB 服务读取并解析现有仪器数据，未改 USB 协议；
- [ ] RS485/Modbus RTU 有明确验证结论；
- [ ] 网关汇聚 USB/CAN/RS485 并通过 Modbus TCP/本地 IPC 输出；
- [ ] Qt HMI 可展示多源数据和统计；
- [ ] Buildroot 集成、冷启动、独立镜像可用；
- [ ] 24h 长稳通过，有测试数据；
- [ ] 3～5 分钟演示视频；
- [ ] 简历条目和面试材料完成，技术表述真实；
- [ ] 已打 `v1.0` 标签并保留最终镜像/源码。

---

> 建议先按第 0～2 阶段做完，再决定 CAN 多帧协议是否需要微调。每完成一个阶段，你可以把日志、代码结构或测试结果发回来，我可以按验收标准帮你逐项检查，再进入下一阶段。
