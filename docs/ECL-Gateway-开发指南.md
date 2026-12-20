# ECL-Gateway 开发指南

| 项目 | 内容 |
|---|---|
| 项目 | ECL-Gateway —— EC-ECL 工业仪表多协议边缘网关 |
| 版本 | v0.1 |
| 日期 | 2026-12-15 |
| 目标平台 | RK3568，Linux 4.19.232，Buildroot，Qt 5.15.2 |
| 关联文档 | `can-transport-protocol.md`、`ECL-Gateway-任务书.md`、`ECL-Gateway-从零到完成实施步骤.md` |

> 说明：本指南是设计与实现基线，不是最终代码。执行顺序见《从零到完成实施步骤》。所有内核 API 以板子实际使用的 **Linux 4.19.232 源码**为准；协议、任务书和 PC 模拟器必须保持一致。项目不修改 STM32 USB 固件，不向原 EC-ECL 工程追加代码。

---

## 1. 新项目仓库与开发环境

### 1.1 仓库边界

建议在 Ubuntu 虚拟机中新建独立仓库：

```text
~/Linux/EC_ECL/ecl-gateway
```

Windows 侧只放任务书和文档，或在 `06.ECL-Gateway` 中保留设计资料。**不要把代码写进原 `EC_ECL_RK3568_Full_QT` 工程。**

建议目录：

```text
ecl-gateway/
├─ README.md
├─ docs/
│  ├─ architecture.md
│  ├─ can-transport-protocol.md
│  ├─ modbus-mapping.md
│  ├─ test-plan.md
│  └─ interview-notes.md
├─ kernel/
│  └─ ecl_can/
│     ├─ ecl_can.c
│     ├─ ecl_can.h
│     ├─ Makefile
│     └─ README.md
├─ protocol/
│  ├─ protocol_parser.cpp        # 从原项目复用，保留来源说明
│  ├─ protocol_parser.hpp
│  ├─ crc16.cpp
│  └─ crc16.hpp
├─ usb-service/
│  ├─ src/
│  └─ CMakeLists.txt
├─ daemon/
│  ├─ src/
│  └─ CMakeLists.txt
├─ ui/
│  ├─ src/
│  └─ CMakeLists.txt
├─ tools/
│  ├─ can_node_sim.py            # PC 侧 CAN 节点模拟器
│  ├─ ecl_can_test.c             # 板端字符设备测试
│  ├─ modbus_slave_sim.py        # Modbus RTU 从站模拟器
│  └─ ecl_frame_sim.py           # EC-ECL 帧模拟器
├─ deploy/
│  ├─ overlay/
│  ├─ S99ecl-gateway
│  └─ gateway.json
└─ tests/
```

### 1.2 复用原协议代码的规则

- 原项目 `protocol/` 中的 `protocol_parser.*`、`crc16.*` 可以复制到新仓库的 `protocol/`；
- 保留来源注释或 README 说明：来源于 EC-ECL 原工程，仅用于协议兼容；
- 不修改原仓库文件，不修改 STM32 固件；
- 如果后续原协议升级，新项目通过复制/同步处理，不把原工程变成共享仓库。

### 1.3 构建环境

在 Ubuntu 虚拟机上，以实际存在的路径为准：

| 项目 | 参考路径/说明 |
|---|---|
| 内核源码 | `~/Linux/EC_ECL/rk356x_linux/kernel` |
| 内核交叉编译器 | `.../prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-` |
| Buildroot Qt qmake | `~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin/qmake`（以本机 SDK 输出为准） |
| 板端 NFS | `/mnt/nfs` |
| 板端 CAN 接口 | `can0`（以 `ip link` 实际显示为准） |
| 板端 RS485 串口 | `/dev/ttyS7`（UART7，以实际设备树为准） |
| 板端 EC-ECL USB | `/dev/ttyACM0`（以实际枚举为准） |

#### 内核模块编译

```bash
export KDIR=~/Linux/EC_ECL/rk356x_linux/kernel
export CROSS_COMPILE=~/Linux/EC_ECL/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-

cd ~/Linux/EC_ECL/ecl-gateway
make -C "$KDIR" M="$PWD/kernel/ecl_can" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" modules
```

如果内核树还没有准备模块构建环境，先执行：

```bash
make -C "$KDIR" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" modules_prepare
```

注意：

- 内核模块必须使用**内核构建时的 Linaro GCC 6.3.1**，不要用 Qt 的 Buildroot GCC；
- 不要切换到其他内核版本的源码树；
- 模块的 `vermagic` 必须与板端 `uname -r` 一致；
- 内核配置以板子实际 `/proc/config.gz` 和 SDK 内核 `.config` 为准。

#### 应用与 HMI 编译

- 网关守护进程和 HMI 使用 Buildroot 交叉工具链；
- Qt HMI 使用 Buildroot Qt 5.15.2 的 qmake 或 CMake toolchain；
- 构建产物放入 NFS 目录，先在板端运行，再打包进 overlay；
- 不要用主机的 Linux 头文件/库链接目标程序。

### 1.4 板端联调步骤

```bash
# 1) 内核模块
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
dmesg | tail -n 30
ls -l /dev/ecl_can

# 2) CAN 接口
ip link set can0 type can bitrate 500000
ip link set can0 up
ip -details -statistics link show can0
candump can0

# 3) RS485 串口
stty -F /dev/ttyS7 115200 cs8 -cstopb -parenb
ls -l /dev/ttyS7

# 4) USB 串口
ls -l /dev/ttyACM*
```

> 先在一个终端观察 `dmesg`，再执行模块加载/卸载，便于定位问题。

---

## 2. 系统边界与进程模型

### 2.1 进程职责

| 进程/组件 | 职责 | 是否直接访问硬件 |
|---|---|---|
| `ecl_can.ko` | CAN 多帧传输、CAN 收发、流控、重传、统计 | 是：CAN 控制器 |
| `ecl-usb-service` | 读取 EC-ECL USB CDC、解析现有帧协议、发布数据 | 是：`/dev/ttyACM*` |
| `ecl-gatewayd` | 多源数据汇聚、节点模型、Modbus TCP/JSON、配置、日志 | 通过上述组件间接访问 |
| `ecl-gateway-ui` | Qt HMI，显示和操作 | 否，通过本地 IPC |
| PC 模拟器 | 模拟 CAN 节点和 Modbus 从站 | 通过 USB-CAN/USB-RS485 |

启动顺序：

```text
S99ecl-gateway
  1. insmod ecl_can.ko
  2. 配置并 up can0
  3. 启动 ecl-usb-service
  4. 启动 ecl-gatewayd
  5. （可选）启动 ecl-gateway-ui
```

### 2.2 USB 端口占用

- **新项目中 `ecl-usb-service` 独占 EC-ECL USB CDC 端口**；
- 原 EC-ECL Qt 应用如果同时打开 `/dev/ttyACM0`，会发生抢占；
- 新项目演示时不要同时启动原 Qt 应用；
- 如果未来需要两边同时查看，可把原 Qt 应用改成新 USB 服务的客户端，但这属于原项目改造，**不在本项目范围**；
- 新项目的 HMI 不直接读 USB，只从 `ecl-gatewayd` 读取数据。

### 2.3 IPC 约定

建议使用 Unix domain socket，JSON Lines（每行一个 JSON）：

- 路径：`/run/ecl-gateway/gateway.sock`（或 `/tmp/ecl-gateway.sock`）；
- 权限：`0660`，仅本机；
- 请求示例：

```json
{"cmd":"get_nodes"}
```

- 响应示例：

```json
{"ok":true,"nodes":[{"id":1,"source":"ec-ecl-usb","values":[{"name":"iv","value":0.123}],"quality":"good","timestamp_ms":123456}]}
```

MVP 可以先让 HMI 定时轮询 `get_nodes/get_stats`，不必实现复杂订阅机制；后续再考虑推送。

---

## 3. 复用 EC-ECL 帧协议

### 3.1 既有帧格式

现有 EC-ECL 帧（来自原工程 `protocol/protocol_parser.cpp`）的关键约束：

| 字段 | 说明 |
|---|---|
| 同步头 | `0x55 0xAA` |
| 长度 | 小端 16 位；最小 19 字节，最大 `19 + 2048×4 = 8211` 字节 |
| 设备 ID | 1 字节；`0x01` 为 IV，`0x02` 为 ECL |
| 采样频率 | 小端 32 位 |
| 时间戳 | 小端 32 位，毫秒 |
| 样本数 | 小端 16 位 |
| 样本数据 | 小端 float32，样本数 × 4 字节 |
| CRC | CRC16-CCITT-FALSE，覆盖到 CRC 前一字节；小端存放 |
| 帧尾 | `0x0D 0x0A` |

最大帧 8211 字节，因此 CAN 传输层的设计上限应不小于这个值；本指南建议 CAN 传输层支持 **16384 字节**。

### 3.2 复用方式

- 新项目将**完整 EC-ECL 帧**作为 CAN 多帧传输层的 payload；
- 传输层不解析 EC-ECL 内部字段，只负责把字节流可靠地送到对端；
- `ecl-usb-service` 复用原协议解析器，把帧转成内部数据模型；
- `ecl-gatewayd` 把内部数据映射到 Modbus TCP/HMI；
- 不要在 CAN 传输层里再实现一套 EC-ECL CRC 校验，EC-ECL 的 CRC 由上层解析器负责；CAN 自身的 CRC 由控制器负责。

### 3.3 不修改 STM32

- 不修改 STM32 的 USB 描述符、CDC 端点、数据帧格式；
- 不要求 STM32 支持 CAN；CAN 是 Linux 侧扩展的现场总线；
- 现有 EC-ECL 仪器继续走 USB CDC；
- 如需在 CAN 上模拟 EC-ECL 数据，由 PC 侧 `can_node_sim.py` 生成相同帧格式即可。

---

## 4. 自定义 CAN 多帧传输协议（ECL-CAN v0.1）

> 协议 v0.1 已于 2026-12-17 冻结，完整规范见 [`can-transport-protocol.md`](can-transport-protocol.md)；本节为设计和实现摘要，若两者有冲突，以协议文档为准。

### 4.1 设计意图

- 在经典 CAN（8 字节/帧）上传输完整 EC-ECL 帧；
- 支持多个 CAN 节点和多个会话；
- 支持窗口流控、超时和重传；
- 给上层提供 `/dev/ecl_can` 字符设备，避免业务代码直接处理分片；
- 作为自研协议项目，面试时能讲清楚状态机、边界条件和为什么没有直接使用 ISO-TP。

### 4.2 物理层和 ID 规划

| 项目 | 取值 |
|---|---|
| CAN 类型 | 经典 CAN 2.0，11 位标准帧 |
| 数据长度 | 固定 8 字节（未使用字节填 0） |
| 默认波特率 | 500 kbit/s |
| 节点号 node | 0～15 |
| 会话号 session | 0～7 |
| 方向 dir | 0 = host → node，1 = node → host |

CAN ID 计算：

```text
can_id = 0x600 + (node << 4) + (session << 1) + dir
```

范围：`0x600`～`0x6FF`，共 16×8×2 = 256 个 ID。

示例：

| 节点 | 会话 | 方向 | CAN ID |
|---|---|---|---|
| 0 | 0 | host→node | `0x600` |
| 0 | 0 | node→host | `0x601` |
| 1 | 0 | host→node | `0x610` |
| 1 | 0 | node→host | `0x611` |
| 15 | 7 | node→host | `0x6FF` |

约定：

- RK3568 网关为 host，使用 `dir=0` 发送数据，使用 `dir=1` 接收节点数据/控制帧；
- PC 侧节点模拟器为 node，使用 `dir=1` 发送数据/控制帧，使用 `dir=0` 接收主机帧；
- 同一会话的 host 数据和控制帧都在 host ID 上；node 的都在 node ID 上；
- 数据帧和控制帧通过**字节 0 的 flags** 区分，不需要额外 ID；
- 使用本项目的 CAN 节点应使用专用总线，或确保 0x600～0x6FF 不被其他设备占用。

### 4.3 数据帧

| 字节 | FIRST 帧 | CONT 帧 |
|---|---|---|
| 0 | `0x10` | `0x20` |
| 1 | `0x00` | 帧序号 seq，1..255，后续按 256 回绕 |
| 2 | total_len 高字节 | payload[..] |
| 3 | total_len 低字节 | payload[..] |
| 4 | payload[0] | payload[..] |
| 5 | payload[1] | payload[..] |
| 6 | payload[2] | payload[..] |
| 7 | payload[3] | payload[..] |

规则：

- `total_len` 为网络字节序（大端）16 位，范围 1～16384；
- FIRST 帧携带前 4 字节 payload；
- 之后每个 CONT 帧携带 6 字节 payload；
- 接收方根据 `total_len` 计算总帧数，最后一条 CONT 帧的有效载荷之外为 padding（0），接收方忽略；
- 当 `total_len <= 4` 时，只有 FIRST 帧，不需要 CONT；
- 一条消息的总帧数：

```text
total_frames = 1 + ceil((total_len - 4) / 6)
```

> 当 `total_len <= 4` 时 `total_frames = 1`；单帧消息只发送 FIRST，不发送 CONT。

例如：

| 长度 | CONT 帧数 | 总帧数 |
|---|---|---|
| 1 | 0 | 1 |
| 4 | 0 | 1 |
| 5 | 1 | 2 |
| 100 | 16 | 17 |
| 8211 | 1368 | 1369 |
| 16384 | 2730 | 2731 |

- seq 是 8 位，超过 256 帧会回绕；接收方必须结合 `total_len` 正确处理；
- 发包方在重传时 seq 不变；
- FIRST 帧的 seq 固定为 0。

### 4.4 控制帧

控制帧使用与数据帧相同的 CAN ID（按节点/会话/方向），字节 0 为控制类型：

| 类型 | 含义 | byte1 | byte2 | byte3 |
|---|---|---|---|---|
| `0x81` | CTS（允许发送） | next_seq（通常为 1） | window | status |
| `0x82` | ACK（累计确认） | next_seq_expected | window | status |
| `0x83` | NACK（否定确认） | 期望的下一个 seq（next_seq_expected） | window | error |
| `0x84` | ABORT（中止） | 0 | 0 | reason |

- byte 4～7 保留为 0；
- `window` 为 1～8，默认 4；
- `status` 在 CTS/ACK 中必须为 0（v0.1）；错误通过 NACK/ABORT 表达；
- 单帧消息（`total_frames=1`）不使用 CTS，接收方直接回 ACK，`next_seq_expected=1`；ACK 的 `window` 仍填当前接收方窗口；
- 错误码建议：

| error | 含义 |
|---|---|
| 0 | OK |
| 1 | timeout |
| 2 | sequence error |
| 3 | length error |
| 4 | busy / no buffer |
| 5 | aborted by peer |
| 6 | channel not ready / interface down |

### 4.5 流控和重传规则

推荐使用**滑动窗口 + 累计 ACK**：

1. 发送方发送 FIRST；
2. 接收方检查 total_len、通道状态和资源，然后发送 CTS，携带 window；
3. 发送方最多发送 window 个 CONT 帧；
4. 接收方收到一个窗口或消息结束时发送 ACK，携带 `next_seq_expected`；
5. 发送方从上次 ACK 的 next_seq 开始继续发送；
6. 接收方全部收完后发送最终 ACK；发送方确认 `next_seq_expected == total_frames & 0xFF` 后完成；
7. 超时或收到 NACK 时，发送方从上次 ACK 的下一帧重传，重试次数达到上限后失败；
8. 无法接收时，接收方发送 NACK/ABORT。

> 单帧消息（`total_len <= 4`）跳过 CTS 和 CONT：接收方校验 FIRST 后直接发送 ACK（`next_seq_expected=1`），发送方收到该 ACK 即完成。

默认参数建议：

| 参数 | 默认值 | 说明 |
|---|---|---|
| window | 4 | 可配置 1～8；window=1 等价于逐帧等待 |
| CTS timeout | 100 ms | 等待接收方 CTS |
| ACK timeout | 100 ms | 等待一个窗口的 ACK |
| max retries | 3 | 最多 3 次重传（首次发送 + 最多 3 次重传，共最多 4 次尝试） |
| 接收重组超时 | 500 ms | 未收到下一帧时丢弃未完成消息 |
| 最大消息长度 | 16384 | 覆盖 EC-ECL 最大帧 8211 |

注意：

- 这是应用层流控，不替代 CAN 控制器自身的位错误/CRC/自动重传；
- 超时时间要考虑 CAN 总线负载和节点处理延迟；测试中可调整；
- 发送方和接收方必须使用一致的 window、超时和错误码；
- 如果 PC 模拟器与板端参数不一致，会出现“板端一直等 ACK”或“ACK 丢弃”的现象，先检查参数。

### 4.6 推荐状态机

**发送方：**

```text
IDLE
  → 应用 write()
  → SEND_FIRST
  → WAIT_CTS
  → SEND_CONT(window)
  → WAIT_ACK
  → 还有数据？
      是 → SEND_CONT(window) → WAIT_ACK → ...
      否 → DONE
超时 / NACK：
  → 重试（从 last_ack_seq+1 或 FIRST 开始）
  → 超过 max_retries → ERROR / ABORT
```

> 单帧消息例外：发送 FIRST 后直接等待 ACK（`next_seq_expected=1`），不等待 CTS，不发送 CONT。

**接收方：**

```text
IDLE
  → 收到 FIRST
  → 校验 total_len/通道状态
  → 分配重组缓冲，发 CTS
  → 收 CONT，检查 seq
  → 每 window 或结束时发 ACK
  → 收全后交付消息、释放缓冲
超时 / seq 错误 / 资源不足：
  → 丢弃或发 NACK/ABORT，记录统计
```

### 4.7 典型例子（10 字节 payload）

假设节点 1、会话 0，host 发送 10 字节消息 `01 02 03 ... 0A`：

1. Host FIRST（ID `0x610`）：

```text
10 00 00 0A 01 02 03 04
```

2. Node CTS（ID `0x611`）：

```text
81 01 04 00 00 00 00 00
```

3. Host CONT（ID `0x610`）：

```text
20 01 05 06 07 08 09 0A
```

4. Node ACK（ID `0x611`）：

```text
82 02 04 00 00 00 00 00
```

其中 `next_seq_expected=2`，表示期望下一帧 seq=2；因为总帧数为 2，所以本条消息完成。

> 若长度不是 4+6n，最后一帧只使用前若干个字节，剩余字节填 0，接收方按 total_len 忽略。

### 4.8 边界情况和约定

1. **窗口小于消息长度**：按窗口发送，等待 ACK 后继续；
2. **ACK 丢失**：发送方重传上次窗口；接收方应按 seq 判断重复帧，必要时重新发 ACK；
3. **最终 ACK 丢失**：可能导致发送方重传最后窗口、接收方重复交付；建议接收方保留最近完成消息状态一小段时间，对重复帧重新 ACK 而不重复交付，或在网关上层按 EC-ECL 的时间戳/device_id 去重；
4. **重复/乱序帧**：接收方忽略已经接收的重复帧并维持 next_seq；收到过大的 seq 时发 NACK；
5. **seq 回绕**：超过 256 帧时按模 256 处理，接收方结合 total_len 判断结束；
6. **接口 down / bus-off**：CAN 不可用时，发送方超时并返回错误，接收方丢弃未完成消息；恢复后新消息可重新开始，不要求自动续传旧消息；
7. **同一节点同一会话**：只允许一个活动消息；host 和 node 各有一个独立方向状态，建议上位层做请求/响应串行化，MVP 先保证半双工请求-响应；
8. **广播**：v0.1 不支持广播；如需广播，后续增加特殊 node ID 或单独标志；
9. **传输层 CRC**：v0.1 不额外加；EC-ECL 帧已有 CRC，CAN 控制器有 CRC。若后续需要传输层 CRC，必须升级协议版本并同步所有节点。
10. **CTS 丢失**：发送方会重发 FIRST；接收方若正在重组同一消息且 `total_len` 相同，应当视为 FIRST 重传并重新发送 CTS，不丢弃已接收数据；`total_len` 不同才按忙冲突发 NACK error=4；
11. **单帧 ACK 丢失**：接收方可缓存最近完成的单帧；缓存期内收到相同 FIRST 时重发 ACK 而不重复交付；缓存期内的相同内容新消息可能被误判为重复，应用层需要按时间戳/业务去重。

### 4.9 为什么自研，不用 ISO-TP

面试可这样回答：

- 项目中需要在经典 CAN 上传输现有的 EC-ECL 自定义帧，需要固定节点/会话寻址、兼容现有帧格式和 EC-ECL CRC；
- 4.19 板端配置中没有现成的 CAN ISO-TP；可以回移，但需要额外的协议转换和数据映射；
- 自研模块针对本项目的节点/会话、字符设备和 EC-ECL 帧格式做了裁剪，代码更小、便于和现有 USB 协议对齐；
- 同时参考了主线 ISO-TP 的分层、流控和状态机思路，**并不是不知道 ISO-TP**；
- 如果最终目标是接入标准车载/工业诊断生态，后续可以增加 ISO-TP 兼容模式，而不是在 v0.1 里强行支持。

---

## 5. 内核模块 `ecl_can` 设计

### 5.1 对外接口

推荐使用 misc 字符设备，设备节点 `/dev/ecl_can`。

| 操作 | 语义 |
|---|---|
| `open()` | 分配一个可用 channel；默认绑定 node=0/session=0，后续可通过 ioctl 修改 |
| `ioctl(SET_CHANNEL)` | 设置 node/session；仅在没有活动消息时允许 |
| `write()` | host→node 发送一条完整消息；阻塞等待 CTS/ACK，超时/错误返回错误码 |
| `read()` | 读取一条 node→host 完整消息；阻塞或 O_NONBLOCK |
| `poll()` | 读事件/写事件 |
| `ioctl(GET_STATS)` | 获取统计 |
| `ioctl(RESET_STATS)` | 清零统计 |
| `ioctl(SET_TIMEOUT/SET_WINDOW)` | 配置参数 |
| `release()` | 中止该 channel 的发送/重组，释放资源 |

#### ioctl 建议结构

```c
struct ecl_can_addr {
    __u8 node;
    __u8 session;
    __u8 reserved[2];
};

struct ecl_can_stats {
    __u64 tx_messages;
    __u64 rx_messages;
    __u64 tx_frames;
    __u64 rx_frames;
    __u64 retries;
    __u64 cts_timeouts;
    __u64 ack_timeouts;
    __u64 nacks;
    __u64 seq_errors;
    __u64 length_errors;
    __u64 dropped;
    __u64 can_tx_errors;
    __u64 bus_off_events;
};

#define ECL_CAN_IOC_MAGIC 'E'
#define ECL_CAN_IOC_SET_CHANNEL _IOW(ECL_CAN_IOC_MAGIC, 0, struct ecl_can_addr)
#define ECL_CAN_IOC_GET_CHANNEL _IOR(ECL_CAN_IOC_MAGIC, 1, struct ecl_can_addr)
#define ECL_CAN_IOC_GET_STATS   _IOR(ECL_CAN_IOC_MAGIC, 2, struct ecl_can_stats)
#define ECL_CAN_IOC_RESET_STATS _IO(ECL_CAN_IOC_MAGIC, 3)
#define ECL_CAN_IOC_SET_TIMEOUT _IOW(ECL_CAN_IOC_MAGIC, 4, unsigned int)
#define ECL_CAN_IOC_SET_WINDOW  _IOW(ECL_CAN_IOC_MAGIC, 5, unsigned int)
#define ECL_CAN_IOC_SET_RETRIES _IOW(ECL_CAN_IOC_MAGIC, 6, unsigned int)
```

> 具体 ioctl 编号可按项目约定调整；文档和测试程序保持一致即可。

### 5.2 读写语义

- 默认 `read` 阻塞，读完一条完整消息返回消息长度；
- `read` 使用 `O_NONBLOCK` 且队列为空时返回 `-EAGAIN`；
- 用户提供的 buffer 小于消息长度时返回 `-EMSGSIZE`，消息保留在队列头部；
- `write` 接收一个完整 payload（例如一个完整 EC-ECL 帧），阻塞等待发送完成/超时；
- `write` 在 channel 忙时返回 `-EBUSY` 或阻塞等待；MVP 建议返回 `-EBUSY`，由网关做队列和重试；
- `write` 超时返回 `-ETIMEDOUT`，CAN 不可用返回 `-ENETDOWN`/`-EIO`，被信号打断返回相应错误；
- `O_NONBLOCK` 的写可作为扩展：忙时 `-EAGAIN`，空闲时入队后返回长度；错误通过统计和后续状态查询观察；**网关主逻辑使用阻塞写**；
- 不允许用户传入 0 长度消息；长度 1～16384。

### 5.3 推荐数据结构

```c
struct ecl_can_channel {
    u8 node;
    u8 session;
    bool in_use;

    spinlock_t lock;
    struct ecl_can_tx tx;
    struct ecl_can_rx rx;

    struct list_head rx_messages;  /* 已重组完成的消息 */
    wait_queue_head_t read_wq;

    struct ecl_can_stats stats;
    struct list_head node;
};

struct ecl_can_tx {
    u8 *payload;
    size_t total_len;
    u16 total_frames;
    u8 last_ack_seq;
    u8 next_seq;
    u8 window;
    unsigned int retries;
    unsigned long deadline;
    bool active;
};

struct ecl_can_rx {
    u8 *payload;
    size_t total_len;
    size_t received;
    u16 total_frames;
    u8 next_seq;
    unsigned long deadline;
    bool active;
};
```

实际代码可按设计精简；原则是**发送方向、接收方向状态分开，所有跨上下文访问都受锁保护**。

### 5.4 CAN 收发实现要点

#### 查找 CAN 接口

- 模块参数 `ifname` 默认 `can0`；
- 用 `dev_get_by_name(&init_net, ifname)` 获取 `net_device`；
- 注册 `netdevice_notifier`，处理 `NETDEV_UP/DOWN/CHANGE/UNREGISTER`；
- 模块加载时 CAN 接口可能还没 up，不应直接 panic；open/写操作返回 `-ENETDOWN`，等接口 up 后恢复；
- `can_rx_register()` 需要 CAN netdevice 和过滤器；在合适时机注册/注销；
- 卸载时先停定时器/work，再 `can_rx_unregister()`，最后释放 channel 和 netdev 引用。

#### 接收过滤器

建议注册 `0x600` 范围：

```text
can_id   = 0x600
can_mask = 0x700
```

这样只接收 `0x600`～`0x6FF` 范围。收到后：

- 检查是否为经典 CAN、长度是否为 8；
- 计算 node/session/dir；
- 只处理 `dir=1` 的 node→host 帧（如果 CAN 硬件回环把 host 自己发的帧也回调回来，要忽略 `dir=0`）；
- 把 `struct can_frame` 拷贝到内部队列，调度 workqueue；不要在 CAN 回调里做协议状态机、`mutex_lock` 或睡眠。

#### 接收回调与 workqueue

推荐结构：

```text
can_rx_register 回调（软中断上下文）
  → 校验 skb/can_frame
  → 拷贝 can_frame 到环形队列或 skb 队列
  → schedule_work()

workqueue（进程上下文）
  → 取出 can_frame
  → 按数据/控制帧、node/session、方向分发
  → 更新发送方等待的 CTS/ACK
  → 接收重组、发送 ACK/CTS/NACK
  → 将完整消息挂入 read 队列并 wake_up
```

要点：

- 回调中不能睡眠、不能持有会睡眠的锁；
- CAN 回调收到的是 `skb`，注意所有权和释放；如果不确定，直接拷贝 `can_frame` 到内部队列，回调结束释放原 skb；
- 内部队列满时记录 `dropped` 并统计；
- 协议处理放在 workqueue；超时可以单独用 delayed work 或周期性 work 检查；
- 发送/接收状态修改用 spinlock 或 mutex，规则写清楚；**不要在持有锁时等待 ACK**。

#### CAN 发送

- 使用 CAN 核心提供的发送接口（参考 4.19 内核 `net/can/raw.c`、`net/can/bcm.c`）；
- 建议封装 `ecl_can_send_frame(node, session, dir, data, len)`；
- 每次发送一个 8 字节 `can_frame`；
- 发送失败（队列满、接口 down、bus-off）记录错误并让相应等待者失败或重试；
- 控制帧由内核模块发送，不让用户态拼装；
- host 发送数据/控制帧用 `dir=0`；给 node→host 消息回 CTS/ACK 时也用 `dir=0`；
- 从节点收到数据时用 `dir=1`；收到 CTS/ACK 时也在 `dir=1`。

#### 超时、重试和唤醒

- 不要给每个 channel 建一堆 kthread；一个全局 workqueue + 周期检查即可；
- `write` 提交后进入等待队列，由 ACK/超时唤醒；
- 唤醒条件用 `wait_event_interruptible_timeout` 或等价机制；
- `read` 从消息队列取数据，队列空时等待；
- 模块卸载时，必须唤醒所有等待者并检查 `kthread_should_stop`/模块状态，避免卡死；
- 用 `timer_setup`（4.19 支持）或 delayed_work 处理超时，不要在 timer 回调里睡眠；
- 重传时只重传尚未 ACK 的窗口，不要从头重发整条消息（FIRST 超时除外）。

### 5.5 并发与锁的建议

1. `write()` 复制用户 payload 后，将消息交给 channel 的 TX 状态；不要在用户进程上下文里一边持锁一边等 ACK；
2. ACK/CTS 在 workqueue 中处理，更新 `last_ack_seq` 并唤醒写等待者；
3. 一个 channel 同时只允许一个活动 TX 消息；第二个 `write` 返回 `-EBUSY` 或由网关排队；
4. 一个 channel 可以接收 node→host 消息；接收队列满时发 NACK/丢弃并记录；
5. CAN 回调只入队；workqueue 做协议；read/write/ioctl 做用户接口；
6. 模块卸载时先禁止新操作，再 `flush_workqueue()`，最后释放；
7. 测试时建议临时打开 lockdep/DEBUG_ATOMIC_SLEEP（如果板端内核配置允许），排查“回调中睡眠”和锁顺序问题。

### 5.6 模块参数和构建

建议参数：

```c
static char *ifname = "can0";
module_param(ifname, charp, 0444);
MODULE_PARM_DESC(ifname, "CAN interface name");
```

其余参数（`window`、`ack_timeout_ms`、`max_retries`、`max_channels`）可按需要加。

Makefile 参考：

```makefile
obj-m += ecl_can.o
ecl_can-objs := ecl_can.o
```

如果拆成多个源文件，用 `ecl_can-objs := main.o proto.o ...`。内核树构建完成后执行第 1.3 节命令。

### 5.7 调试与自检

- 加载后检查 `/dev/ecl_can`、`dmesg`；
- 用 `tools/ecl_can_test.c` 做基本读写；
- 用 PC 模拟器配合测试；
- 反复 `insmod/rmmod`，检查 `dmesg`、`/proc/slabinfo`、`/sys/kernel/debug/kmemleak`（如果可用）；
- 观察 CAN 错误计数：`ip -details -statistics link show can0`；
- 发生丢帧/超时时，不要只加大 timeout；先确认 PC 模拟器、终端电阻、总线负载和 window 是否匹配。

---

## 6. RS485 方向控制与 Modbus RTU

### 6.1 硬件结论

根据原理图：

- U21 为 SIT3485E；
- `RS485_DIR_GPIO0_C6` 经 **R295 0Ω** 接到收发器的方向控制端；
- Q17、R288、R298、R300 标为 **DNP**；
- 因此默认是**软件方向控制**，不是硬件自收发；
- 方向高 = 发送，方向低 = 接收；
- 手册中的硬件自收发方案是拆 R295 + 焊这些 DNP 件，**本项目不采用**。

### 6.2 第一步：确认现有驱动

先不要急着写新驱动，按顺序检查：

```bash
grep -RIn "topeet,rs485_ctl\|rs485_ctl" ~/Linux/EC_ECL/rk356x_linux/kernel 2>/dev/null | head
ls /sys/bus/platform/drivers | grep -i rs485
dmesg | grep -i -E "485|rs485"
ls -l /dev | grep -i 485
```

- 如果 `rk_485_ctl` 已有驱动并实际控制 GPIO0_C6，先验证它是否满足 Modbus 半双工要求；
- 如果现有驱动可用，**不要重复实现**，把它作为已验证的驱动能力使用；
- 如果现有驱动缺失或时序有问题，再考虑补充最小 platform/misc 驱动；
- ECL-Gateway 的“自研驱动”核心是 CAN 多帧内核模块；RS485 驱动是条件项，不是必须从零写。

#### 6.2.1 已确认的现有驱动行为（2026-12-17 实测）

实际内核源码：`drivers/misc/485_ctrl/rs485_ctl.c`；平台驱动名 `rs485-ctl-gpio`；设备节点 `/dev/rs485_ctl`。

驱动行为：

- probe 时 `gpio_direction_output(ctrl_gpio, 1)`，即 GPIO0_C6 默认置高，默认发送模式；
- `ioctl(fd, 0, 0)`：切换到接收；
- `ioctl(fd, 0, 1)`：切换到发送；
- `ioctl(fd, 1, &state)`：读取当前方向；
- 没有 `.read/.write`，也没有连接 UART 的 TX 完成事件；
- 因此现有驱动只提供**手动 GPIO 开关**，不会自动在 tty 写之前拉高、发送结束后拉低。

当前板端验证到 `gpio-22 (rs485_ctl) out hi`，说明默认处于发送状态；如果直接打开 `/dev/ttyS7` 读写，不一定会切换方向。

复用该驱动时，建议由网关的用户态 RS485 模块统一管理方向：

```c
int dir_fd = open("/dev/rs485_ctl", O_RDWR);
int tty_fd = open("/dev/ttyS7", O_RDWR | O_NOCTTY);

ioctl(dir_fd, 0, 0);              /* 启动后先进入接收 */

/* 发送一帧时 */
ioctl(dir_fd, 0, 1);              /* 进入发送 */
write(tty_fd, frame, length);
tcdrain(tty_fd);                  /* 等 UART 输出完成 */
ioctl(dir_fd, 0, 0);              /* 切回接收 */
```

不要用固定短延时代替 `tcdrain`；最终要用逻辑分析仪/示波器或连续事务验证 DE 时序。`/dev/rs485_ctl` 当前权限为 root 0600，网关如果不用 root 运行，需要处理设备权限。

实测结果（2026-12-17）：使用 `tools/rs485_test.c` 已验证“`state=1` 默认发送 → `dir 0` 切接收 → PC 发送数据板端收到 → 板端 `tx` 后切回接收，PC 收到数据”双向链路通过；`tcdrain` 之后切回接收有效。上位机 VOFA+ 在 `RawData` 数据引擎下能正常显示板端原始 ASCII；`FireWater` 是帧协议引擎，不适合直接显示这类测试字符串。该工具不是正式网关应用，后续把方向切换封装到 RS485/Modbus 管理模块中即可；RS485 bring-up 到此收尾。

### 6.3 如果确实需要写方向驱动

建议接口：

```c
/* 仅示例：/dev/ecl_rs485 */
#define ECL_RS485_IOC_SET_DIR _IOW('R', 0, unsigned int)
/* dir: 0=RX, 1=TX */
```

但需要注意：

- 用户态“写之前拉高、写之后立刻拉低”很容易截断最后一个停止位；
- 至少在发送完成后等待足够的 FIFO/移位寄存器时间，或者在内核里与 UART 的 TX 完成通知联动；
- 最稳妥的做法是使用/扩展已有 `rk_485_ctl` 驱动，或者研究串口驱动是否支持 RS485 模式；
- 如果只能做平台驱动，必须用逻辑分析仪或示波器验证 DE/TX 时序，不能用“sleep 1 ms 看起来能用”作为验收；
- 不要为了写驱动去把硬件改成自收发。

### 6.4 Modbus RTU 主站

- 设备：`/dev/ttyS7`（UART7），以实际设备树为准；
- 典型参数：115200 8N1，Modbus 从站地址和寄存器表可配置；
- 支持功能码：至少 0x03（读保持寄存器），可选 0x04、0x06、0x10；
- 实现超时、重试、从站异常、CRC 错误统计；
- 可以使用 Buildroot 中的 `libmodbus`，也可以自己实现最小 RTU 帧；建议先用库验证，再决定是否替换；
- 方向控制必须和发送时机配合；已确认 `/dev/rs485_ctl` 是手动方向开关（0=接收、1=发送），每次发送前后需要切换，发送后要 `tcdrain` 再切回接收；如果使用 libmodbus，必须封装或使用自定义回调，不能假设它自动控制 GPIO0_C6；
- PC 侧用 USB-RS485 + Modbus Slave/pymodbus 模拟从站；
- 测试：读保持寄存器、写寄存器、超时、从站离线、恢复、1000 次连续事务、方向切换波形（有逻辑分析仪时）。

### 6.5 RS485 验收

- 发送时 DE 为高，接收时 DE 为低；
- 最后一个停止位发送完成后才切回接收；
- 不出现首尾字节截断；
- 连续 1000 次 Modbus 事务无错误；
- 拔线后超时、恢复后重连；
- 如果使用现有驱动，记录“现有驱动已满足，未重复造轮子”的验证结论，而不是假装自己写了驱动。

---

## 7. EC-ECL USB 数据服务

### 7.1 服务职责

- 打开现有 EC-ECL USB CDC 设备（通常是 `/dev/ttyACM0`）；
- 读取字节流，复用原 `protocol_parser` 解析；
- 把 `ProtocolFrame` 转成内部 JSON/数据模型；
- 通过 Unix socket 发布给 `ecl-gatewayd`；
- 统计有效帧、CRC 错误、长度错误、断连次数；
- 不修改 STM32 固件，不修改 USB 描述符。

### 7.2 进程和并发

```text
ecl-usb-service
  ├─ 串口读循环 / QSocketNotifier / 轮询
  ├─ ProtocolParser
  ├─ 本地 IPC server（Unix socket）
  └─ 统计和日志
```

- 服务独占 USB 端口；
- 原 EC-ECL Qt 应用不要同时运行；
- 如果 USB 设备重枚举，服务自动重连；
- 如果 HMI 或网关重启，USB 服务保持运行，不影响数据采集。

### 7.3 与网关的数据约定

建议 IPC 发送：

```json
{
  "type": "ecl_frame",
  "device_id": 2,
  "sample_frequency_hz": 1000,
  "timestamp_ms": 123456,
  "values": [0.001, 0.002, 0.003]
}
```

- EC-ECL 帧本身已有 CRC；解析器会校验；
- 网关按 `device_id`、`timestamp_ms` 做去重和映射；
- HMI 只连接 `ecl-gatewayd`，不直接连接 `ecl-usb-service`；
- 原仪器的字段含义、float 字节序和 CRC 规则与原项目保持一致。

### 7.4 边界

- 不改 EC-ECL USB 协议；
- 不把 USB 服务并入原工程；
- 不要求原 Qt 应用和新服务同时读同一个端口；
- 如果后续需要原 Qt 应用也能显示数据，应把原应用改成 IPC 客户端——这是原项目的后续改造，**不纳入本项目**。

---

## 8. 网关守护进程 `ecl-gatewayd`

### 8.1 推荐实现方式

- 语言：C++17；
- 事件循环：推荐 QtCore（`QCoreApplication`/`QSocketNotifier`/`QTimer`/`QLocalServer`/`QTcpServer`）或纯 POSIX epoll；团队已熟悉 Qt，优先 QtCore 可以降低开发成本；
- CAN：打开 `/dev/ecl_can`，通过 `QSocketNotifier` 监听；
- USB：连接 `ecl-usb-service` 的本地 socket；
- RS485：通过现有驱动/`QSerialPort`/libmodbus 轮询；
- 配置：JSON；
- 日志：文件/CSV/JSON Lines。

无论选哪种框架，保持以下边界：

- 网关不解析 CAN 分段；分段/重组在内核；
- 网关不解析 EC-ECL CRC；USB 服务复用原解析器；
- 网关不直接打开 EC-ECL USB；
- 网关不把业务逻辑放进内核模块。

### 8.2 组件划分

```text
ecl-gatewayd
  ├─ ConfigManager        JSON 配置加载/校验
  ├─ CanManager           /dev/ecl_can 通道、会话、消息
  ├─ UsbServiceClient     Unix socket 接收 EC-ECL 帧
  ├─ ModbusRtuManager     UART7 轮询从站
  ├─ NodeManager          节点/标签/质量/时间戳
  ├─ ModbusTcpServer      MBAP + 功能码 03/04（可选 06/16）
  ├─ LocalIpcServer       给 HMI 的 JSON API
  └─ Logger               日志/CSV，轮转
```

### 8.3 数据模型

```cpp
struct Tag {
    std::string name;
    double value;
    std::string unit;
    std::string quality;   // good / timeout / bad / stale
    uint64_t timestamp_ms;
};

struct Node {
    int id;
    std::string source;    // ec-ecl-usb / can / modbus-rtu
    std::string address;   // device_id / node+session / slave_id
    std::vector<Tag> tags;
};
```

- 每个数据源生成 `Node`；
- 网关按固定周期刷新/聚合；
- 超时数据标记 `stale`/`bad`，不要用旧值冒充实时值；
- HMI 和 Modbus TCP 都从 NodeManager 取统一快照。

### 8.4 配置文件示例

```json
{
  "can": {
    "ifname": "can0",
    "bitrate": 500000,
    "device": "/dev/ecl_can",
    "channels": [
      {"node": 0, "session": 0, "name": "can-node-0"},
      {"node": 1, "session": 0, "name": "can-node-1"}
    ]
  },
  "ec_ecl": {
    "usb_device": "/dev/ttyACM0",
    "socket": "/run/ecl-gateway/usb.sock"
  },
  "rs485": {
    "device": "/dev/ttyS7",
    "baud": 115200,
    "data_bits": 8,
    "parity": "N",
    "stop_bits": 1,
    "slaves": [
      {"id": 1, "name": "modbus-sensor-1"}
    ]
  },
  "modbus_tcp": {
    "listen": "0.0.0.0",
    "port": 502,
    "read_only": true
  },
  "ipc": {
    "socket": "/run/ecl-gateway/gateway.sock"
  },
  "log": {
    "dir": "/var/log/ecl-gateway",
    "max_size_mb": 16,
    "keep_files": 5
  }
}
```

- 端口 502 需要 root/CAP_NET_BIND_SERVICE；开发阶段可以用 1502；
- Modbus TCP 默认 read-only；远程写控制必须显式开启并做权限限制；
- 配置文件校验失败时拒绝启动/保留上一个好配置，并打印错误；
- 支持 `SIGHUP` 重载（可选）；`SIGTERM` 优雅退出。

### 8.5 Modbus TCP 映射

建议先做只读的最小映射：

- 功能码 03/04；
- 每个 Node/Tag 分配一段寄存器；
- float 用两个 16 位寄存器，明确字节序；
- 提供状态/时间戳寄存器，避免上位机只看到旧值；
- 寄存器映射表写入 `docs/modbus-mapping.md` 并固定，不能随意改动；
- 写功能可以后做，且默认关闭；
- 上位机可以用 `mbpoll`/pymodbus 验证。

### 8.6 本地 IPC

- HMI 连接 `gateway.sock`；
- 请求命令示例：`get_nodes`、`get_stats`、`get_config_summary`、`get_logs?lines=100`；
- 响应 JSON 包含 `ok`、`error`、`data`；
- 本地 socket 权限 0660，仅本机用户；
- 不要实现任意 shell/文件读写命令，避免本地提权面。

### 8.7 日志与异常

- 日志目录 `/var/log/ecl-gateway`（或 NFS 调试时 `/mnt/nfs/ecl-gateway/logs`）；
- 按文件大小轮转，保留有限个数；
- 采集故障、CAN/RS485 错误、USB 断连、网关重启都要记录；
- 不要在高频中断/回调里刷日志；网关侧按行数/时间限流；
- 进程异常退出后，由启动脚本/父进程拉起；HMI 要能显示“网关离线”。

---

## 9. Qt HMI `ecl-gateway-ui`

### 9.1 UI 原则

- 独立 Qt Widgets 应用，不复用原 EC-ECL 工程的 UI 代码目录（可复制绘图思路，但不修改原工程）；
- 不使用 QtCharts 等额外依赖，波形用 `QPainter` 或已有绘图代码的独立实现；
- 只通过本地 IPC 访问网关，不直接访问 USB/CAN/RS485；
- UI 不阻塞，网络/数据更新与绘制解耦；
- 网关断开时保留最后数据并明确显示“离线/陈旧”。

### 9.2 推荐页面

1. **总览**：网关状态、数据源状态、节点数、告警；
2. **EC-ECL**：EC/ECL 实时值、采样率、时间戳、简单波形；
3. **CAN**：节点/channel 状态、收发统计、超时/重传/错误计数；
4. **RS485/Modbus**：从站状态、寄存器值、轮询错误；
5. **日志/告警**：最近事件。

### 9.3 通信

- `QLocalSocket` 连接 `/run/ecl-gateway/gateway.sock`；
- 定时轮询 `get_nodes/get_stats`（例如 500 ms/1 s）；
- JSON 解析用 `QJsonDocument`；
- 网关重启时重连；
- 尽量用模型/视图（`QAbstractTableModel` + `QTableView`）而不是大量手工控件；
- 数据洪峰时抽帧/降采样显示，不阻塞 UI。

### 9.4 启动

- 开发时通过 SSH/终端手动启动；
- 产品化时可作为独立 init 服务，或在 QLauncher 增加“ECL Gateway”桌面入口；
- 如果使用 QLauncher，注意原 EC-ECL 应用和新 HMI 都占用 USB 时的冲突，明确同一时间只运行一个数据源服务；
- 新项目默认不让原 EC-ECL Qt 应用自动启动，避免抢 `/dev/ttyACM0`。

---

## 10. Buildroot 与部署

### 10.1 不修改原项目

- 使用新的 overlay 目录，例如 `deploy/overlay/`；
- 原 EC-ECL 项目的源码、镜像、启动项保持独立；
- 新项目产生自己的镜像或独立覆盖层，避免覆盖原版本；
- 如果必须修改 SDK 的 rootfs overlay 配置，只改 SDK 配置以包含新 overlay，不改原 EC-ECL 源码。

### 10.2 安装内容

```text
/opt/ecl-gateway/bin/ecl-usb-service
/opt/ecl-gateway/bin/ecl-gatewayd
/opt/ecl-gateway/bin/ecl-gateway-ui
/etc/ecl-gateway/gateway.json
/etc/init.d/S99ecl-gateway
/lib/modules/4.19.232/extra/ecl_can.ko
/var/log/ecl-gateway/
```

启动脚本 `S99ecl-gateway` 建议：

1. `insmod /lib/modules/4.19.232/extra/ecl_can.ko`（若未加载）；
2. `ip link set can0 type can bitrate 500000; ip link set can0 up`；
3. 启动 `ecl-usb-service`（若存在）；
4. 启动 `ecl-gatewayd`；
5. 根据显示环境启动 `ecl-gateway-ui`，或交给 QLauncher/桌面。

- 使用 `start-stop-daemon` 或 BusyBox 等价命令；
- 日志重定向到文件；
- 启动失败要能在 `dmesg`/日志中看到原因；
- 不要写死“USB 设备一定是 ttyACM0”，配置可调整。

### 10.3 构建与打包

- 内核模块：按第 1.3 节编译，复制 `.ko` 到 overlay；
- 网关/服务/HMI：Buildroot 工具链编译，复制到 overlay；
- 模块版本要与板端内核一致；
- 最终执行 SDK 的 Buildroot/镜像构建流程（`./build.sh buildroot`，`./build.sh updateimg` 或项目实际流程）；
- 保留原镜像，生成新项目命名的镜像/覆盖层；
- 在板端做冷启动验证，不能只验证 NFS 手动运行。

### 10.4 NFS 调试

- 模块和可执行文件放 NFS，板端直接 `insmod`/运行；
- 配置文件也放 NFS，避免每次改配置都重刷；
- 调试稳定后再固化进 overlay；
- NFS 不可用时，板端启动服务应给出明确错误，不能卡死整个启动流程。

---

## 11. 测试计划

### 11.1 测试工具

| 工具 | 用途 |
|---|---|
| USB-CAN 分析仪 | CAN 节点模拟、抓包、错误帧观察 |
| USB-RS485 | Modbus RTU 从站模拟、方向/波形观察 |
| 逻辑分析仪/示波器（有则用） | RS485 DE/TX 时序 |
| `can-utils` | `candump/cansend/cangen/canbusload` |
| pymodbus/Modbus Slave | Modbus 从站模拟 |
| `mbpoll`/pymodbus | Modbus TCP 客户端 |
| 板端串口/SSH | 运行和查看日志 |
| `kmemleak`、`slabinfo` | 内存泄漏检查（若板端配置支持） |

### 11.2 测试矩阵

#### CAN 传输层

| 编号 | 测试 | 期望 |
|---|---|---|
| CAN-01 | 模块加载/卸载 | `/dev/ecl_can` 出现/消失，`dmesg` 无异常 |
| CAN-02 | 1/4 字节消息 | FIRST 单帧完成 |
| CAN-03 | 5/6/7 字节消息 | FIRST + CONT，长度正确，padding 忽略 |
| CAN-04 | 100/300/8211/16384 字节消息 | 重组字节完全一致 |
| CAN-05 | 序号回绕 | >256 帧消息正确 |
| CAN-06 | 窗口 1 和 4 | 流控/累计 ACK 正常 |
| CAN-07 | 丢帧/ACK 丢失/超时 | 重传生效，最终成功或正确失败 |
| CAN-08 | NACK/ABORT | 错误码和状态正确 |
| CAN-09 | 多 channel 并发 | 不同 node/session 不串包 |
| CAN-10 | CAN 接口 down/up | 返回错误，恢复后可继续 |
| CAN-11 | bus-off/错误帧 | 统计正确，恢复机制有效 |
| CAN-12 | read 短 buffer、O_NONBLOCK、poll | 语义正确 |
| CAN-13 | 模块卸载时仍有等待者 | 不卡死、不崩溃 |
| CAN-14 | 24 h 连续收发 | 无泄漏、无崩溃 |

#### EC-ECL USB

| 编号 | 测试 | 期望 |
|---|---|---|
| USB-01 | 真实仪器或 PC 模拟帧 | 解析正确，字段/数值正确 |
| USB-02 | CRC/长度/帧尾错误 | 统计增加，丢弃异常帧 |
| USB-03 | USB 拔插 | 自动重连 |
| USB-04 | 与原 Qt 应用同时运行 | 明确冲突，文档说明，不静默抢串口 |

#### RS485/Modbus RTU

| 编号 | 测试 | 期望 |
|---|---|---|
| RTU-01 | 读保持寄存器 | 数值正确 |
| RTU-02 | 写寄存器（如支持） | 从站状态变化 |
| RTU-03 | 方向切换 | 无首尾字节截断，DE 时序正确 |
| RTU-04 | 从站离线/超时 | 超时、错误统计、恢复 |
| RTU-05 | 1000 次连续事务 | 无错误 |
| RTU-06 | 现有驱动验证 | 记录使用现有驱动还是自研驱动 |

#### 网关/HMI

| 编号 | 测试 | 期望 |
|---|---|---|
| GW-01 | EC-ECL USB → 网关 → HMI | 实时显示 |
| GW-02 | CAN → 网关 | 节点数据/状态可见 |
| GW-03 | Modbus RTU → 网关 | 节点数据可见 |
| GW-04 | 网关 Modbus TCP | 上位机读到正确寄存器 |
| GW-05 | 网关重启 | HMI 自动重连 |
| GW-06 | 配置错误/重载 | 不崩溃，错误明确 |
| GW-07 | 日志轮转 | 不占满磁盘 |
| UI-01 | 数据洪峰 | UI 不冻结 |
| UI-02 | 节点离线 | 显示 stale/离线 |
| UI-03 | 关闭 HMI | 网关继续运行 |

#### 部署

| 编号 | 测试 | 期望 |
|---|---|---|
| DEP-01 | 冷启动 | 模块/服务/HMI 启动顺序正确 |
| DEP-02 | 独立镜像/overlay | 不破坏原 EC-ECL 镜像/工程 |
| DEP-03 | 20 次重启 | 无偶发失败 |
| DEP-04 | 24 h 运行 | CPU/内存/日志稳定 |

### 11.3 关键测试用例细节

**CAN 节点模拟器环境（2026-12-19 确认）**：

- 实际 USB-CAN 分析仪为 LC/艾尔赛 USB-CAN 分析仪（VID `2E3C` / PID `5750`），配套 `CAN_LIN_Tool V5.0`；
- 分析仪在 Windows 上是 COM16（USB CDC 虚拟串口，9600 8N1）；COM17 是 USB-RS485，不要混用；
- 使用前关闭 `CAN_LIN_Tool` 释放 COM16，并确认分析仪与板端 `can0` 都为 500 kbit/s；
- 安装 pyserial 后运行：`python -m tools.can_node_sim --transport lc-serial --port COM16 --node 1 --session 0`；
- 厂商分析仪不使用 python-can，而是 20 字节定长串口协议；详见 `tools/README.md` 和 `hardware-check.md` 9.4。

**CAN-04（8211 字节）**：

1. 使用 `tools/can_node_sim.py` 作为 node 1；
2. 板端通过 `/dev/ecl_can` 写入 8211 字节 EC-ECL 帧或随机字节；
3. 模拟器按协议重组，回传/打印长度和哈希；
4. 反向：模拟器发送，板端读取，比较 SHA256/逐字节；
5. 记录耗时、重传次数、总线错误计数。

**CAN-07（重传）**：

- 模拟器故意忽略第一个/某个窗口的 ACK 或 CTS；
- 观察板端是否重传、是否在最大重试后返回超时；
- 统计中 `retries`/`ack_timeouts` 增加；
- 不同时破坏 CAN 硬件错误，避免混淆。

**CAN-09（并发）**：

- 节点 0/1、session 0/1 同时运行；
- 检查数据不串 channel；
- 可用 4 个 channel 并发；
- 观察 CPU/锁争用。

**RTU-03（方向）**：

- 示波器/逻辑分析仪接 DE 和 TX；
- 确认 DE 高电平覆盖整个发送帧，最后停止位之后才拉低；
- 若没有仪器，用 1000 次不同长度/波特率的事务检查是否偶发 CRC 错误。

### 11.4 测试报告模板

```markdown
# ECL-Gateway 测试报告
- 日期：
- 板端内核：`uname -r`
- 交叉编译器：
- 模块版本/哈希：
- 测试工具：
- 通过的测试：
- 失败/已知问题：
- 关键指标（消息长度、耗时、重传、错误计数、CPU/内存）：
- 复现步骤：
```

---

## 12. 调试清单

### 12.1 CAN 不通

1. `ip link set can0 type can bitrate 500000` 是否执行；
2. `ip link set can0 up` 是否成功；
3. `ip -details -statistics link show can0` 看 error counters/bus-off；
4. `candump can0` 能否看到原始帧；
5. 120 Ω 终端、CAN_H/CAN_L、共地；
6. USB-CAN 分析仪的波特率/模式是否一致；
7. 是否误用了 CAN FD；
8. 模块 filter 是否覆盖 0x600～0x6FF、是否只处理 dir=1；
9. 是否在 CAN 回调里睡眠/持锁；
10. 是否 PC 模拟器只实现了部分协议（例如没回 CTS/ACK）。

### 12.2 RS485/Modbus 不通

1. `/dev/ttyS7` 是否存在；
2. GPIO0_C6 方向控制是否在动作（看逻辑分析仪/现有驱动日志）；
3. A/B 是否接反、是否共地；
4. 波特率、数据位、校验、停止位；
5. 从站地址、寄存器地址、功能码；
6. 帧间隔、超时、重试；
7. 现有 `rk_485_ctl` 驱动是否被禁用/覆盖；
8. 是否两个程序同时打开同一串口。

### 12.3 USB 数据异常

1. `ecl-usb-service` 是否独占 `/dev/ttyACM*`；
2. 原 Qt 应用是否也在运行；
3. 权限、udev、设备重枚举；
4. CRC/长度错误统计；
5. 是否把 EC-ECL 帧当成 CAN 传输层 payload 时破坏了原始字节；
6. 是否误改 USB CDC 描述符/协议。

### 12.4 内核模块问题

1. `insmod` 返回的 errno；
2. `dmesg` 中的 `vermagic`/API 错误；
3. 是否用了错误的内核版本头文件；
4. 是否在 atomics/softirq 中睡眠；
5. timer/work 的启动/停止是否成对；
6. `can_rx_register`/`can_rx_unregister` 是否成对；
7. 模块卸载前是否还持有 netdev 引用；
8. 是否在持有 spinlock 时 `copy_to_user` 或等待；
9. 是否在 write 等待 ACK 时持有 workqueue 需要的锁；
10. 反复 load/unload 看内存/警告。

### 12.5 构建/部署问题

1. 内核模块编译工具链是否与内核一致；
2. 模块 `vermagic` 与 `uname -r` 是否一致；
3. Buildroot Qt 库路径和插件（platforms）是否打包；
4. 环境变量/QPA 平台（Weston/Wayland）是否正确；
5. overlay 是否真的进入镜像；
6. 启动脚本里的绝对路径/权限；
7. NFS 可用性和挂载顺序；
8. 原镜像是否被误覆盖。

---

## 13. 推荐实施顺序

1. **第 1 周**：建仓库、搭硬件测试拓扑、确认 CAN/RS485 接口、写协议文档和 PC 模拟器骨架；
2. **第 2 周**：`ecl_can` 最小内核模块：打开 CAN、注册过滤器、FIRST/CONT 单消息收发、字符设备读写；
3. **第 3 周**：流控/超时/重传/多 channel；用 PC 模拟器做完整测试；
4. **第 4 周**：EC-ECL USB 服务、协议解析复用、IPC；
5. **第 5 周**：RS485/Modbus RTU 验证、网关 `ecl-gatewayd`、Modbus TCP；
6. **第 6 周**：Qt HMI、与网关联调；
7. **第 7 周**：Buildroot 集成、启动服务、冷启动、压力/故障测试；
8. **第 8 周**：文档、演示视频、简历和面试准备，留缓冲。

如果时间不足，严格按任务书的 MVP/扩展项裁剪；**优先保证 CAN 驱动 + 网关 + HMI 主链路能演示**。

---

## 14. 面试准备清单

完成后，至少能回答：

1. 为什么 ECL-Gateway 不直接做在原 EC-ECL 工程里？
2. 为什么 MCU 继续做采集，RK3568 做网关/HMI？
3. 为什么 CAN 多帧放内核，而不是用户态？
4. 为什么自研多帧协议，不用 ISO-TP？如何保证和标准协议一样可靠？
5. CAN ID 的 node/session/dir 如何划分？为什么不用 CAN FD？
6. FIRST/CONT 帧怎么分片？长度、seq、padding、seq 回绕怎么处理？
7. 窗口流控的 CTS/ACK/NACK/ABORT 状态机怎么设计？
8. 超时/重传/重复帧/最终 ACK 丢失怎么处理？
9. CAN 回调、workqueue、timer、锁、等待队列怎么配合？为什么不能在回调里睡眠？
10. CAN 接口 down/up 和 bus-off 怎么恢复？模块卸载怎么保证不残留？
11. `/dev/ecl_can` 的 read/write/poll/ioctl 语义是什么？短 buffer、非阻塞、信号中断怎么处理？
12. RS485 为什么不是硬件自收发？方向控制如何保证不截断最后一位？
13. 如何确认现有 `rk_485_ctl` 驱动是否可复用？为什么不重复造轮子？
14. Modbus RTU/TCP 的帧格式、超时、CRC、寄存器映射？
15. EC-ECL USB 服务如何在不改 STM32 的情况下接入？IPC 怎么设计？
16. 为什么两个进程不能同时打开 `/dev/ttyACM0`？如何解决？
17. 测试怎么设计？怎么模拟节点、丢帧、ACK 丢失、总线错误、断线？
18. 项目里有哪些指标？如何证明稳定性和性能？

---

## 15. 附录：协议常量与测试命令

### 15.1 协议常量

```c
#define ECL_CAN_BASE_ID        0x600
#define ECL_CAN_NODE_MAX       16
#define ECL_CAN_SESSION_MAX    8
#define ECL_CAN_DIR_HOST       0
#define ECL_CAN_DIR_NODE       1
#define ECL_CAN_MAX_PAYLOAD    16384
#define ECL_CAN_DEFAULT_WINDOW 4
#define ECL_CAN_DEFAULT_TIMEOUT_MS 100
#define ECL_CAN_DEFAULT_RETRIES 3
```

### 15.2 CAN 测试命令

```bash
ip link set can0 down
ip link set can0 type can bitrate 500000
ip link set can0 up
ip -details -statistics link show can0
candump -L can0
cansend can0 610#1000000A01020304
```

### 15.3 常用观察命令

```bash
dmesg -w
ls -l /dev/ecl_can /dev/ttyS7 /dev/ttyACM*
ip -details -statistics link show can0
cat /proc/interrupts | grep -i can
cat /sys/kernel/debug/gpio 2>/dev/null | head
```

### 15.4 版本和交付检查

- [ ] `ecl_can.ko` 能在板端加载；
- [ ] 原 EC-ECL 仓库 `git status` 干净；
- [ ] STM32 固件未修改；
- [ ] 新仓库有 README、协议文档、测试报告；
- [ ] 冷启动和 24 h 测试通过；
- [ ] 演示视频和简历条目已完成；
- [ ] 能回答第 14 节的问题。

---

## 16. 待确认事项（与任务书同步）

1. 板端 CAN 设备名和默认波特率（建议 `can0`、500 kbit/s）；
2. 是否采用 `0x600 + (node<<4) + (session<<1) + dir` 的 ID 规划；
3. EC-ECL 帧是否必须全部支持到 8211 字节；
4. 现有 `rk_485_ctl` 驱动是否能满足方向控制，是否需要自研；
5. Modbus TCP 寄存器映射和默认是否只读；
6. HMI 是否由 QLauncher 启动，还是单独 init 服务；
7. 新项目采用独立镜像还是同一镜像切换服务；
8. 是否用真实 EC-ECL 仪器做演示，还是先用 PC 模拟器。
