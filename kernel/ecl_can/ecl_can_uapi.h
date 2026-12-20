#ifndef _ECL_CAN_UAPI_H
#define _ECL_CAN_UAPI_H

/*
 * ecl_can_uapi.h
 *
 * 这个头文件定义 ECL-Gateway 的 /dev/ecl_can 设备与用户态程序之间的
 * 公共接口（UAPI，User-space ABI）。
 *
 * 它会被两个地方包含：
 *   1. 内核驱动 ecl_can.c；
 *   2. 用户态测试程序，例如 tools/ecl_can_test.c。
 *
 * 因此这里只能放：
 *   - 固定宽度的整数类型（__u8、__u64）；
 *   - 结构体定义；
 *   - ioctl 编号宏。
 * 不能放内核专用函数、内核链表或只能在驱动内部使用的变量。
 *
 * 重要原则：一旦用户态程序开始使用这些结构体和 ioctl 编号，字段顺序、
 * 字段宽度和命令编号就不能随意修改，否则已经编译的用户态程序会与新的
 * 内核驱动不兼容。
 */

#include <linux/types.h>    /* __u8、__u64 等固定宽度类型 */
#include <linux/ioctl.h>    /* _IO、_IOW、_IOR 宏 */

/*
 * ECL-CAN v0.1 的地址空间常量：
 * - node：0..15，共 16 个节点；
 * - session：0..7，共 8 个会话。
 */
#define ECL_CAN_MAX_NODES           16
#define ECL_CAN_MAX_SESSIONS        8

/*
 * 打开 /dev/ecl_can 后 channel 的默认参数。
 *
 * ECL-CAN v0.1 默认值：
 * - window = 4；
 * - CTS/ACK 等待超时 = 100 ms；
 * - max_retries = 3，表示首次发送后最多再重传 3 次。
 */
#define ECL_CAN_DEFAULT_WINDOW      4
#define ECL_CAN_DEFAULT_TIMEOUT_MS  100
#define ECL_CAN_DEFAULT_MAX_RETRIES 3

/*
 * 设置或读取当前 fd 绑定的节点/会话。
 *
 * 用户态和内核态各自使用这个结构体传递数据：
 * - SET_CHANNEL：用户态填写 node/session，内核复制并保存；
 * - GET_CHANNEL：内核填写 node/session，再复制回用户态。
 *
 * 默认打开设备时 node=0、session=0。一个打开的 fd 对应一个独立的
 * channel，互不影响。
 */
struct ecl_can_addr {
    __u8 node;          /* 节点号 0..ECL_CAN_MAX_NODES-1 */
    __u8 session;       /* 会话号 0..ECL_CAN_MAX_SESSIONS-1 */
    __u8 reserved[2];   /* 预留字段，当前必须填 0，以便以后扩展 ABI */
};

/*
 * 每个打开的 channel 对应的统计信息。
 *
 * 这些字段都是 64 位累加计数器。当前步骤 4.1 只提供结构和清零接口，
 * 真正的发送/接收计数会在后续 CAN 收发和多帧状态机接入后递增。
 *
 * 字段含义：
 * - tx_messages：host 请求发送并成功的完整消息数；
 * - rx_messages：从 node 收到并交付给用户态的完整消息数；
 * - tx_frames：实际发送的 CAN 数据帧总数（后续含重传）；
 * - rx_frames：实际接收的 CAN 数据帧总数；
 * - retries：因超时或 NACK 发生的重传次数；
 * - cts_timeouts：等待 CTS 超时的次数；
 * - ack_timeouts：等待 ACK 超时的次数；
 * - nacks：收到的 NACK 次数；
 * - seq_errors：序号错误次数；
 * - length_errors：长度不合法或长度校验失败次数；
 * - dropped：因队列满、非法帧等原因丢弃的帧/消息数；
 * - can_tx_errors：CAN 驱动返回发送错误的次数；
 * - bus_off_events：CAN bus-off 事件次数。
 */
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

/*
 * ioctl 命令编号。
 *
 * ECL_CAN_IOC_MAGIC 是这组命令的“类型”字符，内核用它与其它驱动的 ioctl
 * 命令区分开。命令编号分成三部分：
 *   - 魔力字（magic）：这里使用字符 'E'；
 *   - 命令序号：每组内从 0 开始编号；
 *   - 数据方向和大小：由 _IO/_IOW/_IOR 根据后面的类型自动生成。
 *
 * _IOW/_IOR 的方向是“站在用户态角度”描述的：
 *   - _IOW：用户态要把结构体/值写入内核，例如 SET_CHANNEL；
 *   - _IOR：内核要把数据读给用户态，例如 GET_STATS；
 *   - _IO：没有附加数据，例如 RESET_STATS。
 *
 * 注意 SET_TIMEOUT/SET_WINDOW/SET_RETRIES 使用 unsigned int，而不是
 * 自定义结构体：这样用户态传入一个 32 位整数，ioctl 的 arg 就指向它。
 */
#define ECL_CAN_IOC_MAGIC 'E'

/* 设置当前 fd 的 node/session，用户态传入 struct ecl_can_addr。 */
#define ECL_CAN_IOC_SET_CHANNEL _IOW(ECL_CAN_IOC_MAGIC, 0, struct ecl_can_addr)

/* 读取当前 fd 的 node/session，内核返回 struct ecl_can_addr。 */
#define ECL_CAN_IOC_GET_CHANNEL _IOR(ECL_CAN_IOC_MAGIC, 1, struct ecl_can_addr)

/* 读取当前 fd 的统计信息，内核返回 struct ecl_can_stats。 */
#define ECL_CAN_IOC_GET_STATS   _IOR(ECL_CAN_IOC_MAGIC, 2, struct ecl_can_stats)

/* 清零当前 fd 的统计信息，不需要额外数据。 */
#define ECL_CAN_IOC_RESET_STATS _IO(ECL_CAN_IOC_MAGIC, 3)

/* 设置超时时间（毫秒），用户态传入 unsigned int。 */
#define ECL_CAN_IOC_SET_TIMEOUT _IOW(ECL_CAN_IOC_MAGIC, 4, unsigned int)

/* 设置窗口大小（1..8），用户态传入 unsigned int。 */
#define ECL_CAN_IOC_SET_WINDOW  _IOW(ECL_CAN_IOC_MAGIC, 5, unsigned int)

/* 设置最大重试次数，用户态传入 unsigned int。 */
#define ECL_CAN_IOC_SET_RETRIES _IOW(ECL_CAN_IOC_MAGIC, 6, unsigned int)

#endif /* _ECL_CAN_UAPI_H */
