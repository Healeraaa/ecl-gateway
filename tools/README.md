# ECL-Gateway tools

本目录包含：

- `rs485_test.c` / `rs485_test`：板端 RS485 bring-up 测试工具；
- `proto.py`：ECL-CAN v0.1 纯 Python 协议参考实现；
- `tests/test_proto.py`：协议和状态机单元测试；
- `requirements.txt`：PC 节点模拟器的 pyserial 依赖；
- `ecl_can_test.c`：`/dev/ecl_can` 内核模块基础接口测试；
- `ecl_can_stats_test.c`：`/dev/ecl_can` 接收统计测试；
- `ecl_can_codec_test.c`：ECL-CAN 帧编解码单元测试；
- `ecl_can_tx_test.c`：host→node 多帧 write 发送测试；
- `ecl_can_rx_test.c`：node→host 完整消息 read/poll 测试；
- `can_multi_node_sim.py`：同一 USB-CAN 上的多端点并发模拟器；
- `can_fault_node_sim.py`：首个 CTS 注入 NACK/ABORT 的故障模拟器。
- `ecl_usb_client.py` / `ecl_usb_client.c`：最小 EC-ECL USB Unix socket 客户端；
- `ecl_usb_sim.py`：PTY 模拟 EC-ECL USB CDC 数据的联调工具。

ECL-Gateway 板端 RS485 最小测试工具，用于验证：

- `/dev/rs485_ctl` 手动方向控制；
- `/dev/ttyS7` 的 115200 8N1 收发；
- USB-RS485 ↔ 板端 A/B 的物理链路。

这是 bring-up 测试工具，不是最终网关应用；后续 Modbus RTU/网关正式实现再复用它里面的方向切换逻辑。

## 文件

```text
tools/
├─ rs485_test.c
└─ README.md
```

## 交叉编译

在 Ubuntu VM 上：

```bash
BIN=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
$BIN/aarch64-buildroot-linux-gnu-gcc -O2 -Wall -Wextra -D_GNU_SOURCE \
    -o rs485_test rs485_test.c
```

确认：

```bash
file rs485_test
# ELF 64-bit LSB executable, ARM aarch64
```

## 部署

把 `rs485_test` 放到 NFS 目录，板端执行路径示例：

```text
/mnt/nfs/ecl-gateway/rs485_test
```

当前板端已经创建 `/mnt/nfs/ecl-gateway`，并把工具源码和二进制放在了里面。

## 板端运行

```bash
# 查看当前方向（1=发送，0=接收）
/mnt/nfs/ecl-gateway/rs485_test state

# 切到接收
/mnt/nfs/ecl-gateway/rs485_test dir 0

# 接收测试：5 秒内等待 PC 发数据
/mnt/nfs/ecl-gateway/rs485_test rx 5000

# 发送测试：切 TX -> 写 ttyS7 -> tcdrain -> 切回 RX
/mnt/nfs/ecl-gateway/rs485_test tx HELLO_FROM_BOARD
```

## PC 侧设置

- 设备：USB-RS485 对应的 COM 口（本次测试使用 COM17，FTDI USB Serial Port）；
- 串口参数：115200，8N1，无流控；
- 测试 PC→板端：先让板端执行 `rx 5000`，再在 PC 发送数据；
- 测试板端→PC：先打开 PC 串口接收，再在板端执行 `tx ...`。

## 已验证结果（2026-12-17）

- `rs485_test state`：上电默认 `1 (TX)`；
- `rs485_test dir 0`：成功切到 `0 (RX)`；
- PC 发送 `HELLO_RS485\n`，板端收到 12 字节；
- 板端发送 `HELLO_FROM_BOARD`，PC 收到 16 字节；
- VOFA+ 切换到 `RawData` 数据引擎后，PC 正常显示 `HELLO_FROM_BOARD`；
- `dmesg` 出现 `ttyS7 - failed to request DMA, use interrupt mode`，不影响通信。

## 注意

- `/dev/rs485_ctl` 当前是 `root:root 0600`；测试用 root；
- 驱动是手动方向控制，不是自动方向；发送完成要用 `tcdrain()` 再切回接收；
- 最终产品要验证最后停止位，有条件时用逻辑分析仪/示波器看 DE/TX 时序；
- 原 EC-ECL 工程和 STM32 固件均不修改。

## 上位机显示注意

- `tx` 发送的是原始字符串，**不会自动追加 CRLF**；
- VOFA+ 的 `FireWater` 是数据帧协议引擎，适合按协议解码后绘图，不适合直接把 `HELLO_FROM_BOARD` 当 ASCII 文本观察；
- 如果只想看 RS485 调试文本，建议使用普通串口助手（SSCOM、MobaXterm、PuTTY 等）或把测试字符串加上换行；本次已用 PowerShell 在 COM17 上验证收到 `HELLO_FROM_BOARD`，也在 VOFA+ 的 RawData 模式下确认收到；
- 如果 VOFA+ 的 Rx/Tx 日志里只出现你发送的 `reboot loader`、`right`，先确认当前日志页是 Rx 还是 Tx、是否被适配器回显，以及数据引擎是不是 FireWater。

## ECL-CAN 协议参考实现（proto.py）

`tools/proto.py` 实现了 ECL-CAN v0.1 的纯 Python 参考逻辑：

- `can_id(node, session, direction)`；
- `build_first()` / `build_cont()` / `build_ctrl()`；
- `parse_frame(can_id, data)`；
- `HostSession` / `NodeSession` 状态机；
- `poll(now_ms)`、`feed(frame, now_ms)`、`send_message(payload, now_ms)` 的事件驱动接口。

单元测试在 `tests/test_proto.py`：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
python3 -m unittest discover -s tests -v
```

2026-12-19 的验证结果：

- VM Python 3.6.9：29 个协议测试通过；
- Windows Python 3.12：29 个协议测试通过；
- 覆盖长度 1/4/5/6/100/300/8211/16384 字节、window 1/4、seq 回绕、CTS/ACK 丢失、NACK、超时失败、单帧 ACK 缓存、双节点/双会话并发。

## PC 节点模拟器（can_node_sim.py）

`tools/can_node_sim.py` 把 `NodeSession` 接到 CAN 传输：

- 当前实际硬件是 **LC/艾尔赛 USB-CAN 分析仪**（VID_2E3C/PID_5750，配套 `CAN_LIN_Tool V5.0`），通过 USB CDC 虚拟串口 COM16、9600 8N1 接入；
- `lc-serial` 后端：接收 host 的 FIRST/CONT，自动回 CTS/ACK；
- 支持 `--send-hex` 或 `--send-length` 主动发 node→host 消息；
- 记录消息长度、SHA-256、CRC32、首帧到完成的耗时；
- 支持 `--window`、CTS/ACK 超时和确定性丢包注入（`--drop-ack-once`、`--drop-cts-once`、`--drop-cont-once` 等）；
- 支持 `--drop-incoming-ack-once`，模拟 node 侧丢失 host 的 ACK，用于验证最终 ACK 丢失/完成缓存；
- `--transport loopback` 可在没有硬件时做离线自测。

`lc-serial` 需要先安装 pyserial：

```bash
python -m pip install pyserial
```

使用前先关闭 `CAN_LIN_Tool` 释放 COM16；在工具中把 CAN 总线波特率设为 500 kbit/s，并确认板端 `can0` 也是 500 kbit/s。

常用命令：

```bash
# 监听 host→node（默认就是 lc-serial + COM16）
python -m tools.can_node_sim --transport lc-serial --port COM16 --node 1 --session 0

# node→host 主动发送 5 字节测试消息，1 秒后发送
python -m tools.can_node_sim --transport lc-serial --port COM16 \
    --send-hex 0102030405 --send-delay-ms 1000

# 记录每个 CAN 帧，便于核对 CTS/ACK
python -m tools.can_node_sim --transport lc-serial --port COM16 --log-frames
```

该分析仪的 20 字节定长协议（由厂商工具逆向确认）：

```text
byte 0        : 0x01
bytes 1..8    : 8 字节 ID 字段；标准帧 ID 放在前 4 字节（小端），后 4 字节填 0
bytes 9..10   : 帧属性；标准数据帧观察为 0x00 0x00
byte 11       : DLC（ECL-CAN 固定为 8）
bytes 12..19  : 8 字节 CAN 数据
```

接收时分析仪返回的 ID 字段后 4 字节可能为 `F9 FF FF FF`，解析标准帧时只取前 4 字节。该协议是分析仪的 UART/USB CDC 封装，不是 ECL-CAN 本身的传输层协议。

其他支持 `python-can` 的适配器仍可用 `--transport python-can`：

```bash
python -m pip install python-can
python -m tools.can_node_sim --transport python-can --interface gs_usb --channel 0 --bitrate 500000
```

离线自测：

```bash
python -m tools.can_node_sim --transport loopback --loopback-length 300
python -m tools.can_node_sim --transport loopback --loopback-length 8211 --window 1
python -m tools.can_node_sim --transport loopback --loopback-length 300 --drop-ack-once
```

当前已验证：

- Windows Python 3.12：42 个测试通过；
- VM Python 3.6.9：同样通过；
- 离线 loopback 验证了 300/8211 字节、window 1/4，以及 ACK/CTS/CONT 丢包恢复；
- 真实 USB-CAN（COM16，500 kbit/s）已验证：
  - host→node：10 字节多帧，node 收到并回 CTS/ACK，板端 `candump` 抓到 0x611 控制帧；
  - node→host：`--send-hex 0102030405060708090A` 主动发送 10 字节多帧，node 完成 TX。

### 多通道节点模拟器（can_multi_node_sim.py）

`tools/can_multi_node_sim.py` 在同一个 COM 口上创建多个 `node:session` 端点，用于多通道并发测试：

```powershell
python -m tools.can_multi_node_sim --endpoints 1:0,2:1 ^
    --port COM16 --duration-s 15 --log-frames
```

板端可同时启动两个 channel 写入：

```bash
/mnt/nfs/ecl-gateway/ecl_can_tx_test 1 0 100 > /tmp/tx1.log 2>&1 &
/mnt/nfs/ecl-gateway/ecl_can_tx_test 2 1 50 > /tmp/tx2.log 2>&1 &
```

周期发送（压力测试）示例：

```powershell
python -m tools.can_multi_node_sim --endpoints 1:0,2:0 ^
    --port COM16 --duration-s 3600 ^
    --send-endpoint 2:0 --send-length 300 --send-interval-ms 2000
```

此时 1:0 作为 host→node 被动响应端点，2:0 每 2 秒主动发送一条 node→host 消息；板端可同时用 `ecl_can_tx_test 1 0 300` 循环发送、用 `ecl_can_rx_test 2 0 300 5000` 循环接收。

### 故障注入节点模拟器（can_fault_node_sim.py）

`tools/can_fault_node_sim.py` 把 node 发出的第一个 CTS 替换为 NACK 或 ABORT：

```powershell
# 可重试 NACK，host 应重发 FIRST 并最终成功
python -m tools.can_fault_node_sim --mode nack --node 1 --session 0

# ABORT，host write 应返回 -ECANCELED
python -m tools.can_fault_node_sim --mode abort --node 1 --session 0
```

配合板端 `ecl_can_tx_test 1 0 100` 可验证 `nacks`、`retries` 统计和错误返回码。

模块参数 `max_channels` 默认 8；加载时可改为：

```bash
insmod /mnt/nfs/ecl-gateway/ecl_can.ko max_channels=2
```

同一 `(node, session)` 只能显式绑定一个 channel，重复 `SET_CHANNEL` 返回 `-EBUSY`。

## 内核模块基础测试（ecl_can_test.c）

`tools/ecl_can_test.c` 用于步骤 4.1 的 `/dev/ecl_can` 基础接口验证：

- 默认 node/session、SET/GET_CHANNEL；
- 非法 channel 是否返回 `EINVAL`；
- GET_STATS / RESET_STATS；
- SET_TIMEOUT / SET_WINDOW / SET_RETRIES；
- read/write 的 `EAGAIN` 和 poll 的基础返回。

在 VM 上编译：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
BUILDROOT=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
"$BUILDROOT/aarch64-buildroot-linux-gnu-gcc" -Wall -I kernel/ecl_can \
    -o /home/nfs/ecl-gateway/ecl_can_test tools/ecl_can_test.c
```

板端加载模块后运行：

```bash
insmod /mnt/nfs/ecl-gateway/ecl_can.ko
ls -l /dev/ecl_can
/mnt/nfs/ecl-gateway/ecl_can_test
rmmod ecl_can
```

## 内核模块接收统计测试（ecl_can_stats_test.c）

`tools/ecl_can_stats_test.c` 用于步骤 4.2/5.1/6.3：保持 `/dev/ecl_can` 打开，设置 channel、清零统计，等待外部发送 CAN 帧后打印 `rx_frames`、`rx_messages`、`length_errors`、`seq_errors`、`dropped`、`bus_off_events`。

在 VM 上编译：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
BUILDROOT=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
"$BUILDROOT/aarch64-buildroot-linux-gnu-gcc" -Wall -I kernel/ecl_can \
    -o /home/nfs/ecl-gateway/ecl_can_stats_test tools/ecl_can_stats_test.c
```

板端用法：

```bash
/mnt/nfs/ecl-gateway/ecl_can_stats_test <node> <session> <wait_ms> <expected_rx_frames>
```

例如等待 2.5 秒并期望收到 1 个 0x601 帧：

```bash
/mnt/nfs/ecl-gateway/ecl_can_stats_test 0 0 2500 1 > /tmp/ecl_stats.log 2>&1 &
# 在此期间由 PC USB-CAN 分析仪发送 0x601 标准帧
sleep 3
cat /tmp/ecl_stats.log
```

`0x600` 是 host→node 方向，驱动会忽略，不计入 `rx_frames`。5.3 实现消息重组后，完整消息会递增 `rx_messages`。

## 帧编解码测试（ecl_can_codec_test.c）

`tools/ecl_can_codec_test.c` 直接包含 `kernel/ecl_can/ecl_can_codec.h`，不需要加载内核模块，用于验证：

- CAN ID 构造/解析；
- FIRST/CONT/CTS/ACK/NACK/ABORT 编解码；
- 非法长度、非法序号、非法控制字段；
- 编解码边界条件。

在 VM 上用主机 GCC 直接运行：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
gcc -Wall -Wextra -I kernel/ecl_can -o /tmp/ecl_can_codec_test tools/ecl_can_codec_test.c
/tmp/ecl_can_codec_test
```

也可以交叉编译到板端：

```bash
BUILDROOT=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
"$BUILDROOT/aarch64-buildroot-linux-gnu-gcc" -Wall -I kernel/ecl_can \
    -o /home/nfs/ecl-gateway/ecl_can_codec_test tools/ecl_can_codec_test.c

insmod /mnt/nfs/ecl-gateway/ecl_can.ko
/mnt/nfs/ecl-gateway/ecl_can_codec_test
```

## host→node 发送测试（ecl_can_tx_test.c）

`tools/ecl_can_tx_test.c` 用于步骤 5.2：向 `/dev/ecl_can` 写入长度为 `<length>` 的固定模式 payload，并打印 `write` 耗时、`tx_frames`、`tx_messages`、重试和超时统计。

在 VM 上编译：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
BUILDROOT=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
"$BUILDROOT/aarch64-buildroot-linux-gnu-gcc" -Wall -I kernel/ecl_can \
    -o /home/nfs/ecl-gateway/ecl_can_tx_test tools/ecl_can_tx_test.c
```

使用前先在 Windows 上启动 PC 节点模拟器（需要 pyserial）：

```powershell
python -m tools.can_node_sim --transport lc-serial --port COM16 ^
    --node 0 --session 0 --window 4 --duration-s 60 --log-frames
```

然后在板端发送：

```bash
/mnt/nfs/ecl-gateway/ecl_can_tx_test 0 0 10
```

`ecl_can_tx_test` 会发送 FIRST，等待 CTS，按窗口发送 CONT，等待 ACK；成功后打印 `PASS: write returned ...` 和对应 `tx_messages/tx_frames`。可用 `--drop-cts-once`、`--drop-ack-once`、`--drop-cont-once` 验证超时重试。

## node→host 接收测试（ecl_can_rx_test.c）

`tools/ecl_can_rx_test.c` 用于步骤 5.3：等待一条 node→host 完整消息并调用 `read()`。

在 VM 上编译：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
BUILDROOT=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin
"$BUILDROOT/aarch64-buildroot-linux-gnu-gcc" -Wall -I kernel/ecl_can \
    -o /home/nfs/ecl-gateway/ecl_can_rx_test tools/ecl_can_rx_test.c
```

PC 节点模拟器主动发送一条指定长度的消息：

```powershell
python -m tools.can_node_sim --transport lc-serial --port COM16 ^
    --node 0 --session 0 --window 4 --duration-s 30 ^
    --send-length 100 --send-delay-ms 2000 --log-frames
```

板端在消息发出前启动读取：

```bash
/mnt/nfs/ecl-gateway/ecl_can_rx_test 0 0 100 10000
```

工具用法：

```text
ecl_can_rx_test [node] [session] [expected_len] [wait_ms] [mode] [window]
```

`mode` 支持：

- `full`：默认，poll 后完整读取；
- `block`：不 poll，直接阻塞在 `read()`；
- `short`：先用 `expected_len - 1` 字节读取，验证 `-EMSGSIZE` 后消息仍保留；
- `nonblock`：先验证 O_NONBLOCK 空读返回 `-EAGAIN`，再等待并完整读取。

可选的 `window` 参数用于先通过 ioctl 把当前 channel 窗口设为 1..8，例如最后一个参数传 `1` 可验证 window=1 的 CTS/ACK 流程。

PC 模拟器发送的 `--send-length` 会生成固定模式 payload，并打印 CRC32；板端读取工具也会打印 CRC32，可据此核对内容。

## EC-ECL USB 服务联调工具

`ecl_usb_client.py` 是最小 Python 客户端：

```powershell
python -m tools.ecl_usb_client --socket /run/ecl-gateway/usb.sock --max-lines 6 --timeout 5
```

板端 rootfs 没有 Python 时，可使用已交叉编译的 C 客户端：

```bash
/mnt/nfs/ecl-gateway/ecl-usb-client /run/ecl-gateway/usb.sock 10 5000
```

`ecl_usb_sim.py` 用于在 Ubuntu 上创建 PTY 和 `/tmp/ecl-usb-sim/ttyACM0` 符号链接，并按固定间隔发送构造的 EC-ECL 帧：

```bash
python3 tools/ecl_usb_sim.py --link /tmp/ecl-usb-sim/ttyACM0 --interval-ms 100 --duration-s 30
```

随后把服务指向 `--device '/tmp/ecl-usb-sim/ttyACM*'` 即可在不连接真实仪器时联调。
