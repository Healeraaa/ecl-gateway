# ECL-CAN v0.1 传输协议规范（冻结版）

| 项目 | 内容 |
|---|---|
| 协议名称 | ECL-CAN |
| 协议版本 | **v0.1（冻结）** |
| 冻结日期 | 2026-12-17 |
| 状态 | 已冻结；修改协议字段/行为必须升级版本 |
| 目标平台 | RK3568，Linux 4.19.232，经典 CAN（TJA1040T） |
| 适用范围 | ECL-Gateway host ↔ CAN 节点/PC 节点模拟器 |
| 关联文档 | [`ECL-Gateway-任务书.md`](ECL-Gateway-任务书.md)、[`ECL-Gateway-开发指南.md`](ECL-Gateway-开发指南.md)、[`ECL-Gateway-从零到完成实施步骤.md`](ECL-Gateway-从零到完成实施步骤.md) |
| 实现 | 内核模块 `kernel/ecl_can`；PC 节点模拟器 `tools/can_node_sim.py` |

> 本文件是 ECL-CAN 协议的唯一规范性基线。驱动实现、PC 模拟器、测试用例和文档如果有冲突，以本文件为准。  
> v0.1 已冻结：节点/会话/方向位、帧格式、控制帧字段、单帧 ACK 规则、NACK 语义、窗口默认值、超时默认值、错误码和长度上限均不得静默修改。

---

## 1. 目的与范围

ECL-CAN 定义了一种在**经典 CAN 2.0 11 位标准帧**上传输任意消息的轻量传输层，用于：

- RK3568 Linux 主机与最多 16 个 CAN 节点通信；
- 每个节点支持最多 8 个逻辑会话；
- 通过节点号、会话号和方向位区分通信对象；
- 支持长度高达 16384 字节的消息分片/重组；
- 支持窗口流控、累计 ACK、超时与重发；
- 在上层承载 EC-ECL 的完整二进制帧（当前最大 8211 字节）。

本协议**不定义**：
- 上层业务语义（EC-ECL 帧的解析、单位换算、业务命令）；
- 节点固件升级；
- 安全认证/加密；
- CAN FD、CANopen、ISO-TP 兼容模式；
- 广播、多主机仲裁或动态节点地址分配。

---

## 2. 规范性用语

- **必须（MUST）**：不满足则不符合本协议；
- **禁止（MUST NOT）**：任何情况下不得执行；
- **应当（SHOULD）**：除非有充分理由，否则应当遵守；
- **可以（MAY）**：可选行为。

---

## 3. 术语

| 术语 | 定义 |
|---|---|
| host | RK3568 主机/网关，发送数据时使用 `dir=0` |
| node | 现场 CAN 节点或 PC 节点模拟器，发送数据时使用 `dir=1` |
| channel | 一对 `(node, session)`；每个方向有独立状态 |
| session | 节点内的逻辑会话号 0～7 |
| direction | 0 = host→node，1 = node→host |
| message | 上层交给传输层的一条完整消息（如完整 EC-ECL 帧） |
| frame | CAN 总线上的一个 8 字节数据帧 |
| FIRST | 消息的第一帧，携带总长度和前 4 字节 payload |
| CONT | 消息的后续帧，每帧携带 6 字节 payload |
| CTS | Clear To Send，允许发送 |
| ACK | 累计确认 |
| NACK | 否定确认 |
| ABORT | 中止当前消息 |
| window | 一次允许发送的 CONT 帧数量 |

---

## 4. 与 EC-ECL 上层协议的关系

- ECL-CAN 将**完整 EC-ECL 帧**视为不透明 payload；
- ECL-CAN 不解析 EC-ECL 的同步头、长度、设备 ID、采样率、时间戳、样本数、CRC 或帧尾；
- ECL-CAN 不在传输层额外增加 CRC；EC-ECL 帧自带 CRC16-CCITT-FALSE，CAN 控制器负责 CAN 帧级 CRC/错误检测；
- 当前 EC-ECL 帧最大 8211 字节（`19 + 2048 × 4`），ECL-CAN 的消息上限为 16384 字节，可以覆盖；
- 传输过程中消息的字节顺序、内容必须原样保留；
- STM32 固件、EC-ECL USB 描述符和原 USB 协议均不因本协议修改。

---

## 5. 物理层和 CAN ID

### 5.1 物理层参数

| 项目 | 规定 |
|---|---|
| CAN 类型 | 经典 CAN 2.0，11 位标准帧（11-bit ID） |
| 数据帧长度 | 每个 CAN 帧固定 8 字节（DLC=8） |
| 参考波特率 | 500 kbit/s |
| 远程帧 | 不支持；禁止发送 RTR |
| CAN FD | 不支持 |
| ID 范围 | 0x600～0x6FF |
| 扩展帧 | 不支持；禁止发送 29 位 ID |

> 波特率是部署参数：如果总线两端都修改，仍可使用其他经典 CAN 波特率，但必须在同一 channel 上保持一致；v0.1 的默认测试配置为 500 kbit/s。

### 5.2 CAN ID 计算

```text
can_id = 0x600 + (node << 4) + (session << 1) + dir
```

其中：

- node：0～15（4 位）；
- session：0～7（3 位）；
- dir：0 或 1；
- 结果范围：0x600～0x6FF，共 16 × 8 × 2 = 256 个标准 ID。

| node | session | direction | CAN ID |
|---:|---:|---|---|
| 0 | 0 | host→node | `0x600` |
| 0 | 0 | node→host | `0x601` |
| 1 | 0 | host→node | `0x610` |
| 1 | 0 | node→host | `0x611` |
| 15 | 7 | host→node | `0x6FE` |
| 15 | 7 | node→host | `0x6FF` |

约定：

- host 作为发送方时，数据帧和发送给 node 的控制帧都使用 `dir=0`；
- node 作为发送方时，数据帧和发送给 host 的控制帧都使用 `dir=1`；
- 同一 channel 的 host 数据帧与 node 控制帧使用不同 ID（例如 `0x610` 和 `0x611`）；
- 数据帧和控制帧通过字节 0 的 flags 区分，不额外分配 ID；
- 本协议使用专用 CAN 总线或保证 0x600～0x6FF 不被其他设备占用。

---

## 6. 角色、通道与并发模型

### 6.1 角色

- **host**：RK3568 主机；本项目的 `ecl_can` 内核模块实现 host 端；
- **node**：CAN 节点设备或 PC 模拟器；PC 模拟器必须实现 node 端；
- host 与 node 的方向位相反，任何一端都不得使用对端方向位发送数据/控制帧。

### 6.2 channel

- 一个 channel 由 `(node, session)` 唯一确定；
- host 的 `ecl_can` 实现至少支持 8 个并发 channel；
- 协议地址空间支持 16 × 8 = 128 个 channel；
- 实际节点可以只实现一个 session，但帧格式和 ID 计算必须兼容。

### 6.3 并发

- 每个 channel 的每个方向最多有一个未完成消息；
- host→node 与 node→host 的方向状态相互独立；本协议允许两个方向同时存在未完成消息；
- v0.1 的验收用例以**半双工请求/响应**为主：上位层可以先完成一个方向，再发起另一个方向；
- 应用层可以串行化请求/响应；实现不得因为对端没有同时发送而额外假设“绝不会双向并发”；
- 每个方向状态必须能区分“数据帧”和“来自对端的控制帧”。

### 6.4 广播

- v0.1 **不支持广播**；
- 每个消息只针对一个 `(node, session)`；
- 不得使用保留节点号或特殊 ID 实现广播。

---

## 7. 数据帧格式

### 7.1 格式

所有数据帧固定 8 字节。

| 字节 | FIRST 帧 | CONT 帧 |
|---|---|---|
| 0 | `0x10` | `0x20` |
| 1 | `0x00` | seq（1..255，按 256 回绕） |
| 2 | total_len 高字节 | payload[offset+0] |
| 3 | total_len 低字节 | payload[offset+1] |
| 4 | payload[0] | payload[offset+2] |
| 5 | payload[1] | payload[offset+3] |
| 6 | payload[2] | payload[offset+4] |
| 7 | payload[3] | payload[offset+5] |

### 7.2 规则

1. `total_len` 为网络字节序（大端）16 位，是**完整消息的 payload 长度**，范围 `1..16384`；
2. `total_len=0` 非法；
3. FIRST 帧携带 payload 的前 4 字节；
4. 如果 `total_len <= 4`，整条消息只有 FIRST，没有 CONT；
5. 如果 `total_len > 4`，后续每个 CONT 帧携带最多 6 字节；
6. 最后一帧中超出 `total_len` 的字节必须填 0，接收方必须忽略这些 padding；
7. FIRST 的 seq 固定为 0；CONT 的 seq 从 1 开始，每帧加 1，按 256 回绕；
8. 消息的总帧数：

```text
total_frames = 1                                (total_len <= 4)
total_frames = 1 + ceil((total_len - 4) / 6)    (total_len > 4)
```

9. 发送方重传时保持原 seq 不变；
10. 接收方必须依据 `total_len` 判断消息结束，不能依赖“最后一帧”的特殊标志；
11. 未知的 flags 值、非 8 字节 DLC、非 11 位 ID、RTR 或扩展帧必须被忽略并记录统计；不得当作数据继续解析。

### 7.3 长度和帧数表

| total_len | CONT 数 | 总帧数 |
|---:|---:|---:|
| 1 | 0 | 1 |
| 4 | 0 | 1 |
| 5 | 1 | 2 |
| 6 | 1 | 2 |
| 7 | 1 | 2 |
| 100 | 16 | 17 |
| 300 | 50 | 51 |
| 8211 | 1368 | 1369 |
| 16384 | 2730 | 2731 |

> 超过 256 条数据帧时 seq 会回绕；接收方必须结合 `total_len` 和累计接收字节数处理。

---

## 8. 控制帧格式

### 8.1 格式

控制帧使用与同一 channel 相同的 CAN ID（由发送方方向位决定），固定 8 字节，字节 0 为控制类型：

| 类型 | 含义 | byte1 | byte2 | byte3 |
|---|---|---|---|---|
| `0x81` | CTS | next_seq（通常为 1） | window | status |
| `0x82` | ACK | next_seq_expected | window | status |
| `0x83` | NACK | next_seq_expected（期望的下一个 seq） | window | error |
| `0x84` | ABORT | 0 | 0 | reason |

规则：

- byte 4～7 必须为 0，接收方忽略；
- CTS/ACK 的 `status` 在 v0.1 中必须为 0；错误通过 NACK/ABORT 表达；
- NACK/ABORT 的 byte3 使用错误码表中的错误码；
- `window` 取值 1～8，默认 4；CTS 和 ACK 必须使用同一个 window，接收方不得在一条消息中途改变 window；
- NACK 的 byte1 是**接收方期望的下一个 seq**，不是导致错误的原始 seq；发送方从该 seq 重传；
- 单帧消息（`total_frames=1`）不使用 CTS，接收方直接回 ACK，`next_seq_expected=1`；ACK 的 window 仍填当前 receiver window（不参与后续 CONT，发送方忽略）；
- 控制帧只允许出现在某个 channel 的方向 ID 上；不能使用广播或其他 channel 的 ID。

### 8.2 错误码

| error | 含义 | 建议行为 |
|---:|---|---|
| 0 | OK | 正常 |
| 1 | timeout / assembly timeout | 发送方/接收方按超时规则处理 |
| 2 | sequence error | 发送方从 `next_seq_expected` 重传 |
| 3 | length error | 中止当前消息 |
| 4 | busy / no buffer | 发送方按重试规则重试；持续 busy 则失败 |
| 5 | aborted by peer | 立即中止当前消息 |
| 6 | channel not ready / interface down | 当前消息失败；接口恢复后允许新消息 |

---

## 9. 消息传输流程

### 9.1 单帧消息（`total_len <= 4`）

```text
Sender                         Receiver
  | ---- FIRST (seq=0) --------> |
  |                              | 校验长度/通道
  | <---- ACK (next_seq=1) ----- |
  | 完成                         | 交付完整消息
```

- 发送方发送 FIRST 后等待 ACK；
- 接收方校验 `total_len` 后直接发送 ACK，`next_seq_expected=1`；
- 不需要 CTS，也不需要 CONT；
- 如果 ACK 丢失，发送方重传 FIRST；接收方应当识别为重复消息并重新 ACK，不应重复交付（见 9.5）。

### 9.2 多帧消息（`total_len > 4`）

```text
Sender                         Receiver
  | ---- FIRST (seq=0) --------> |
  |                              | 校验长度/分配重组缓冲
  | <---- CTS (next_seq=1) ----- |
  | ---- CONT(seq=1..W) -------> |
  |                              | 收满 W 帧或消息结束
  | <---- ACK (next_seq=W+1) --- |
  | ---- CONT(seq=W+1..2W) ----> |
  |                              |
  | ... 重复 ...                  |
  | ---- CONT(seq=last) -------> |
  | <---- ACK (final) ---------- |
  | 完成                         | 交付完整消息
```

规则：

1. 发送方发送 FIRST 后必须等待 CTS；
2. 接收方校验 `total_len`、channel 状态和资源；成功后发送 CTS；
3. CTS 的 `window=W`（1～8），表示在收到下一次 ACK 之前，发送方最多发送 W 个 CONT；
4. 发送方发送不超过 W 个 CONT 帧；如果剩余 CONT 少于 W，则发送全部剩余帧；
5. 接收方在收到 W 个 CONT 帧后，或在收到最后一条 CONT 后，发送 ACK；
6. ACK 的 `next_seq_expected` 是期望的下一条 CONT 的 seq（按 256 回绕）；
7. 发送方收到 ACK 后，从 `next_seq_expected` 继续；直到收齐所有帧；
8. 接收方在收齐后交付完整消息，并发送最终 ACK；发送方在收到最终 ACK 后完成；
9. 只有收到最终 ACK 才能认为消息成功；
10. 发送方不得在未收到 ACK 的情况下发送超过 W 个 CONT。

### 9.3 发送方状态

```text
IDLE
  → 应用提交消息
  → 发送 FIRST
  → 若 total_frames==1：等待 ACK
     否则：等待 CTS
  → 发送窗口内的 CONT
  → 等待 ACK
  → 还有未确认帧？
      是 → 发送下一个窗口 → 等待 ACK → ...
      否 → 收到最终 ACK → DONE
超时 / NACK / ABORT：
  → 按规则重传或中止
```

### 9.4 接收方状态

```text
IDLE
  → 收到 FIRST
  → 校验 total_len/channel/资源
  → 单帧：发 ACK，交付消息
  → 多帧：分配重组缓冲，发 CTS
  → 收 CONT，检查 seq
  → 每 W 帧或消息结束发 ACK
  → 收齐后交付消息
超时 / seq 错误 / 资源不足：
  → 丢弃/NACK/ABORT，记录统计
```

### 9.5 超时、重试和重复处理

默认参数：

| 参数 | 默认值 | 说明 |
|---|---:|---|
| window | 4 | 可配置为 1～8；CTS/ACK 中携带 |
| CTS timeout | 100 ms | 多帧发送 FIRST 后等待 CTS |
| ACK timeout | 100 ms | 发送窗口或单帧后等待 ACK |
| max retries | 3 | **最多 3 次重传**，即首次发送后最多再试 3 次，共最多 4 次尝试 |
| assembly timeout | 500 ms | 接收方等待下一条 CONT 的时限 |
| max payload | 16384 | 协议消息上限 |

规则：

- CTS 超时：发送方重发 FIRST，重新等待 CTS；
- ACK 超时：发送方从最近一次 ACK 的 `next_seq_expected` 开始重传；
- 单帧 ACK 超时：重发 FIRST；
- 重试计数达到上限后，发送方中止并报告错误；可以发送 ABORT，error=1；
- 接收方 assembly timeout：丢弃未完成消息；可以发送 ABORT，error=1；
- 收到 NACK error=2（sequence）：发送方从 NACK 的 `next_seq_expected` 重传，消耗重试次数；
- 收到 NACK error=4（busy）：发送方按重试规则重试；持续 busy 最终失败；
- 收到 NACK error=3/5/6 或 ABORT：立即中止当前消息；
- 接收方收到 seq 小于期望值的重复帧：忽略重复帧，并重新发送当前 ACK；
- 接收方收到 seq 大于期望值：发送 NACK（error=2，byte1=期望的 next_seq），丢弃或保留当前重组状态；
- 最终 ACK 丢失时，发送方会重传最后的窗口；接收方应当保留最近完成消息状态一小段时间，对重复帧重新 ACK 而**不重复交付**；或者由上层按 EC-ECL 的 device_id/timestamp 去重；
- CTS 丢失时，发送方会重发 FIRST；接收方若正在重组同一消息（收到的 FIRST 的 total_len 与当前重组相同），应当视为 FIRST 重传并重新发送 CTS，不丢弃已接收数据；如果 total_len 不同，才是忙冲突，发送 NACK error=4；
- 单帧 ACK 丢失时，接收方可以缓存最近完成的单帧消息；缓存期内收到相同 FIRST 时重新发送 ACK 且不重复交付；缓存时长和上层业务去重由实现与应用约定；
- 发送方不得在 CAN 接口 down/bus-off 时继续发送；未完成消息失败，接口恢复后通过新消息重试，不要求继续旧消息；
- 控制帧超时/重试参数必须由同一 channel 两端配置为一致；默认值是本协议的一部分。

### 9.6 完成条件

- 发送方在收到最终 ACK，且 `next_seq_expected == total_frames & 0xFF`（对于单帧为 1）时成功；
- 接收方在收齐 `total_len` 字节后交付消息，并发送最终 ACK；
- 发送失败/接收失败必须递增统计，且不得把未完成消息交付给上层；
- 传输层不保证跨消息去重，上层可以按 EC-ECL 帧的 device_id/timestamp 做业务去重。

---

## 10. 错误和边界行为

| 场景 | 规定 |
|---|---|
| DLC 不是 8 | 忽略，记录 length/format 错误 |
| CAN ID 不在 0x600～0x6FF | 忽略 |
| 扩展帧/RTR/CAN FD | 不支持，忽略 |
| `total_len=0` | 非法；接收方拒绝，可发送 ABORT error=3 |
| `total_len>16384` | 非法；拒绝，可发送 ABORT error=3 |
| 未知 flags | 忽略，记录统计；发送方会超时 |
| FIRST 到达时 channel 正在重组另一条消息 | 若 total_len 与当前重组相同，视为 CTS 丢失后的 FIRST 重传，重发 CTS；若不同，发送 NACK error=4（busy，可重试），不要覆盖当前重组 |
| 无接收缓冲/内存不足 | 发送 NACK error=4（busy，可重试）；持续 busy 则发送方重试耗尽失败 |
| 收到不属于当前消息的 CONT | 忽略；若需要，NACK error=2 |
| 数据帧长度与 total_len 不一致 | 记录错误；拒绝 |
| 控制帧 window 超出 1～8 | 忽略并记录协议错误；当前消息可能超时 |
| CTS/ACK status 非 0（v0.1） | 视为协议错误；忽略并记录，当前消息可中止 |
| 发送方在等待 CTS/ACK 时收到不匹配的 seq | 按协议错误处理；可重试，超过上限失败 |
| CAN 接口 down/bus-off | 未完成消息失败；接口恢复后允许新消息 |
| 模块卸载/进程退出 | 必须中止未完成消息，释放资源；不得残留 timer/work |
| 保留字节非 0 | 接收方忽略；发送方必须填 0 |

> 本协议没有传输层 CRC。若未来需要传输层 CRC、消息 ID 或新控制类型，必须升级协议版本，不得在 v0.1 中悄悄增加。

> 资源不足/忙优先用 `NACK error=4` 让发送方重试；`ABORT` 用于不可恢复的错误或明确终止。接收方不得为了接受新消息而丢弃正在正确接收的旧消息。

---

## 11. 实现和接口映射

### 11.1 内核侧

- 设备：`/dev/ecl_can`（misc/字符设备）；
- host 端实现 host 角色：`write` 发 host→node，`read` 收 node→host；
- 内核模块负责数据帧分段/重组、CTS/ACK/NACK/ABORT、超时、窗口和统计；
- 上层不需要拼装 CAN 帧；
- 通道通过 `(node, session)` 绑定；接口与 ioctl 以开发指南第 5 节为准；
- 默认参数见本规范第 9.5 节；模块可以在参数/ioctl 中暴露配置，但同一 channel 两端必须一致。

### 11.2 PC 节点模拟器

- 实现 node 角色：`dir=1` 发送，`dir=0` 接收；
- 必须支持：
  - FIRST/CONT 分段与重组；
  - CTS/ACK/NACK/ABORT；
  - window、超时、重试、seq 回绕；
  - 单帧 ACK 与多帧 CTS/ACK；
  - 多 channel；
  - 错误注入（丢帧、丢 ACK、坏 seq、坏长度、busy、abort）；
- 模拟器不修改 STM32 固件，也不需要真实 EC-ECL 节点；它只实现 ECL-CAN 协议。

### 11.3 与 EC-ECL 的实际连接

- 现有 EC-ECL 仪器通过 USB CDC 连接 RK3568，保持原协议；
- `ecl-usb-service` 读取/解析 EC-ECL 帧；
- 网关把完整 EC-ECL 帧作为 ECL-CAN payload 发送，或在 CAN 侧接收同样格式的 payload；
- 本协议不要求 STM32 支持 CAN，也不修改 USB 协议。

---

## 12. 版本管理与变更控制

- 当前版本为 **ECL-CAN v0.1**，2026-12-17 冻结；
- 以下内容修改必须升级协议版本：
  - CAN ID 基址/位分配；
  - node/session/direction 字段；
  - 数据帧 flags、字段位置、字节序；
  - 控制帧类型、字段含义、NACK/ACK 语义；
  - 单帧/多帧传输规则；
  - 默认 window、超时、重试次数、最大长度；
  - 错误码；
  - 载荷封装方式；
- 版本变更时必须同时更新：
  - 本协议文档；
  - `ecl_can` 内核模块；
  - PC 节点模拟器；
  - 测试用例和测试报告；
  - 开发指南/任务书中的相关描述；
- v0.1 不承诺与未来版本自动互通；需要互通时由双方协商使用兼容模式。

---

## 13. 一致性测试要求

实现必须至少通过以下场景：

| 编号 | 场景 | 期望 |
|---|---|---|
| P-01 | 单帧 1/4 字节 | FIRST 无 CONT，ACK next=1 |
| P-02 | 多帧 5/6/7 字节 | FIRST+CONT，padding 忽略 |
| P-03 | 100/300 字节 | 多窗口/多帧正确重组 |
| P-04 | 8211 字节 | 与 EC-ECL 最大帧一致，字节完全一致 |
| P-05 | 16384 字节 | 协议上限可传输 |
| P-06 | window=1 与 window=4 | 流控符合 CTS/ACK |
| P-07 | seq 回绕（>256 帧） | 正确重组/结束 |
| P-08 | CTS 丢失/ACK 丢失 | 重传后成功或正确失败 |
| P-09 | NACK/ABORT | 终止或按错误码处理 |
| P-10 | 单帧 ACK 丢失 | 重发 FIRST，接收方重新 ACK 且不重复交付 |
| P-11 | 多 channel 并发 | 不串包 |
| P-12 | CAN down/up、bus-off | 错误上报、恢复后可新发 |
| P-13 | DLC 错误、未知 flags、非法长度 | 忽略/拒绝，不崩溃 |
| P-14 | 模块反复加载/卸载 | 无泄漏/无残留 timer/work |
| P-15 | 24 h 连续收发 | 无崩溃、无内存泄漏 |

完整的板端内核模块/网关/Modbus 验收项见任务书第 10～11 节和开发指南第 11 节；本表仅规定协议层一致性。

---

## 14. 已知限制

- 仅支持经典 CAN，不支持 CAN FD；
- 不支持广播/组播；
- 不支持安全认证、加密或防重放；
- 不提供传输层 CRC（EC-ECL 帧和 CAN 控制器负责完整性；应用层需检查 EC-ECL CRC）；
- 只有 8 位 seq（按 256 回绕）；
- 未提供消息 ID；跨消息去重由上层负责；
- 未实现 ISO-TP/CANopen 兼容；
- 不保证发送方在 CAN 接口 down/bus-off 后自动续传旧消息；
- 最终 ACK 丢失时，靠接收方重复 ACK 缓存或上层去重处理重复交付风险；
- 没有消息 ID；为了处理单帧 ACK 丢失而缓存最近单帧时，缓存期内相同内容的新单帧可能被误判为重复，应用层需要按时间戳/业务去重或使用较短的缓存时间；
- v0.1 的实现至少支持部分 channel，协议地址空间为 16×8；具体并发实现见主机侧代码和开发指南。

---

## 15. 版本历史

| 版本 | 日期 | 说明 |
|---|---|---|
| v0.1 | 2026-12-17 | 初始冻结版本：11 位标准帧、0x600 基址、16 节点×8 会话×双向、16 KiB 上限、窗口流控、单帧 ACK、NACK next_seq 语义、默认 window=4/100 ms/重试 3；补充 CTS 丢失时重复 FIRST 的处理和单帧 ACK 缓存实现说明。 |

---

## 附录 A：默认值速查

```text
CAN type             Classic CAN 2.0A, 11-bit standard ID
Base ID              0x600
Node count           16 (0..15)
Session per node     8 (0..7)
Direction            0=host->node, 1=node->host
CAN DLC              8
Max payload          16384 bytes
Window               4 (1..8)
CTS timeout          100 ms
ACK timeout          100 ms
Max retries          3 retransmissions (up to 4 attempts)
Assembly timeout     500 ms
```

## 附录 B：快速示例

### B.1 单帧 4 字节（node=1, session=0, host→node）

```text
Host FIRST  (CAN ID 0x610): 10 00 00 04 11 22 33 44
Node ACK    (CAN ID 0x611): 82 01 04 00 00 00 00 00
```

### B.2 10 字节（node=1, session=0, host→node）

```text
Host FIRST  (CAN ID 0x610): 10 00 00 0A 01 02 03 04
Node CTS    (CAN ID 0x611): 81 01 04 00 00 00 00 00
Host CONT   (CAN ID 0x610): 20 01 05 06 07 08 09 0A
Node ACK    (CAN ID 0x611): 82 02 04 00 00 00 00 00
```

### B.3 node→host 控制方向

对于 node→host 消息，node 数据帧使用 node ID（例如 `0x611`），host 的 CTS/ACK/NACK/ABORT 使用 host ID（例如 `0x610`）；载荷与分片规则不变。

## 附录 C：EC-ECL 载荷说明（非传输层规范）

EC-ECL 当前帧格式（由原 `protocol_parser.cpp` 定义）供承载时参考：

- 同步头 `0x55 0xAA`；
- 长度小端 16 位；
- 设备 ID 1 字节（`0x01` IV，`0x02` ECL，其他为未知设备）；
- 采样频率小端 32 位；
- 时间戳小端 32 位（ms）；
- 样本数小端 16 位；
- 样本为小端 float32；
- CRC16-CCITT-FALSE，小端存放；
- 帧尾 `0x0D 0x0A`；
- 最大帧长 `19 + 2048×4 = 8211` 字节。

ECL-CAN 只把这些字节作为 payload 传输；EC-ECL CRC 由 `ecl-usb-service`/网关解析器验证。
