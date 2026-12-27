# EC-ECL 原协议解析器（来源说明）

本目录复用原 EC-ECL Qt 工程中的帧解析器和 CRC16 实现，供新网关的 USB 服务使用。

## 来源

- 原工程目录：`02.原本工程资料/EC_ECL_RK3568_Full_QT/`
- 来源子目录：`protocol/`
- 复制日期：2026-12-27
- 源码文件按原样复制，未修改原工程，也未改动复制内容。

| 新路径 | 原工程路径 | SHA-256 |
|---|---|---|
| `protocol_parser.hpp` | `protocol/protocol_parser.hpp` | `dd57391064a55e2cce7322f4adbd5613901595130689e605348b01fdf6043ae7` |
| `protocol_parser.cpp` | `protocol/protocol_parser.cpp` | `4c7a723fcdd135661e5dcf84cba68a6948e51aa1eba9de8f403e5fbdc44bb404` |
| `crc16.hpp` | `protocol/crc16.hpp` | `65425f55217effb18b2933a7c9e8ab723873d8d93f1c9a4ca1ae703e2b1265a5` |
| `crc16.cpp` | `protocol/crc16.cpp` | `3fd7782300366d773b0403aefb7c984798469b4fa1762cfe4959e38cafe65e26` |

上游工程未提供独立的 `LICENSE` 文件；本仓库仅为项目内部的协议兼容复用保留来源说明。

## 复用边界

- 帧头 `0x55 0xAA`，长度字段为小端 16 位，最小 19 字节，最大 8211 字节；
- `device_id`：`0x01` 为 IV，`0x02` 为 ECL；
- `sample_frequency_hz`、`timestamp_ms` 为小端 32 位；
- 样本数为小端 16 位，样本为小端 float32；
- CRC 为 CRC16-CCITT-FALSE，覆盖 CRC 之前的全部字节，小端存放；
- 帧尾 `0x0D 0x0A`；
- `ProtocolParser` 的 `ParserStats` 包括 `valid_frames`、`iv_frames`、`ecl_frames`、`crc_errors`、`length_errors`、`footer_errors`、`unknown_device_frames`、`discarded_bytes` 等统计。

后续如果修改了这里的代码，应同步更新来源哈希，并在提交说明中解释与上游的差异；没有明确需求时不要修改原工程。

## 构建和测试

测试程序位于 `tests/protocol_parser_test.cpp`，在 Ubuntu 上执行：

```bash
make -C protocol test
```

测试会构造 IV/ECL 帧，按分块字节流喂入解析器，并验证字段、CRC、长度、帧尾和设备统计。
