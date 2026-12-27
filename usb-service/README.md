# ecl-usb-service

独立的 EC-ECL USB CDC 数据服务。它独占串口设备，复用原工程 `ProtocolParser` 解析帧，并通过 Unix domain socket 以 JSON Lines 发布数据。

## 构建和运行

```bash
cd ~/Linux/EC_ECL/ecl-gateway
make -C usb-service

./build/ecl-usb-service \
  --device '/dev/ttyACM*' \
  --socket /run/ecl-gateway/usb.sock \
  --baud 115200 \
  --stats-interval-ms 1000
```

默认值：

- `--device /dev/ttyACM0`
- `--socket /run/ecl-gateway/usb.sock`
- `--baud 115200`
- `--reconnect-ms 1000`
- `--stats-interval-ms 1000`（`0` 关闭周期统计）

服务前台运行，日志写 stderr，收到 `SIGTERM`/`SIGINT` 后关闭 socket 并退出。socket 父目录会自动创建，权限为 `0660`。

串口使用非阻塞 raw 模式（`CLOCAL|CREAD`、无 `CRTSCTS`、`VMIN=0/VTIME=0`）。设备不存在时服务仍会启动并保持 socket 监听，按 `--reconnect-ms` 重试；设备拔线/重枚举后按同一配置路径重新打开。该版本不修改 STM32 固件或 USB 描述符。

`--device` 支持 shell 通配符（例如 `'/dev/ttyACM*'`），每次重试会选择字典序第一个匹配路径；如果 USB 重枚举后 ttyACM 编号发生变化，建议使用该形式。默认值仍为 `/dev/ttyACM0`。

## Unix socket 协议

每个客户端连接后，服务发送 `hello`，随后发送当前 `stats`；数据到达时广播 `ecl_frame`；默认每秒发送一次 `stats`，USB 插拔状态变化时也会立即发送 `stats`。所有消息是一行一个 UTF-8 JSON 对象，以 `\n` 结束。

`hello`：

```json
{"type":"hello","service":"ecl-usb-service","version":"0.3.0","protocol":1}
```

`ecl_frame`：

```json
{"type":"ecl_frame","device_id":2,"sample_frequency_hz":1000,"timestamp_ms":123456,"values":[0.001,0.002,0.003]}
```

- `values` 使用 float32 的 `max_digits10` 精度输出；
- 非有限 float（NaN/Inf）输出为 JSON `null`；
- 服务不把帧缓存后再补发给新客户端，网关重连后只接收后续帧。

`stats` 包含解析和连接状态：

```json
{"type":"stats","service":"ecl-usb-service","version":"0.3.0","device":"/dev/ttyACM0","socket":"/run/ecl-gateway/usb.sock","connected":true,"clients":1,"input_bytes":38,"valid_frames":1,"iv_frames":1,"ecl_frames":0,"unknown_device_frames":0,"discarded_bytes":0,"crc_errors":0,"length_errors":0,"footer_errors":0,"disconnects":0,"reconnects":0,"open_failures":0,"pid":1234}
```

- `valid_frames`、`crc_errors`、`length_errors`、`footer_errors` 等来自原 `ProtocolParser` 统计；
- 断线时累计统计会保留，未完成的重组字节计入 `discarded_bytes`；
- 慢客户端输出队列超过 4 MiB 或发送失败会被断开，不阻塞串口读取。

## 测试

测试用 `os.openpty()` 构造真实的 USB 串口替换路径（设备符号链接 + PTY），覆盖：

- 设备未连接时服务仍启动、socket 监听；配置 `/dev/ttyACM*` 形式，PTY 重枚举后能找到新路径；
- 有效 EC-ECL 帧 → `ecl_frame` 字段；
- 连续两帧一次写入；
- 无客户端时继续解析；
- CRC、帧尾、长度错误统计；
- 模拟 USB 拔线、重枚举、重新连接；
- 两个客户端同时接收广播；
- `SIGTERM` 后 socket 清理。

在 Ubuntu 上执行：

```bash
cd ~/Linux/EC_ECL/ecl-gateway
make -C usb-service
python3 -m unittest discover -s tests -p 'test_ecl_usb_service.py' -v
```

交叉编译示例：

```bash
make -C usb-service clean all \
  CXX=~/Linux/EC_ECL/rk356x_linux/buildroot/output/rockchip_rk3568/host/bin/aarch64-buildroot-linux-gnu-g++
cp build/ecl-usb-service /home/nfs/ecl-gateway/
```
