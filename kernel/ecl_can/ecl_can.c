#include <linux/init.h>  // 模块初始化/退出宏
#include <linux/module.h>  // 模块信息与 THIS_MODULE
#include <linux/kernel.h>  // 打印和内核基础功能
#include <linux/miscdevice.h>  // misc 字符设备
#include <linux/fs.h>  // 文件操作接口
#include <linux/fcntl.h>  // O_NONBLOCK 等标志
#include <linux/slab.h>  // 内存分配
#include <linux/string.h>  // 字符串函数
#include <linux/types.h>  // u8/u64 类型
#include <linux/uaccess.h>  // 用户态内存拷贝
#include <linux/poll.h>  // poll 接口
#include <linux/list.h>  // channel 链表
#include <linux/mutex.h>  // channel/设备互斥锁
#include <linux/spinlock.h>  // 队列自旋锁
#include <linux/workqueue.h>  // workqueue 工作队列
#include <linux/netdevice.h>  // net_device 和接口查找
#include <linux/notifier.h>  // 网络设备 notifier
#include <linux/if_arp.h>  // ARPHRD_CAN 类型
#include <linux/skbuff.h>  // sk_buff 接收缓冲
#include <linux/can.h>  // CAN 帧结构和标志
#include <linux/can/core.h>  // can_rx_register 接口
#include <linux/can/dev.h>  // alloc_can_skb 等 CAN 设备辅助接口
#include <linux/atomic.h>  // 原子丢帧计数
#include <linux/rcupdate.h>  // RCU 同步
#include <linux/jiffies.h>  // msecs_to_jiffies
#include <linux/wait.h>  // 等待队列
#include <net/net_namespace.h>  // init_net
#include <linux/moduleparam.h>  // 模块参数

#include "ecl_can_uapi.h"  // 内核/用户共享结构
#include "ecl_can_codec.h"  // 帧编解码接口

#define ECL_CAN_RX_QUEUE_SIZE 256  // 接收队列容量
#define ECL_CAN_FILTER_CAN_ID 0x600  // 过滤器 ID 0x600
#define ECL_CAN_FILTER_CAN_MASK 0x700  // 过滤器掩码 0x700
#define ECL_CAN_RX_MESSAGE_MAX 64  // 每个 channel 最多排队的完整消息数
#define ECL_CAN_RX_ASSEMBLY_TIMEOUT_MS 500  // 接收重组超时时间（毫秒）
#define ECL_CAN_RX_COMPLETED_CACHE_MS 1000  // 最近完成消息缓存时间（毫秒）

enum ecl_can_tx_state  // host→node 发送状态
{
    ECL_CAN_TX_IDLE = 0,  // 空闲
    ECL_CAN_TX_WAIT_CTS,  // 已发 FIRST，等待 CTS
    ECL_CAN_TX_WAIT_ACK,  // 已发窗口，等待 ACK
    ECL_CAN_TX_DONE,  // 全部 ACK，发送成功
    ECL_CAN_TX_FAILED,  // 发送失败
};

struct ecl_can_tx  // 当前活动发送消息
{
    u8 *payload;  // 待发送完整 payload
    u16 total_len;  // payload 总长度
    u16 total_frames;  // 总帧数（FIRST + CONT）
    u16 last_acked;  // 当前窗口起始帧序号
    u16 next_send;  // 下一个待发送帧序号
    u8 window;  // 当前接收窗口
    u8 retries_used;  // 已重试次数
    u8 state;  // 发送状态
    int error;  // 失败错误码
    bool active;  // 是否有活动发送消息
};

struct ecl_can_rx_assembly  // 当前 node→host 消息重组状态
{
    u8 *payload;  // 重组缓冲
    u16 total_len;  // payload 总长度
    u16 total_frames;  // 总帧数（FIRST + CONT）
    u16 next_expected;  // 下一个期望的 CONT 帧序号
    u16 received;  // 已收到的 payload 字节数
    u16 received_since_ack;  // 距离上次 ACK 已收到的帧数
    u8 window;  // 当前接收窗口
    unsigned long deadline;  // 重组超时时间（jiffies）
    bool active;  // 是否有活动重组
};

struct ecl_can_rx_message  // 已重组的完整消息
{
    struct list_head list;  // 挂入 channel 的接收队列
    u16 len;  // 消息长度
    u8 data[];  // 变长 payload
};

struct ecl_can_rx_completed  // 最近完成消息缓存
{
    bool valid;  // 缓存是否有效
    u16 total_len;  // 消息总长度
    u16 total_frames;  // 消息总帧数
    u8 window;  // 完成时使用的窗口
    u8 single_payload[4];  // 单帧消息 payload
    unsigned long expires;  // 缓存过期时间（jiffies）
};

struct ecl_can_channel
{
    u8 node;  // 节点号
    u8 session;  // 会话号
    bool bound;  // 是否已通过 SET_CHANNEL 显式绑定
    unsigned int window;  // 接收窗口
    unsigned int timeout_ms;  // 超时时间（毫秒）
    unsigned int max_retries;  // 最大重试次数
    u64 queue_dropped_base;  // 全局丢帧计数基线
    struct ecl_can_stats stats;  // 当前 channel 统计
    struct ecl_can_tx tx;  // 当前发送状态
    wait_queue_head_t tx_wq;  // 等待 CTS/ACK 的等待队列
    atomic_t tx_event;  // 发送事件计数（唤醒 write）
    struct ecl_can_rx_assembly rx;  // 当前接收重组状态
    struct list_head rx_messages;  // 已重组完成的消息队列
    wait_queue_head_t read_wq;  // read 等待队列
    atomic_t rx_queued;  // 已排队消息数量（用于唤醒 read）
    struct delayed_work rx_timeout_work;  // 接收重组超时工作项
    struct ecl_can_rx_completed completed;  // 最近完成消息缓存
    struct list_head list;  // 挂入全局链表
};

struct ecl_can_rx_queue
{
    struct can_frame frames[ECL_CAN_RX_QUEUE_SIZE];  // CAN 帧环形缓冲
    unsigned int head;  // 队头下标
    unsigned int tail;  // 队尾下标
    unsigned int count;  // 当前帧数量
    spinlock_t lock;  // 队列锁
};

static LIST_HEAD(ecl_can_channels);  // 所有打开的 channel
static DEFINE_MUTEX(ecl_can_channels_lock);  // 保护 channel 链表

static struct ecl_can_rx_queue ecl_can_rxq;  // 接收队列实例
static struct work_struct ecl_can_rx_work;  // 接收处理工作项
static struct workqueue_struct *ecl_can_rx_wq;  // 接收处理工作队列
static atomic64_t ecl_can_rx_dropped = ATOMIC64_INIT(0);  // 队列满丢弃总数

static struct net_device *ecl_can_netdev;  // 当前绑定的 CAN 接口
static bool ecl_can_rx_registered;  // 接收回调是否已注册
static DEFINE_MUTEX(ecl_can_netdev_lock);  // 保护接口绑定状态
static u64 ecl_can_bus_off_seen;  // 已统计的 CAN bus-off 次数（netdev_lock 保护）

static char *ifname = "can0";  // 默认接口名 can0
module_param(ifname, charp, 0444);  // 注册模块参数
MODULE_PARM_DESC(ifname, "CAN interface name");  // 参数说明

static unsigned int max_channels = 8;  // 最大并发 channel 数
module_param(max_channels, uint, 0444);  // 注册最大 channel 参数
MODULE_PARM_DESC(max_channels, "Maximum concurrent /dev/ecl_can channels");  // 参数说明

static unsigned int ecl_can_channel_count;  // 当前打开的 channel 数

static bool ecl_can_rxq_dequeue(struct can_frame *frame)  // 从环形队列取出一帧
{
    unsigned long flags;  // 中断状态
    bool found = false;  // 是否成功取出

    spin_lock_irqsave(&ecl_can_rxq.lock, flags);  // 锁住队列
    if (ecl_can_rxq.count)  // 有数据
    {
        *frame = ecl_can_rxq.frames[ecl_can_rxq.head];  // 取队头帧
        ecl_can_rxq.head = (ecl_can_rxq.head + 1) % ECL_CAN_RX_QUEUE_SIZE;  // 队头前移
        ecl_can_rxq.count--;  // 帧数减一
        found = true;  // 标记成功
    }
    spin_unlock_irqrestore(&ecl_can_rxq.lock, flags);  // 解锁

    return found;  // 返回是否取到
}

static bool ecl_can_address_bound(u8 node, u8 session,
                                  struct ecl_can_channel *self)  // 地址是否已被其他 channel 绑定
{
    struct ecl_can_channel *channel;  // 遍历变量

    list_for_each_entry(channel, &ecl_can_channels, list)  // 遍历所有 channel
    {
        if (channel != self && channel->bound &&  // 其他已绑定 channel
            channel->node == node && channel->session == session)  // 地址相同
            return true;  // 地址占用
    }

    return false;  // 地址未占用
}

static bool ecl_can_channel_matches(struct ecl_can_channel *channel,
                                    u8 node, u8 session)  // 判断 channel 是否接收该地址
{
    struct ecl_can_channel *other;  // 遍历变量

    if (channel->node != node || channel->session != session)  // 地址不同
        return false;  // 不匹配

    if (channel->bound)  // 显式绑定的 channel 直接匹配
        return true;  // 匹配

    if (node != 0 || session != 0)  // 未绑定 channel 只能使用默认 0/0
        return false;  // 不匹配

    list_for_each_entry(other, &ecl_can_channels, list)  // 查找已绑定 0/0 的 channel
    {
        if (other->bound && other->node == 0 && other->session == 0)  // 有显式 0/0
            return false;  // 让显式绑定优先
    }

    list_for_each_entry(other, &ecl_can_channels, list)  // 只允许最早的未绑定默认 channel
    {
        if (other == channel)  // 到达自己
            break;  // 自己是第一个
        if (!other->bound && other->node == 0 && other->session == 0)  // 前面已有未绑定默认 channel
            return false;  // 本 channel 不参与匹配
    }

    return true;  // 默认 channel 匹配
}

static void ecl_can_add_bus_off_events(u64 count)  // 把 bus-off 事件计入所有 channel
{
    struct ecl_can_channel *channel;  // 遍历变量

    if (!count)  // 没有新增事件
        return;  // 直接返回

    mutex_lock(&ecl_can_channels_lock);  // 锁住 channel 链表
    list_for_each_entry(channel, &ecl_can_channels, list)  // 遍历所有 channel
        channel->stats.bus_off_events += count;  // 累加事件次数
    mutex_unlock(&ecl_can_channels_lock);  // 解锁
}

static u16 ecl_can_frame_count(u16 total_len)  // 计算总帧数
{
    if (total_len <= 4)  // 单帧消息
        return 1;  // 只有 FIRST

    return 1 + (total_len - 4 + 5) / 6;  // FIRST + 所有 CONT
}

static void ecl_can_tx_fail(struct ecl_can_channel *channel, int error)  // 标记发送失败
{
    channel->tx.state = ECL_CAN_TX_FAILED;  // 状态设为失败
    channel->tx.error = error;  // 保存错误码
}

static int ecl_can_tx_status_error(u8 status)  // 把 NACK 错误码转成 errno
{
    switch (status)  // 按协议错误码映射
    {
    case ECL_CAN_ERR_TIMEOUT:  // 对端超时
        return -ETIMEDOUT;  // 返回超时
    case ECL_CAN_ERR_SEQUENCE:  // 序号错误
        return -EIO;  // 返回 IO 错误
    case ECL_CAN_ERR_BUSY:  // 对端忙
        return -EBUSY;  // 返回忙
    default:  // 其他 NACK
        return -EIO;  // 返回 IO 错误
    }
}

static int ecl_can_send_frame(u8 node, u8 session, u8 direction,
                              const u8 *data)  // 通过 CAN 核心发送一帧
{
    struct net_device *dev;  // 临时设备引用
    struct sk_buff *skb;  // 临时 skb
    struct can_frame *cf;  // CAN 帧指针
    u32 can_id;  // CAN ID
    int err;  // 发送结果

    if (ecl_can_build_can_id(node, session, direction, &can_id) < 0)  // 构造 ID
        return -EINVAL;  // 参数错误

    mutex_lock(&ecl_can_netdev_lock);  // 保护接口绑定
    dev = ecl_can_netdev;  // 取当前设备
    if (dev)  // 设备存在
        dev_hold(dev);  // 增加设备引用
    mutex_unlock(&ecl_can_netdev_lock);  // 解锁接口绑定

    if (!dev)  // 设备不存在
        return -ENETDOWN;  // 返回接口 down

    skb = alloc_can_skb(dev, &cf);  // 分配 CAN skb
    if (!skb)  // 分配失败
    {
        dev_put(dev);  // 释放设备引用
        return -ENOMEM;  // 返回内存错误
    }

    cf->can_id = can_id;  // 写入 CAN ID
    cf->can_dlc = 8;  // ECL-CAN 固定 DLC=8
    memcpy(cf->data, data, 8);  // 拷贝 8 字节数据

    err = can_send(skb, 0);  // 发送，不做本地回环
    dev_put(dev);  // 释放设备引用
    return err;  // 返回发送结果
}

static int ecl_can_tx_send_first(struct ecl_can_channel *channel)  // 发送 FIRST
{
    u8 data[8];  // 暂存 8 字节帧
    u32 half_len;  // FIRST 携带的 payload 长度
    int err;  // 发送结果

    half_len = channel->tx.total_len < 4 ? channel->tx.total_len : 4;  // 最多 4 字节
    if (ecl_can_build_first(data, channel->tx.total_len,
                            channel->tx.payload, half_len) < 0)  // 构造 FIRST
        return -EINVAL;  // 参数错误

    err = ecl_can_send_frame(channel->node, channel->session,
                             ECL_CAN_DIR_HOST_TO_NODE, data);  // 通过 CAN 发出
    if (err)  // 发送失败
    {
        channel->stats.can_tx_errors++;  // 记录 CAN 发送错误
        return err;  // 返回错误
    }

    channel->stats.tx_frames++;  // 统计发送帧
    channel->tx.last_acked = 0;  // 还没有收到确认
    channel->tx.next_send = 1;  // 下一个是第 1 个 CONT
    if (channel->tx.total_frames == 1)  // 单帧消息
        channel->tx.state = ECL_CAN_TX_WAIT_ACK;  // 直接等 ACK
    else  // 多帧消息
        channel->tx.state = ECL_CAN_TX_WAIT_CTS;  // 等 CTS

    return 0;  // 成功
}

static int ecl_can_tx_send_window(struct ecl_can_channel *channel,
                                  u16 start)  // 发送一个窗口的 CONT
{
    u16 end;  // 窗口结束序号
    u16 index;  // 当前帧序号
    u32 offset;  // payload 偏移
    u32 chunk_len;  // 当前块长度
    u8 data[8];  // 暂存 CAN 帧
    int err;  // 发送结果

    if (start < 1)  // 防止序号 0
        start = 1;  // 从第 1 帧开始

    if (channel->tx.window < 1 || start >= channel->tx.total_frames)  // 参数检查
        return -EINVAL;  // 参数错误

    end = start + channel->tx.window;  // 窗口上限
    if (end > channel->tx.total_frames)  // 不超过总帧数
        end = channel->tx.total_frames;  // 截断

    for (index = start; index < end; index++)  // 逐帧发送
    {
        offset = 4 + (index - 1) * 6;  // 计算 payload 偏移
        if (offset >= channel->tx.total_len)  // 偏移越界
            return -EINVAL;  // 参数错误

        chunk_len = channel->tx.total_len - offset;  // 剩余字节数
        if (chunk_len > 6)  // 每帧最多 6 字节
            chunk_len = 6;  // 截断

        if (ecl_can_build_cont(data, index & 0xFF,
                               channel->tx.payload + offset,
                               chunk_len) < 0)  // 构造 CONT
            return -EINVAL;  // 参数错误

        err = ecl_can_send_frame(channel->node, channel->session,
                                 ECL_CAN_DIR_HOST_TO_NODE, data);  // 发出 CONT
        if (err)  // 发送失败
        {
            channel->stats.can_tx_errors++;  // 记录发送错误
            return err;  // 返回错误
        }

        channel->stats.tx_frames++;  // 统计发送帧
    }

    channel->tx.last_acked = start;  // 记录当前窗口起点
    channel->tx.next_send = end;  // 下一个待确认序号
    channel->tx.state = ECL_CAN_TX_WAIT_ACK;  // 等待 ACK
    return 0;  // 成功
}

static u16 ecl_can_tx_resolve(struct ecl_can_channel *channel,
                              u8 next_seq, bool include_start)  // 映射 8 位 seq 到帧序号
{
    u16 start;  // 搜索起点
    u16 index;  // 当前帧序号

    start = include_start ? channel->tx.last_acked :
                            channel->tx.last_acked + 1;  // 是否包含窗口起点

    for (index = start; index <= channel->tx.next_send; index++)  // 搜索当前窗口
    {
        if ((index & 0xFF) == next_seq)  // 8 位序号匹配
            return index;  // 找到帧序号
    }

    return 0;  // 没找到
}

static bool ecl_can_tx_handle_control(struct ecl_can_channel *channel,
                                      const struct ecl_can_decoded_frame *frame)  // 处理收到的控制帧
{
    u16 index;  // 解析出的帧序号
    int err;  // 发送结果

    if (frame->type == ECL_CAN_TYPE_NACK)  // 收到 NACK
        channel->stats.nacks++;  // 统计 NACK

    if (!channel->tx.active)  // 没有活动发送
        return false;  // 忽略

    switch (frame->type)  // 分发控制帧
    {
    case ECL_CAN_TYPE_CTS:  // CTS
        if (channel->tx.state != ECL_CAN_TX_WAIT_CTS)  // 不在等 CTS
            return false;  // 忽略

        index = ecl_can_tx_resolve(channel, frame->next_seq, false);  // 解析 next_seq
        if (!index)  // 不在当前窗口
        {
            channel->stats.seq_errors++;  // 序号错误
            return false;  // 忽略
        }

        channel->tx.window = frame->window;  // 使用对端窗口
        channel->tx.last_acked = index;  // 记录窗口起点
        channel->tx.next_send = index;  // 从该帧开始发送

        if (index >= channel->tx.total_frames)  // 已经发送完
        {
            channel->tx.state = ECL_CAN_TX_DONE;  // 完成
            channel->stats.tx_messages++;  // 成功消息数加一
            return true;  // 通知 write
        }

        err = ecl_can_tx_send_window(channel, index);  // 发送窗口
        if (err)  // 发送失败
            ecl_can_tx_fail(channel, err);  // 标记失败
        return true;  // 通知 write

    case ECL_CAN_TYPE_ACK:  // ACK
        if (channel->tx.state != ECL_CAN_TX_WAIT_ACK)  // 不在等 ACK
            return false;  // 忽略

        index = ecl_can_tx_resolve(channel, frame->next_seq, false);  // 解析 next_seq
        if (!index)  // 不在当前窗口
        {
            channel->stats.seq_errors++;  // 序号错误
            return false;  // 忽略
        }

        channel->tx.last_acked = index;  // 更新窗口起点
        channel->tx.next_send = index;  // 更新下一个发送序号

        if (index == channel->tx.total_frames)  // 全部确认
        {
            channel->tx.state = ECL_CAN_TX_DONE;  // 完成
            channel->stats.tx_messages++;  // 成功消息数加一
            return true;  // 通知 write
        }

        err = ecl_can_tx_send_window(channel, index);  // 发送下一窗口
        if (err)  // 发送失败
            ecl_can_tx_fail(channel, err);  // 标记失败
        return true;  // 通知 write

    case ECL_CAN_TYPE_NACK:  // NACK
        if (channel->tx.state != ECL_CAN_TX_WAIT_CTS &&
            channel->tx.state != ECL_CAN_TX_WAIT_ACK)  // 不在等待状态
            return false;  // 忽略

        if (frame->status != ECL_CAN_ERR_TIMEOUT &&
            frame->status != ECL_CAN_ERR_SEQUENCE &&
            frame->status != ECL_CAN_ERR_BUSY)  // 不可重试错误
        {
            ecl_can_tx_fail(channel, ecl_can_tx_status_error(frame->status));  // 标记失败
            return true;  // 通知 write
        }

        if (channel->tx.retries_used >= channel->max_retries)  // 已达到重试上限
        {
            ecl_can_tx_fail(channel, ecl_can_tx_status_error(frame->status));  // 标记失败
            return true;  // 通知 write
        }

        channel->tx.retries_used++;  // 增加重试次数
        channel->stats.retries++;  // 统计重试

        if (channel->tx.state == ECL_CAN_TX_WAIT_CTS ||
            channel->tx.total_frames == 1)  // 重发 FIRST
        {
            err = ecl_can_tx_send_first(channel);  // 重发 FIRST
            if (err)  // 发送失败
                ecl_can_tx_fail(channel, err);  // 标记失败
            return true;  // 通知 write
        }

        if (frame->status == ECL_CAN_ERR_SEQUENCE)  // 对端要求从指定 seq 重传
        {
            index = ecl_can_tx_resolve(channel, frame->next_seq, true);  // 解析序号
            if (!index)  // 无法解析时退回窗口起点
            {
                channel->stats.seq_errors++;  // 记录序号错误
                index = channel->tx.last_acked;  // 使用当前窗口起点
            }

            channel->tx.last_acked = index;  // 更新窗口起点
            channel->tx.next_send = index;  // 更新下一发送序号
            if (index >= channel->tx.total_frames)  // 到达末尾
            {
                ecl_can_tx_fail(channel, ecl_can_tx_status_error(frame->status));  // 标记失败
                return true;  // 通知 write
            }

            err = ecl_can_tx_send_window(channel, index);  // 从指定帧重发
        }
        else  // BUSY/TIMEOUT：重发当前窗口
        {
            err = ecl_can_tx_send_window(channel, channel->tx.last_acked);  // 重发窗口
        }

        if (err)  // 发送失败
            ecl_can_tx_fail(channel, err);  // 标记失败
        return true;  // 通知 write

    case ECL_CAN_TYPE_ABORT:  // ABORT
        ecl_can_tx_fail(channel, -ECANCELED);  // 对端中止
        return true;  // 通知 write

    default:  // 非控制帧
        return false;  // 忽略
    }
}

static int ecl_can_tx_handle_timeout(struct ecl_can_channel *channel)  // 处理等待超时
{
    int err;  // 发送结果

    if (channel->tx.state == ECL_CAN_TX_WAIT_CTS)  // 等待 CTS 超时
        channel->stats.cts_timeouts++;  // CTS 超时计数
    else  // 等待 ACK 超时
        channel->stats.ack_timeouts++;  // ACK 超时计数

    if (channel->tx.retries_used >= channel->max_retries)  // 达到重试上限
    {
        ecl_can_tx_fail(channel, -ETIMEDOUT);  // 标记超时失败
        return -ETIMEDOUT;  // 返回超时
    }

    channel->tx.retries_used++;  // 增加重试次数
    channel->stats.retries++;  // 统计重试

    if (channel->tx.state == ECL_CAN_TX_WAIT_CTS ||
        channel->tx.total_frames == 1)  // 重发 FIRST
        err = ecl_can_tx_send_first(channel);  // 重发 FIRST
    else  // 重发当前窗口
        err = ecl_can_tx_send_window(channel, channel->tx.last_acked);  // 重发窗口

    if (err)  // 发送失败
    {
        ecl_can_tx_fail(channel, err);  // 标记失败
        return err;  // 返回错误
    }

    return 0;  // 已重发
}

static int ecl_can_rx_queue_message(struct ecl_can_channel *channel,
                                    const u8 *data, u16 len)  // 把完整消息放入读队列
{
    struct ecl_can_rx_message *message;  // 新消息对象

    if (atomic_read(&channel->rx_queued) >= ECL_CAN_RX_MESSAGE_MAX)  // 读队列已满
        return -ENOSPC;  // 返回队列满

    message = kmalloc(sizeof(*message) + len, GFP_KERNEL);  // 分配消息和 payload
    if (!message)  // 分配失败
        return -ENOMEM;  // 返回内存错误

    message->len = len;  // 保存消息长度
    memcpy(message->data, data, len);  // 拷贝 payload
    list_add_tail(&message->list, &channel->rx_messages);  // 加入队列尾部
    atomic_inc(&channel->rx_queued);  // 队列计数加一
    wake_up_interruptible(&channel->read_wq);  // 唤醒 read
    return 0;  // 入队成功
}

static int ecl_can_rx_send_control(struct ecl_can_channel *channel,  // 发送接收方向控制帧
                                   u8 type, u8 next_seq,
                                   u8 window, u8 status)
{
    u8 data[8];  // 暂存控制帧
    int err;  // 发送结果

    if (ecl_can_build_ctrl(data, type, next_seq, window, status) < 0)  // 构造控制帧
        return -EINVAL;  // 参数错误

    err = ecl_can_send_frame(channel->node, channel->session,  // 发送控制帧
                             ECL_CAN_DIR_HOST_TO_NODE, data);  // 方向 host→node
    if (err)  // 发送失败
        channel->stats.can_tx_errors++;  // 记录发送错误
    return err;  // 返回发送结果
}

static void ecl_can_rx_schedule_timeout(struct ecl_can_channel *channel)  // 更新重组超时
{
    unsigned long timeout = msecs_to_jiffies(ECL_CAN_RX_ASSEMBLY_TIMEOUT_MS);  // 超时 jiffies

    channel->rx.deadline = jiffies + timeout;  // 记录截止时间
    mod_delayed_work(system_wq, &channel->rx_timeout_work, timeout);  // 安排超时工作
}

static bool ecl_can_rx_recent_duplicate(struct ecl_can_channel *channel,
                                        u8 seq)  // 判断是否为最近重复 CONT
{
    u16 back;  // 回看帧数
    u16 index;  // 回看到的帧序号

    for (back = 1; back <= channel->rx.window; back++)  // 在当前窗口内回看
    {
        if (channel->rx.next_expected <= back)  // 没有更早的有效帧
            continue;  // 继续
        index = channel->rx.next_expected - back;  // 计算历史帧序号
        if (index >= 1 && (index & 0xFF) == seq)  // 匹配 8 位序号
            return true;  // 是重复帧
    }
    return false;  // 不是重复帧
}

static bool ecl_can_rx_completed_valid(struct ecl_can_channel *channel)  // 最近完成缓存是否有效
{
    if (!channel->completed.valid)  // 没有缓存
        return false;  // 无效

    if (time_after_eq(jiffies, channel->completed.expires))  // 缓存已过期
    {
        channel->completed.valid = false;  // 标记过期
        return false;  // 无效
    }

    return true;  // 缓存有效
}

static void ecl_can_rx_completed_clear(struct ecl_can_channel *channel)  // 清空完成缓存
{
    memset(&channel->completed, 0, sizeof(channel->completed));  // 全部清零
}

static void ecl_can_rx_completed_set_single(struct ecl_can_channel *channel,
                                            const struct ecl_can_decoded_frame *frame)  // 缓存单帧完成状态
{
    ecl_can_rx_completed_clear(channel);  // 先清空旧缓存
    channel->completed.valid = true;  // 标记有效
    channel->completed.total_len = frame->total_len;  // 保存长度
    channel->completed.total_frames = 1;  // 单帧
    channel->completed.window = (u8)channel->window;  // 保存窗口
    memcpy(channel->completed.single_payload, frame->payload,  // 保存单帧内容
           frame->total_len);  // 最长 4 字节
    channel->completed.expires = jiffies +  // 计算过期时间
        msecs_to_jiffies(ECL_CAN_RX_COMPLETED_CACHE_MS);  // 1 秒缓存
}

static void ecl_can_rx_completed_set_multi(struct ecl_can_channel *channel,
                                           u16 total_len, u16 total_frames,
                                           u8 window)  // 缓存多帧完成状态
{
    ecl_can_rx_completed_clear(channel);  // 先清空旧缓存
    channel->completed.valid = true;  // 标记有效
    channel->completed.total_len = total_len;  // 保存长度
    channel->completed.total_frames = total_frames;  // 保存总帧数
    channel->completed.window = window;  // 保存窗口
    channel->completed.expires = jiffies +  // 计算过期时间
        msecs_to_jiffies(ECL_CAN_RX_COMPLETED_CACHE_MS);  // 1 秒缓存
}

static bool ecl_can_rx_completed_single_matches(struct ecl_can_channel *channel,
                                                const struct ecl_can_decoded_frame *frame)  // 判断单帧重复
{
    if (!ecl_can_rx_completed_valid(channel))  // 无有效缓存
        return false;  // 不匹配

    if (channel->completed.total_frames != 1 ||  // 不是单帧
        channel->completed.total_len != frame->total_len ||  // 长度不同
        frame->total_len > 4)  // 非法长度
        return false;  // 不匹配

    return memcmp(channel->completed.single_payload, frame->payload,  // 比较内容
                  frame->total_len) == 0;  // 完全一致
}

static bool ecl_can_rx_completed_cont_duplicate(struct ecl_can_channel *channel,
                                                u8 seq)  // 判断完成后的最后窗口重复 CONT
{
    u16 start;  // 最后窗口起始序号
    u16 index;  // 当前帧序号

    if (!ecl_can_rx_completed_valid(channel))  // 无有效缓存
        return false;  // 不是重复

    if (channel->completed.total_frames <= 1)  // 单帧没有 CONT
        return false;  // 不匹配

    start = channel->completed.total_frames > channel->completed.window ?  // 计算最后窗口起点
            channel->completed.total_frames - channel->completed.window : 1;  // 至少从 1 开始

    for (index = start; index < channel->completed.total_frames; index++)  // 检查最后窗口
    {
        if ((index & 0xFF) == seq)  // 8 位序号匹配
            return true;  // 是窗口内重复帧
    }

    return false;  // 不是重复帧
}

static void ecl_can_rx_finalize(struct ecl_can_channel *channel)  // 完成一条多帧消息
{
    u8 *payload = channel->rx.payload;  // 保存重组缓冲
    u16 total_len = channel->rx.total_len;  // 保存总长度
    u16 total_frames = channel->rx.total_frames;  // 保存总帧数
    u8 window = channel->rx.window;  // 保存窗口
    u16 next_expected = channel->rx.next_expected;  // 保存下一期望序号
    u16 received = channel->rx.received;  // 保存已收字节数
    int err;  // 入队结果

    channel->rx.payload = NULL;  // 防止重复释放
    memset(&channel->rx, 0, sizeof(channel->rx));  // 清空重组状态

    if (received != total_len || next_expected != total_frames)  // 长度不匹配
    {
        channel->stats.length_errors++;  // 长度错误加一
        kfree(payload);  // 释放重组缓冲
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知对端长度错误
                                ECL_CAN_ERR_LENGTH);  // 状态 LENGTH
        return;  // 结束
    }

    err = ecl_can_rx_queue_message(channel, payload, total_len);  // 完整消息入队
    kfree(payload);  // 释放重组缓冲
    if (err)  // 入队失败
    {
        channel->stats.dropped++;  // 记录丢弃
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知对端未就绪
                                ECL_CAN_ERR_NOT_READY);  // 状态 NOT_READY
        return;  // 结束
    }

    channel->stats.rx_messages++;  // 完整消息数加一
    ecl_can_rx_completed_set_multi(channel, total_len,  // 缓存完成状态
                                   total_frames, window);  // 保存长度/帧数/窗口
    ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK,  // 回最终 ACK
                            (u8)(total_frames & 0xFF), window, 0);  // next_seq=总帧数
}

static void ecl_can_rx_handle_first(struct ecl_can_channel *channel,
                                    const struct ecl_can_decoded_frame *frame)  // 处理 FIRST
{
    u16 total_frames;  // 总帧数
    int err;  // 入队结果

    total_frames = ecl_can_frame_count(frame->total_len);  // 计算总帧数

    if (channel->rx.active)  // 已有重组
    {
        if (frame->total_len == channel->rx.total_len)  // 重发的 FIRST
        {
            ecl_can_rx_schedule_timeout(channel);  // 刷新重组超时
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_CTS, 1,  // 重发 CTS
                                    channel->rx.window, 0);  // 当前窗口
        }
        else  // 另一条消息到来
        {
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_NACK, 1,  // 通知忙
                                    (u8)channel->window,  // 当前窗口
                                    ECL_CAN_ERR_BUSY);  // 状态 BUSY
        }
        return;  // 结束
    }

    if (ecl_can_rx_completed_single_matches(channel, frame))  // 单帧 ACK 丢失后的重复 FIRST
    {
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK, 1,  // 重发单帧 ACK
                                channel->completed.window, 0);  // 使用完成时窗口
        return;  // 不重复交付
    }

    if (atomic_read(&channel->rx_queued) >= ECL_CAN_RX_MESSAGE_MAX)  // 读队列已满
    {
        channel->stats.dropped++;  // 记录丢弃
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_NACK, 1,  // 通知忙
                                (u8)channel->window,  // 当前窗口
                                ECL_CAN_ERR_BUSY);  // 状态 BUSY
        return;  // 结束
    }

    if (total_frames == 1)  // 单帧消息
    {
        err = ecl_can_rx_queue_message(channel, frame->payload,  // 直接入队
                                       frame->total_len);  // 实际长度
        if (err)  // 入队失败
        {
            channel->stats.dropped++;  // 记录丢弃
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知未就绪
                                    ECL_CAN_ERR_NOT_READY);  // 状态 NOT_READY
            return;  // 结束
        }

        channel->stats.rx_messages++;  // 完整消息数加一
        ecl_can_rx_completed_set_single(channel, frame);  // 缓存单帧完成状态
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK, 1,  // 单帧 ACK
                                (u8)channel->window, 0);  // next_seq=1
        return;  // 结束
    }

    channel->rx.payload = kzalloc(frame->total_len, GFP_KERNEL);  // 分配重组缓冲
    if (!channel->rx.payload)  // 分配失败
    {
        channel->stats.dropped++;  // 记录丢弃
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知未就绪
                                ECL_CAN_ERR_NOT_READY);  // 状态 NOT_READY
        return;  // 结束
    }

    ecl_can_rx_completed_clear(channel);  // 新多帧消息清空旧完成缓存
    memcpy(channel->rx.payload, frame->payload, 4);  // 保存 FIRST 的前 4 字节
    channel->rx.total_len = frame->total_len;  // 保存总长度
    channel->rx.total_frames = total_frames;  // 保存总帧数
    channel->rx.next_expected = 1;  // 下一个期望 CONT 序号
    channel->rx.received = 4;  // 已收到 4 字节
    channel->rx.received_since_ack = 0;  // 尚未收到 CONT
    channel->rx.window = channel->window;  // 使用当前 channel 窗口
    channel->rx.active = true;  // 标记重组活动
    ecl_can_rx_schedule_timeout(channel);  // 启动重组超时
    ecl_can_rx_send_control(channel, ECL_CAN_TYPE_CTS, 1,  // 发 CTS
                            channel->rx.window, 0);  // 窗口
}

static void ecl_can_rx_handle_cont(struct ecl_can_channel *channel,
                                   const struct ecl_can_decoded_frame *frame)  // 处理 CONT
{
    u8 expected;  // 期望的 8 位序号
    u16 remaining;  // 剩余字节数
    u16 take;  // 本帧可取字节数

    if (!channel->rx.active)  // 没有活动重组
    {
        if (ecl_can_rx_completed_cont_duplicate(channel, frame->seq))  // 最后窗口重发
        {
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK,  // 重发最终 ACK
                                    (u8)(channel->completed.total_frames & 0xFF),  // next_seq
                                    channel->completed.window, 0);  // 完成时窗口
        }
        return;  // 不重复交付
    }

    expected = (u8)(channel->rx.next_expected & 0xFF);  // 计算期望序号
    if (frame->seq == expected)  // 序号正确
    {
        remaining = channel->rx.total_len - channel->rx.received;  // 剩余长度
        if (!remaining)  // 已经收完
        {
            channel->stats.length_errors++;  // 长度状态异常
            return;  // 忽略
        }

        take = remaining < 6 ? remaining : 6;  // 最多取 6 字节
        memcpy(channel->rx.payload + channel->rx.received,  // 写入重组缓冲
               frame->payload, take);  // 拷贝数据
        channel->rx.received += take;  // 更新已收字节数
        channel->rx.next_expected++;  // 下一期望序号
        channel->rx.received_since_ack++;  // 当前窗口计数

        if (channel->rx.next_expected >= channel->rx.total_frames)  // 已经收完
        {
            ecl_can_rx_finalize(channel);  // 完成消息
            return;  // 结束
        }

        ecl_can_rx_schedule_timeout(channel);  // 刷新超时
        if (channel->rx.received_since_ack >= channel->rx.window)  // 收满一个窗口
        {
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK,  // 发窗口 ACK
                                    (u8)(channel->rx.next_expected & 0xFF),  // next_seq
                                    channel->rx.window, 0);  // 窗口
            channel->rx.received_since_ack = 0;  // 窗口计数清零
        }
        return;  // 结束
    }

    if (ecl_can_rx_recent_duplicate(channel, frame->seq))  // 最近重复 CONT
    {
        ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ACK,  // 重发当前 ACK
                                expected, channel->rx.window, 0);  // 当前期望序号
        return;  // 结束
    }

    channel->stats.seq_errors++;  // 序号错误
    ecl_can_rx_send_control(channel, ECL_CAN_TYPE_NACK, expected,  // 请求重传
                            channel->rx.window,  // 当前窗口
                            ECL_CAN_ERR_SEQUENCE);  // 状态 SEQUENCE
}

static void ecl_can_rx_handle_data(struct ecl_can_channel *channel,
                                   const struct ecl_can_decoded_frame *frame)  // 分发数据帧
{
    if (frame->type == ECL_CAN_TYPE_FIRST)  // FIRST
        ecl_can_rx_handle_first(channel, frame);  // 处理 FIRST
    else if (frame->type == ECL_CAN_TYPE_CONT)  // CONT
        ecl_can_rx_handle_cont(channel, frame);  // 处理 CONT
}

static void ecl_can_rx_timeout_work(struct work_struct *work)  // 重组超时回调
{
    struct ecl_can_channel *channel = container_of(work,  // 取 channel
        struct ecl_can_channel, rx_timeout_work.work);  // delayed_work 内部 work
    unsigned long delay;  // 剩余时间

    mutex_lock(&ecl_can_channels_lock);  // 锁住 channel 链表
    if (channel->rx.active)  // 还有活动重组
    {
        if (time_after_eq(jiffies, channel->rx.deadline))  // 已超时
        {
            kfree(channel->rx.payload);  // 释放重组缓冲
            memset(&channel->rx, 0, sizeof(channel->rx));  // 清空状态
            channel->stats.dropped++;  // 记录丢弃
            ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知对端超时
                                    ECL_CAN_ERR_TIMEOUT);  // 状态 TIMEOUT
        }
        else  // 还没到截止时间
        {
            delay = channel->rx.deadline - jiffies;  // 计算剩余 jiffies
            if (delay < 1)  // 至少延迟 1
                delay = 1;  // 防止 0
            mod_delayed_work(system_wq, &channel->rx_timeout_work, delay);  // 延后检查
        }
    }
    mutex_unlock(&ecl_can_channels_lock);  // 解锁 channel 链表
}

static void ecl_can_process_frame(const struct can_frame *frame)  // 校验并更新接收统计
{
    struct ecl_can_channel *channel;  // 当前遍历的 channel
    struct ecl_can_decoded_frame decoded;  // 解码结果
    enum ecl_can_decode_result result;  // 解码返回码

    result = ecl_can_decode_frame(frame->can_id, frame->data,  // 解码 CAN ID 和 8 字节数据
                                  frame->can_dlc, &decoded);
    if (result == ECL_CAN_DECODE_BAD_CHANNEL)  // 非法 channel 无法归属
    {
        atomic64_inc(&ecl_can_rx_dropped);  // 全局丢帧计数加一
        return;  // 直接返回
    }

    if (decoded.direction != ECL_CAN_DIR_NODE_TO_HOST)  // 只处理 node→host 帧
        return;  // host→node 忽略

    mutex_lock(&ecl_can_channels_lock);  // 锁住 channel 链表
    list_for_each_entry(channel, &ecl_can_channels, list)  // 遍历所有 channel
    {
        if (!ecl_can_channel_matches(channel, decoded.node,  // 跳过地址不匹配的 channel
                                     decoded.session))  // 支持默认 channel 规则
            continue;  // 继续下一个

        switch (result)  // 按解码结果记统计
        {
        case ECL_CAN_DECODE_OK:  // 合法帧
            channel->stats.rx_frames++;  // rx_frames 加一
            if (decoded.type == ECL_CAN_TYPE_CTS ||  // CTS
                decoded.type == ECL_CAN_TYPE_ACK ||  // ACK
                decoded.type == ECL_CAN_TYPE_NACK ||  // NACK
                decoded.type == ECL_CAN_TYPE_ABORT)  // ABORT
            {
                if (ecl_can_tx_handle_control(channel, &decoded))  // 处理发送响应
                {
                    atomic_inc(&channel->tx_event);  // 通知 write
                    wake_up_interruptible(&channel->tx_wq);  // 唤醒等待者
                }
            }
            else if (decoded.type == ECL_CAN_TYPE_FIRST ||  // node→host FIRST
                     decoded.type == ECL_CAN_TYPE_CONT)  // node→host CONT
            {
                ecl_can_rx_handle_data(channel, &decoded);  // 接收重组
            }
            break;
        case ECL_CAN_DECODE_BAD_LENGTH:  // 长度错误
            channel->stats.length_errors++;  // length_errors 加一
            if (decoded.type == ECL_CAN_TYPE_FIRST)  // 非法 FIRST 长度
                ecl_can_rx_send_control(channel, ECL_CAN_TYPE_ABORT, 0, 0,  // 通知长度错误
                                        ECL_CAN_ERR_LENGTH);  // 状态 LENGTH
            break;
        case ECL_CAN_DECODE_BAD_SEQUENCE:  // 序号错误
            channel->stats.seq_errors++;  // seq_errors 加一
            if (decoded.type == ECL_CAN_TYPE_FIRST)  // 非法 FIRST 序号
                ecl_can_rx_send_control(channel, ECL_CAN_TYPE_NACK, 1,  // 请求重传
                                        (u8)channel->window,  // 当前窗口
                                        ECL_CAN_ERR_SEQUENCE);  // 状态 SEQUENCE
            break;
        default:  // 非法帧
            channel->stats.dropped++;  // dropped 加一
            break;
        }
    }
    mutex_unlock(&ecl_can_channels_lock);  // 解锁 channel 链表
}

static void ecl_can_rx_work_handler(struct work_struct *work)  // 工作队列处理函数
{
    struct can_frame frame;  // 临时帧

    while (ecl_can_rxq_dequeue(&frame))  // 循环取帧
        ecl_can_process_frame(&frame);  // 处理取出的帧
}

static void ecl_can_rx_handler(struct sk_buff *skb, void *data)  // CAN 接收回调
{
    struct can_frame frame;  // 临时帧
    unsigned long flags;  // 中断状态
    bool enqueued = false;  // 是否成功入队

    if (!skb || skb->len != sizeof(frame))  // 只接受 classic CAN 帧
        return;  // 长度不符则丢弃

    memcpy(&frame, skb->data, sizeof(frame));  // 拷贝 can_frame

    spin_lock_irqsave(&ecl_can_rxq.lock, flags);  // 锁住队列
    if (ecl_can_rxq.count < ECL_CAN_RX_QUEUE_SIZE)  // 队列未满
    {
        ecl_can_rxq.frames[ecl_can_rxq.tail] = frame;  // 写入队尾
        ecl_can_rxq.tail = (ecl_can_rxq.tail + 1) % ECL_CAN_RX_QUEUE_SIZE;  // 队尾前移
        ecl_can_rxq.count++;  // 帧数加一
        enqueued = true;  // 标记成功
    }
    spin_unlock_irqrestore(&ecl_can_rxq.lock, flags);  // 解锁

    if (!enqueued)  // 队列满时丢弃
    {
        atomic64_inc(&ecl_can_rx_dropped);  // 全局丢帧加一
        pr_warn_ratelimited("ecl_can: receive queue full, frame dropped\n");  // 限速打印日志
    }

    queue_work(ecl_can_rx_wq, &ecl_can_rx_work);  // 调度工作队列
}

static int ecl_can_attach(struct net_device *dev)  // 绑定 CAN 接口并注册接收
{
    int err;  // 错误码

    if (ecl_can_netdev)  // 已经绑定则返回忙
        return -EBUSY;  // 返回忙

    if (dev->type != ARPHRD_CAN)  // 必须为 CAN 设备
        return -ENODEV;  // 返回设备错误

    if (!netif_running(dev))  // 接口必须在 UP 状态
        return -ENETDOWN;  // 返回接口 down

    err = can_rx_register(dev_net(dev), dev, ECL_CAN_FILTER_CAN_ID,  // 注册 0x600 过滤器
                          ECL_CAN_FILTER_CAN_MASK, ecl_can_rx_handler, NULL,  // 过滤器掩码
                          "ecl_can", NULL);  // 回调函数和私有数据
    if (err)  // 注册失败
    {
        pr_err("ecl_can: can_rx_register failed for %s: %d\n",  // 打印注册错误
               dev->name, err);
        return err;  // 返回错误
    }

    ecl_can_rx_registered = true;  // 标记已注册
    ecl_can_netdev = dev;  // 保存设备
    ecl_can_bus_off_seen = ((struct can_priv *)netdev_priv(dev))->can_stats.bus_off;  // 记录当前 bus-off 基线
    pr_info("ecl_can: attached to %s\n", dev->name);  // 打印绑定成功
    return 0;  // 成功
}

static void ecl_can_detach(void)  // 解绑 CAN 接口
{
    struct net_device *dev = ecl_can_netdev;  // 当前绑定设备

    if (!dev)  // 未绑定则返回
        return;  // 直接返回

    if (ecl_can_rx_registered)  // 已注册才注销
    {
        can_rx_unregister(dev_net(dev), dev, ECL_CAN_FILTER_CAN_ID,  // 注销 CAN 接收
                          ECL_CAN_FILTER_CAN_MASK, ecl_can_rx_handler, NULL);  // 匹配注册时的过滤条件
        ecl_can_rx_registered = false;  // 清除注册标志
    }

    pr_info("ecl_can: detached from %s\n", dev->name);  // 打印解绑信息
    dev_put(dev);  // 释放设备引用
    ecl_can_netdev = NULL;  // 清空指针
}

static int ecl_can_attach_by_name(void)  // 按名字查找并绑定接口
{
    struct net_device *dev;  // net_device 指针
    int err;  // 错误码

    if (ecl_can_netdev)  // 已绑定则成功
        return 0;  // 直接返回

    dev = dev_get_by_name(&init_net, ifname);  // 在 init_net 中查找
    if (!dev)  // 接口不存在
    {
        pr_info("ecl_can: CAN interface %s not found yet\n", ifname);  // 打印等待信息
        return -ENODEV;  // 返回未找到
    }

    if (dev->type != ARPHRD_CAN)  // 非 CAN 类型
    {
        pr_err("ecl_can: %s is not a CAN interface\n", ifname);  // 打印错误
        dev_put(dev);  // 释放引用
        return -EINVAL;  // 返回参数错误
    }

    if (!netif_running(dev))  // 接口未 UP
    {
        pr_info("ecl_can: %s is not up yet\n", ifname);  // 打印等待信息
        dev_put(dev);  // 释放引用
        return -ENETDOWN;  // 返回接口 down
    }

    err = ecl_can_attach(dev);  // 尝试绑定
    if (err)  // 绑定失败
        dev_put(dev);  // 释放引用

    return err;  // 返回结果
}

static void ecl_can_try_attach_event(struct net_device *dev)  // 网络事件触发时尝试绑定
{
    if (!ecl_can_netdev && !strcmp(dev->name, ifname) && netif_running(dev))  // 未绑定、名字匹配且接口 UP
    {  // 尝试绑定
        dev_hold(dev);  // 持有设备引用
        if (ecl_can_attach(dev))  // 绑定失败则释放
            dev_put(dev);  // 释放引用
    }
}

static int ecl_can_netdev_event(struct notifier_block *nb,  // 网络设备事件回调
                                unsigned long event, void *ptr)
{
    struct net_device *dev = netdev_notifier_info_to_dev(ptr);  // 获取事件设备
    struct net_device *tracked;  // 当前绑定设备
    u64 bus_off_now;  // 当前 CAN bus-off 累计次数
    u64 bus_off_delta = 0;  // 本次新增 bus-off 次数

    if (!dev || dev->type != ARPHRD_CAN)  // 忽略非 CAN 设备
        return NOTIFY_DONE;  // 继续 notifier 链

    if (!net_eq(dev_net(dev), &init_net))  // 只处理 init_net
        return NOTIFY_DONE;  // 继续 notifier 链

    if (event != NETDEV_UP && event != NETDEV_DOWN &&  // 只处理相关事件
        event != NETDEV_CHANGE && event != NETDEV_UNREGISTER)  // 其他事件忽略
        return NOTIFY_DONE;  // 继续 notifier 链

    mutex_lock(&ecl_can_netdev_lock);  // 锁住绑定状态
    tracked = ecl_can_netdev;  // 读取当前绑定
    if (tracked == dev)  // 当前设备已绑定
    {
        bus_off_now = ((struct can_priv *)netdev_priv(dev))->can_stats.bus_off;  // 读取累计值
        if (bus_off_now > ecl_can_bus_off_seen)  // 有新增 bus-off
        {
            bus_off_delta = bus_off_now - ecl_can_bus_off_seen;  // 计算增量
            ecl_can_bus_off_seen = bus_off_now;  // 更新基线
        }
    }

    switch (event)  // 按事件处理
    {
    case NETDEV_UP:  // 接口 UP
        if (tracked == dev)  // 已经绑定当前设备
            break;  // 直接结束
        ecl_can_try_attach_event(dev);  // 尝试绑定
        break;  // 结束 case

    case NETDEV_CHANGE:  // 接口状态变化
        if (tracked == dev)  // 变化的是当前设备
        {
            if (!netif_running(dev))  // 接口不再 UP
                ecl_can_detach();  // 解绑
        }
        else  // 其他设备变为 UP
        {
            ecl_can_try_attach_event(dev);  // 尝试绑定
        }
        break;  // 结束 case

    case NETDEV_DOWN:  // 接口 DOWN
        if (tracked == dev)  // 是当前设备
            ecl_can_detach();  // 解绑
        break;  // 结束 case

    case NETDEV_UNREGISTER:  // 接口注销
        if (tracked == dev)  // 是当前设备
            ecl_can_detach();  // 解绑
        break;  // 结束 case
    }

    mutex_unlock(&ecl_can_netdev_lock);  // 解锁绑定状态
    if (bus_off_delta)  // 有新增 bus-off 事件
        ecl_can_add_bus_off_events(bus_off_delta);  // 计入所有 channel
    return NOTIFY_DONE;  // 继续 notifier 链
}

static struct notifier_block ecl_can_netdev_nb = {  // notifier 注册对象
    .notifier_call = ecl_can_netdev_event,  // 事件回调函数
};

static int ecl_can_open(struct inode *inode, struct file *file)  // open 回调
{
    struct ecl_can_channel *channel;  // channel 指针
    int ret;  // 返回值

    channel = kzalloc(sizeof(*channel), GFP_KERNEL);  // 分配并清零 channel
    if (!channel)  // 分配失败
        return -ENOMEM;  // 返回 ENOMEM

    channel->node = 0;  // 默认节点 0
    channel->session = 0;  // 默认会话 0
    channel->window = ECL_CAN_DEFAULT_WINDOW;  // 默认窗口
    channel->timeout_ms = ECL_CAN_DEFAULT_TIMEOUT_MS;  // 默认超时
    channel->max_retries = ECL_CAN_DEFAULT_MAX_RETRIES;  // 默认重试次数
    channel->queue_dropped_base = (u64)atomic64_read(&ecl_can_rx_dropped);  // 记录丢帧基线
    atomic_set(&channel->tx_event, 0);  // 初始化发送事件计数
    init_waitqueue_head(&channel->tx_wq);  // 初始化发送等待队列
    atomic_set(&channel->rx_queued, 0);  // 初始化读队列计数
    init_waitqueue_head(&channel->read_wq);  // 初始化 read 等待队列
    INIT_LIST_HEAD(&channel->rx_messages);  // 初始化完整消息队列
    INIT_DELAYED_WORK(&channel->rx_timeout_work, ecl_can_rx_timeout_work);  // 初始化重组超时工作

    file->private_data = channel;  // 保存到文件私有数据

    ret = nonseekable_open(inode, file);  // 声明不可 seek
    if (ret)  // 设置失败
    {
        file->private_data = NULL;  // 清理私有数据
        kfree(channel);  // 释放 channel
        return ret;  // 返回错误
    }

    INIT_LIST_HEAD(&channel->list);  // 初始化链表节点
    mutex_lock(&ecl_can_channels_lock);  // 锁住链表
    if (ecl_can_channel_count >= max_channels)  // 已达到最大并发数
    {
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        file->private_data = NULL;  // 清理私有数据
        kfree(channel);  // 释放 channel
        return -ENOSPC;  // 返回 channel 已满
    }
    list_add_tail(&channel->list, &ecl_can_channels);  // 加入全局链表
    ecl_can_channel_count++;  // 打开 channel 数加一
    mutex_unlock(&ecl_can_channels_lock);  // 解锁链表

    return 0;  // 打开成功
}

static int ecl_can_release(struct inode *inode, struct file *file)  // release 回调
{
    struct ecl_can_channel *channel = file->private_data;  // 取 channel
    struct ecl_can_rx_message *message;  // 临时消息对象

    if (channel)  // 存在 channel
    {
        mutex_lock(&ecl_can_channels_lock);  // 锁住链表
        list_del(&channel->list);  // 从链表删除
        ecl_can_channel_count--;  // 打开 channel 数减一
        channel->rx.active = false;  // 禁止超时工作再重排
        mutex_unlock(&ecl_can_channels_lock);  // 解锁

        cancel_delayed_work_sync(&channel->rx_timeout_work);  // 等待重组超时工作结束
        kfree(channel->rx.payload);  // 释放未完成重组缓冲
        while (!list_empty(&channel->rx_messages))  // 释放已排队消息
        {
            message = list_first_entry(&channel->rx_messages,  // 取队首消息
                                       struct ecl_can_rx_message, list);  // 消息类型
            list_del(&message->list);  // 从队列移除
            kfree(message);  // 释放消息
        }
        atomic_set(&channel->rx_queued, 0);  // 清零队列计数
        kfree(channel);  // 释放 channel
    }

    file->private_data = NULL;  // 清空私有数据
    return 0;  // 返回成功
}

static ssize_t ecl_can_read(struct file *file, char __user *buf,  // read 回调
                            size_t count, loff_t *ppos)
{
    struct ecl_can_channel *channel = file->private_data;  // 当前 channel
    struct ecl_can_rx_message *message;  // 队首消息
    u16 len;  // 消息长度
    int ret;  // 等待结果

    if (!channel)  // channel 不存在
        return -EINVAL;  // 返回参数错误

    if (!count)  // 0 长度读取
        return 0;  // 直接返回 0

    for (;;)  // 读取一条完整消息
    {
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel 链表
        if (!list_empty(&channel->rx_messages))  // 有完整消息
        {
            message = list_first_entry(&channel->rx_messages,  // 取队首消息
                                       struct ecl_can_rx_message, list);  // 消息类型
            if (count < message->len)  // buffer 不足
            {
                mutex_unlock(&ecl_can_channels_lock);  // 解锁
                return -EMSGSIZE;  // 保留消息并返回
            }
            if (copy_to_user(buf, message->data, message->len))  // 拷贝给用户态
            {
                mutex_unlock(&ecl_can_channels_lock);  // 解锁
                return -EFAULT;  // 拷贝失败，保留消息
            }

            list_del(&message->list);  // 从队列移除
            atomic_dec(&channel->rx_queued);  // 队列计数减一
            len = message->len;  // 保存长度
            mutex_unlock(&ecl_can_channels_lock);  // 解锁
            kfree(message);  // 释放消息
            return len;  // 返回消息长度
        }

        if (file->f_flags & O_NONBLOCK)  // 非阻塞且没有消息
        {
            mutex_unlock(&ecl_can_channels_lock);  // 解锁
            return -EAGAIN;  // 返回 EAGAIN
        }
        mutex_unlock(&ecl_can_channels_lock);  // 解锁后等待

        ret = wait_event_interruptible(channel->read_wq,  // 等待完整消息
                    atomic_read(&channel->rx_queued) > 0);  // 队列非空
        if (ret)  // 被信号打断
            return -ERESTARTSYS;  // 返回中断错误
    }
}

static ssize_t ecl_can_write(struct file *file, const char __user *buf,  // write 回调
                             size_t count, loff_t *ppos)
{
    struct ecl_can_channel *channel = file->private_data;  // 当前 channel
    u8 *payload;  // 内核态 payload 缓冲
    u8 *free_payload;  // 退出时需要释放的缓冲
    int seen;  // 已观察到的发送事件
    long wait_ret;  // 等待结果
    unsigned long timeout;  // 等待超时时间
    int ret = 0;  // 发送结果

    if (!channel)  // channel 不存在
        return -EINVAL;  // 返回参数错误

    if (count < 1 || count > ECL_CAN_MAX_PAYLOAD)  // 校验 payload 长度
        return -EINVAL;  // 长度非法

    payload = kmalloc(count, GFP_KERNEL);  // 分配内核 payload 缓冲
    if (!payload)  // 分配失败
        return -ENOMEM;  // 返回内存错误

    if (copy_from_user(payload, buf, count))  // 复制用户数据
    {
        kfree(payload);  // 释放缓冲
        return -EFAULT;  // 返回复制失败
    }

    mutex_lock(&ecl_can_channels_lock);  // 锁住 channel 链表
    if (channel->tx.active)  // 同一 channel 已有发送
    {
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        kfree(payload);  // 释放缓冲
        return -EBUSY;  // 返回忙
    }

    memset(&channel->tx, 0, sizeof(channel->tx));  // 清零发送状态
    channel->tx.payload = payload;  // 保存 payload
    channel->tx.total_len = (u16)count;  // 保存总长度
    channel->tx.total_frames = ecl_can_frame_count((u16)count);  // 计算总帧数
    channel->tx.window = channel->window;  // 初始窗口
    channel->tx.active = true;  // 标记有活动发送
    atomic_set(&channel->tx_event, 0);  // 清零发送事件

    ret = ecl_can_tx_send_first(channel);  // 发送 FIRST
    if (ret)  // 发送失败
    {
        ecl_can_tx_fail(channel, ret);  // 标记失败
        goto out_locked;  // 清理并返回
    }

    for (;;)  // 等待 CTS/ACK 或超时
    {
        if (channel->tx.state == ECL_CAN_TX_DONE)  // 发送完成
        {
            ret = (int)count;  // 返回写入长度
            goto out_locked;  // 清理并返回
        }

        if (channel->tx.state == ECL_CAN_TX_FAILED)  // 发送失败
        {
            ret = channel->tx.error ? channel->tx.error : -EIO;  // 取错误码
            goto out_locked;  // 清理并返回
        }

        if (channel->tx.state != ECL_CAN_TX_WAIT_CTS &&
            channel->tx.state != ECL_CAN_TX_WAIT_ACK)  // 非等待状态
        {
            ret = -EIO;  // 返回内部错误
            goto out_locked;  // 清理并返回
        }

        seen = atomic_read(&channel->tx_event);  // 记录当前事件
        timeout = msecs_to_jiffies(channel->timeout_ms);  // 计算超时 jiffies
        mutex_unlock(&ecl_can_channels_lock);  // 释放锁后等待

        wait_ret = wait_event_interruptible_timeout(channel->tx_wq,
                    atomic_read(&channel->tx_event) != seen,
                    timeout);  // 等待发送进展或超时

        if (wait_ret < 0)  // 被信号打断
        {
            mutex_lock(&ecl_can_channels_lock);  // 重新加锁
            if (channel->tx.state == ECL_CAN_TX_WAIT_CTS ||
                channel->tx.state == ECL_CAN_TX_WAIT_ACK)  // 仍在等待
                ecl_can_tx_fail(channel, -ERESTARTSYS);  // 标记被中断
            ret = -ERESTARTSYS;  // 返回中断错误
            goto out_locked;  // 清理并返回
        }

        mutex_lock(&ecl_can_channels_lock);  // 重新锁住 channel 链表
        if (channel->tx.state == ECL_CAN_TX_DONE)  // 等待期间发送完成
        {
            ret = (int)count;  // 返回写入长度
            goto out_locked;  // 清理并返回
        }

        if (channel->tx.state == ECL_CAN_TX_FAILED)  // 等待期间发送失败
        {
            ret = channel->tx.error ? channel->tx.error : -EIO;  // 取错误码
            goto out_locked;  // 清理并返回
        }

        if (wait_ret == 0)  // 等待超时
        {
            ret = ecl_can_tx_handle_timeout(channel);  // 处理超时重试
            if (ret)  // 重试耗尽或发送失败
                goto out_locked;  // 清理并返回
        }
    }

out_locked:
    free_payload = channel->tx.payload;  // 保存待释放缓冲
    channel->tx.payload = NULL;  // 清空指针
    channel->tx.active = false;  // 标记发送结束
    channel->tx.state = ECL_CAN_TX_IDLE;  // 回到空闲
    mutex_unlock(&ecl_can_channels_lock);  // 解锁 channel 链表
    kfree(free_payload);  // 释放 payload
    return ret;  // 返回写入或错误结果
}

static __poll_t ecl_can_poll(struct file *file, poll_table *wait)  // poll 回调
{
    struct ecl_can_channel *channel = file->private_data;  // 当前 channel
    __poll_t mask = 0;  // 事件掩码

    if (!channel)  // channel 不存在
        return EPOLLERR;  // 返回错误事件

    poll_wait(file, &channel->read_wq, wait);  // 注册 read 等待队列
    if (atomic_read(&channel->rx_queued) > 0)  // 有完整消息
        mask |= EPOLLIN | EPOLLRDNORM;  // 报告可读
    return mask;  // 返回事件
}

static long ecl_can_ioctl(struct file *file, unsigned int cmd,  // ioctl 回调
                          unsigned long arg)
{
    struct ecl_can_channel *channel = file->private_data;  // 当前 channel
    struct ecl_can_addr addr;  // 临时 address
    struct ecl_can_stats stats;  // 临时 stats
    unsigned int value;  // 临时整数

    if (!channel)  // channel 不存在
        return -EINVAL;  // 返回参数错误

    switch (cmd)  // 按命令分支
    {
    case ECL_CAN_IOC_SET_CHANNEL:  // 设置 channel
        if (copy_from_user(&addr, (void __user *)arg, sizeof(addr)))  // 从用户态复制
            return -EFAULT;  // 复制失败
        if (addr.node >= ECL_CAN_MAX_NODES || addr.session >= ECL_CAN_MAX_SESSIONS)  // 校验范围
            return -EINVAL;  // 越界
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        if (channel->tx.active || channel->rx.active ||  // 收发过程中禁止改 channel
            !list_empty(&channel->rx_messages))  // 还有未读消息
        {
            mutex_unlock(&ecl_can_channels_lock);  // 解锁
            return -EBUSY;  // 返回忙
        }
        if (ecl_can_address_bound(addr.node, addr.session,  // 同一地址只允许一个 channel
                                  channel))  // 排除自身
        {
            mutex_unlock(&ecl_can_channels_lock);  // 解锁
            return -EBUSY;  // 地址已被占用
        }
        channel->node = addr.node;  // 保存 node
        channel->session = addr.session;  // 保存 session
        channel->bound = true;  // 标记显式绑定
        ecl_can_rx_completed_clear(channel);  // 换 channel 后清空旧完成缓存
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        return 0;  // 成功

    case ECL_CAN_IOC_GET_CHANNEL:  // 读取 channel
        memset(&addr, 0, sizeof(addr));  // 清零临时结构
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        addr.node = channel->node;  // 填充 node
        addr.session = channel->session;  // 填充 session
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        if (copy_to_user((void __user *)arg, &addr, sizeof(addr)))  // 复制给用户态
            return -EFAULT;  // 复制失败
        return 0;  // 成功

    case ECL_CAN_IOC_GET_STATS:  // 读取统计
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        stats = channel->stats;  // 拷贝当前统计
        stats.dropped += (u64)atomic64_read(&ecl_can_rx_dropped) -  // 加上队列丢弃增量
                         channel->queue_dropped_base;  // 减去基线
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        if (copy_to_user((void __user *)arg, &stats, sizeof(stats)))  // 复制给用户态
            return -EFAULT;  // 复制失败
        return 0;  // 成功

    case ECL_CAN_IOC_RESET_STATS:  // 清零统计
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        memset(&channel->stats, 0, sizeof(channel->stats));  // 清零统计
        channel->queue_dropped_base = (u64)atomic64_read(&ecl_can_rx_dropped);  // 更新丢帧基线
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        return 0;  // 成功

    case ECL_CAN_IOC_SET_TIMEOUT:  // 设置超时
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))  // 复制超时值
            return -EFAULT;  // 复制失败
        if (!value)  // 不能为 0
            return -EINVAL;  // 参数错误
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        channel->timeout_ms = value;  // 保存超时
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        return 0;  // 成功

    case ECL_CAN_IOC_SET_WINDOW:  // 设置窗口
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))  // 复制窗口值
            return -EFAULT;  // 复制失败
        if (value < 1 || value > 8)  // 窗口范围 1..8
            return -EINVAL;  // 窗口非法
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        channel->window = value;  // 保存窗口
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        return 0;  // 成功

    case ECL_CAN_IOC_SET_RETRIES:  // 设置重试次数
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))  // 复制重试值
            return -EFAULT;  // 复制失败
        if (value > 255)  // 最多 255
            return -EINVAL;  // 参数错误
        mutex_lock(&ecl_can_channels_lock);  // 锁住 channel
        channel->max_retries = value;  // 保存重试次数
        mutex_unlock(&ecl_can_channels_lock);  // 解锁
        return 0;  // 成功

    default:  // 未知命令
        return -ENOTTY;  // 返回不支持
    }
}

static const struct file_operations ecl_can_fops = {  // 文件操作表
    .owner = THIS_MODULE,  // 模块引用
    .open = ecl_can_open,  // open
    .release = ecl_can_release,  // release
    .read = ecl_can_read,  // read
    .write = ecl_can_write,  // write
    .poll = ecl_can_poll,  // poll
    .unlocked_ioctl = ecl_can_ioctl,  // ioctl
    .llseek = no_llseek,  // 不可 seek
};

static struct miscdevice ecl_can_misc = {  // misc 设备对象
    .minor = MISC_DYNAMIC_MINOR,  // 动态次设备号
    .name = "ecl_can",  // 设备名
    .fops = &ecl_can_fops,  // 文件操作表
    .mode = 0660,  // 权限 0660
};

static int __init ecl_can_init(void)  // 模块加载函数
{
    int ret;  // 返回值

    if (!ifname || !ifname[0])  // 检查 ifname
        return -EINVAL;  // 参数无效

    if (!max_channels)  // 至少允许一个 channel
        return -EINVAL;  // 参数无效

    ecl_can_channel_count = 0;  // 初始化 channel 计数
    spin_lock_init(&ecl_can_rxq.lock);  // 初始化队列锁
    INIT_WORK(&ecl_can_rx_work, ecl_can_rx_work_handler);  // 初始化工作项

    ecl_can_rx_wq = create_singlethread_workqueue("ecl_can");  // 创建工作队列
    if (!ecl_can_rx_wq)  // 创建失败
        return -ENOMEM;  // 返回内存错误

    ret = misc_register(&ecl_can_misc);  // 注册 misc 设备
    if (ret)  // 注册失败
    {
        pr_err("ecl_can: failed to register misc device: %d\n", ret);  // 打印错误
        goto err_destroy_wq;  // 跳转清理
    }

    ret = register_netdevice_notifier(&ecl_can_netdev_nb);  // 注册网络设备 notifier
    if (ret)  // 注册失败
    {
        pr_err("ecl_can: failed to register netdevice notifier: %d\n", ret);  // 打印错误
        goto err_misc;  // 跳转清理
    }

    mutex_lock(&ecl_can_netdev_lock);  // 锁住接口绑定
    ret = ecl_can_attach_by_name();  // 尝试按名字绑定
    mutex_unlock(&ecl_can_netdev_lock);  // 解锁
    if (ret == -ENODEV || ret == -ENETDOWN)  // 接口未就绪
        pr_info("ecl_can: loaded, /dev/ecl_can ready, waiting for %s up\n",  // 打印等待信息
                ifname);  // 接口名
    else if (ret)  // 其他错误
        pr_err("ecl_can: loaded, /dev/ecl_can ready, attach failed: %d\n", ret);  // 打印绑定失败
    else  // 绑定成功
        pr_info("ecl_can: loaded, /dev/ecl_can ready\n");  // 打印加载成功

    return 0;  // 返回成功

err_misc:  // 清理 misc
    misc_deregister(&ecl_can_misc);  // 注销 misc
err_destroy_wq:  // 清理工作队列
    destroy_workqueue(ecl_can_rx_wq);  // 销毁工作队列
    return ret;  // 返回错误
}

static void __exit ecl_can_exit(void)  // 模块卸载函数
{
    misc_deregister(&ecl_can_misc);  // 注销 misc
    unregister_netdevice_notifier(&ecl_can_netdev_nb);  // 注销网络 notifier

    mutex_lock(&ecl_can_netdev_lock);  // 锁住接口绑定
    ecl_can_detach();  // 解绑 CAN 接口
    mutex_unlock(&ecl_can_netdev_lock);  // 解锁

    rcu_barrier();  // 等待 RCU 回调
    flush_workqueue(ecl_can_rx_wq);  // 刷完工作队列
    destroy_workqueue(ecl_can_rx_wq);  // 销毁工作队列

    pr_info("ecl_can: unloaded\n");  // 打印卸载日志
}

module_init(ecl_can_init);  // 模块入口
module_exit(ecl_can_exit);  // 模块出口

MODULE_LICENSE("GPL");  // GPL 许可证
MODULE_AUTHOR("Healer");  // 作者
MODULE_DESCRIPTION("ECL-Gateway CAN multi-frame transport");  // 模块描述
