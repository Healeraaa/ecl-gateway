# rs485_test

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
