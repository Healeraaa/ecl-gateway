#ifndef _ECL_CAN_CODEC_H  // 头文件保护
#define _ECL_CAN_CODEC_H  // 头文件保护

#include <linux/types.h>  // 固定宽度类型
#include <linux/can.h>  // CAN 帧标志

#include "ecl_can_uapi.h"  // 共享通道和长度常量

#define ECL_CAN_BASE_ID 0x600  // CAN ID 基址
#define ECL_CAN_MAX_PAYLOAD 16384  // 最大 payload

#define ECL_CAN_TYPE_FIRST 0x10  // FIRST 帧类型
#define ECL_CAN_TYPE_CONT 0x20  // CONT 帧类型
#define ECL_CAN_TYPE_CTS 0x81  // CTS 控制帧类型
#define ECL_CAN_TYPE_ACK 0x82  // ACK 控制帧类型
#define ECL_CAN_TYPE_NACK 0x83  // NACK 控制帧类型
#define ECL_CAN_TYPE_ABORT 0x84  // ABORT 控制帧类型

#define ECL_CAN_DIR_HOST_TO_NODE 0  // host→node 方向
#define ECL_CAN_DIR_NODE_TO_HOST 1  // node→host 方向

#define ECL_CAN_ERR_TIMEOUT 1  // 超时
#define ECL_CAN_ERR_SEQUENCE 2  // 序号错误
#define ECL_CAN_ERR_LENGTH 3  // 长度错误
#define ECL_CAN_ERR_BUSY 4  // 接收方忙
#define ECL_CAN_ERR_ABORTED 5  // 被中止
#define ECL_CAN_ERR_NOT_READY 6  // 接收方未就绪

enum ecl_can_decode_result  // 解码结果
{
    ECL_CAN_DECODE_OK = 0,  // 成功
    ECL_CAN_DECODE_BAD_CHANNEL,  // 非法 channel/ID
    ECL_CAN_DECODE_BAD_FRAME,  // 非法帧结构
    ECL_CAN_DECODE_BAD_LENGTH,  // 非法长度/DLC
    ECL_CAN_DECODE_BAD_SEQUENCE,  // 非法序号
};

struct ecl_can_decoded_frame  // 解码后的帧信息
{
    __u8 type;  // 帧类型
    __u8 node;  // 节点号
    __u8 session;  // 会话号
    __u8 direction;  // 方向
    __u8 seq;  // 数据帧 seq
    __u8 next_seq;  // 控制帧 next_seq
    __u8 window;  // 控制帧窗口
    __u8 status;  // 控制帧状态
    __u8 payload_len;  // payload 有效长度
    __u8 payload[6];  // payload 数据
    __u16 total_len;  // FIRST 总长度
};

static inline int ecl_can_build_can_id(__u8 node, __u8 session, __u8 direction,  // 按 node/session/方向生成 ID
                                       __u32 *can_id)
{
    if (!can_id || node >= ECL_CAN_MAX_NODES ||  // 校验参数范围
        session >= ECL_CAN_MAX_SESSIONS ||
        (direction != ECL_CAN_DIR_HOST_TO_NODE &&
         direction != ECL_CAN_DIR_NODE_TO_HOST))
        return -1;  // 参数非法

    *can_id = ECL_CAN_BASE_ID + (node << 4) + (session << 1) + direction;  // 按协议拼 11 位 ID
    return 0;  // 构造成功
}

static inline int ecl_can_parse_can_id(__u32 can_id, __u8 *node,  // 从 CAN ID 解析节点/会话/方向
                                       __u8 *session, __u8 *direction)
{
    __u32 offset;  // ID 偏移量

    if (!node || !session || !direction)  // 空指针检查
        return -1;  // 参数非法

    if (can_id & (CAN_EFF_FLAG | CAN_RTR_FLAG | CAN_ERR_FLAG))  // 拒绝扩展帧/远程帧/错误帧
        return -1;  // 非标准数据帧

    if (can_id < ECL_CAN_BASE_ID || can_id > 0x6FF)  // 只接受 0x600..0x6FF
        return -1;  // ID 越界

    offset = can_id - ECL_CAN_BASE_ID;  // 去掉基址
    *node = (__u8)(offset >> 4);  // 高 4 位是节点
    *session = (__u8)((offset >> 1) & 0x07);  // 中间 3 位是会话
    *direction = (__u8)(offset & 0x01);  // 最低位是方向
    return 0;  // 解析成功
}

static inline int ecl_can_build_first(__u8 data[8], __u16 total_len,  // 构造 FIRST 帧
                                      const __u8 *payload, __u32 payload_len)
{
    __u32 expected;  // 期望的前 4 字节数据长度
    int i;  // 循环变量

    if (!data || !payload || total_len < 1 ||  // 校验数据和长度
        total_len > ECL_CAN_MAX_PAYLOAD)
        return -1;  // 参数非法

    expected = total_len < 4 ? total_len : 4;  // 单帧带实际长度，多帧固定 4 字节
    if (payload_len != expected)  // 前 4 字节数量不匹配
        return -1;  // 参数非法

    data[0] = ECL_CAN_TYPE_FIRST;  // FIRST 标志
    data[1] = 0;  // FIRST 的 seq 必须为 0
    data[2] = (__u8)(total_len >> 8);  // 长度高字节
    data[3] = (__u8)(total_len & 0xFF);  // 长度低字节
    for (i = 0; i < 4; i++)  // 写入前 4 字节 payload
        data[4 + i] = i < (int)payload_len ? payload[i] : 0;  // 不足补 0

    return 0;  // 构造成功
}

static inline int ecl_can_build_cont(__u8 data[8], __u8 seq,  // 构造 CONT 帧
                                     const __u8 *chunk, __u32 chunk_len)
{
    int i;  // 循环变量

    if (!data || !chunk || chunk_len < 1 || chunk_len > 6)  // 校验 payload 长度
        return -1;  // 参数非法

    data[0] = ECL_CAN_TYPE_CONT;  // CONT 标志
    data[1] = seq;  // 写入 seq
    for (i = 0; i < 6; i++)  // 写入最多 6 字节 payload
        data[2 + i] = i < (int)chunk_len ? chunk[i] : 0;  // 不足补 0

    return 0;  // 构造成功
}

static inline int ecl_can_build_ctrl(__u8 data[8], __u8 type, __u8 next_seq,  // 构造控制帧
                                     __u8 window, __u8 status)
{
    if (!data)  // 空指针检查
        return -1;  // 参数非法

    switch (type)  // 按控制类型校验
    {
    case ECL_CAN_TYPE_CTS:  // CTS
    case ECL_CAN_TYPE_ACK:  // ACK
        if (window < 1 || window > 8 || status != 0)  // CTS/ACK 窗口 1..8 且 status 为 0
            return -1;  // 参数非法
        break;  // 结束 CTS/ACK 分支

    case ECL_CAN_TYPE_NACK:  // NACK
        if (window < 1 || window > 8)  // NACK 窗口 1..8
            return -1;  // 参数非法
        break;  // 结束 NACK 分支

    case ECL_CAN_TYPE_ABORT:  // ABORT
        if (next_seq != 0 || window != 0)  // ABORT 的 next_seq 和 window 必须为 0
            return -1;  // 参数非法
        break;  // 结束 ABORT 分支

    default:  // 未知控制帧类型
        return -1;  // 参数非法
    }

    data[0] = type;  // 写入类型
    data[1] = next_seq;  // 写入 next_seq
    data[2] = window;  // 写入 window
    data[3] = status;  // 写入 status
    data[4] = 0;  // 保留字节清零
    data[5] = 0;  // 保留字节清零
    data[6] = 0;  // 保留字节清零
    data[7] = 0;  // 保留字节清零

    return 0;  // 构造成功
}

static inline enum ecl_can_decode_result  // 解码一帧 CAN 帧
ecl_can_decode_frame(__u32 can_id, const __u8 *data, __u8 dlc,
                     struct ecl_can_decoded_frame *out)
{
    __u8 node;  // 临时节点号
    __u8 session;  // 临时会话号
    __u8 direction;  // 临时方向
    __u8 type;  // 临时帧类型
    __u16 total_len;  // 临时总长度

    if (!data || !out)  // 空指针检查
        return ECL_CAN_DECODE_BAD_FRAME;  // 参数非法

    *out = (struct ecl_can_decoded_frame){0};  // 先清零输出结构

    if (ecl_can_parse_can_id(can_id, &node, &session, &direction) < 0)  // 解析 CAN ID
        return ECL_CAN_DECODE_BAD_CHANNEL;  // 非法 channel/ID

    out->node = node;  // 保存节点
    out->session = session;  // 保存会话
    out->direction = direction;  // 保存方向

    if (dlc != 8)  // DLC 必须为 8
        return ECL_CAN_DECODE_BAD_LENGTH;  // 长度错误

    type = data[0];  // 首字节是帧类型

    switch (type)  // 按首字节分支
    {
    case ECL_CAN_TYPE_FIRST:  // FIRST
        out->type = ECL_CAN_TYPE_FIRST;  // 设置类型
        out->seq = data[1];  // 读取 seq
        total_len = ((__u16)data[2] << 8) | data[3];  // 大端读取总长度
        out->total_len = total_len;  // 保存总长度
        out->payload_len = 4;  // FIRST 固定带 4 字节数据
        out->payload[0] = data[4];  // 写入 payload 字节 0
        out->payload[1] = data[5];  // 写入 payload 字节 1
        out->payload[2] = data[6];  // 写入 payload 字节 2
        out->payload[3] = data[7];  // 写入 payload 字节 3

        if (total_len < 1 || total_len > ECL_CAN_MAX_PAYLOAD)  // 校验总长度
            return ECL_CAN_DECODE_BAD_LENGTH;  // 长度错误

        if (out->seq != 0)  // FIRST seq 必须为 0
            return ECL_CAN_DECODE_BAD_SEQUENCE;  // 序号错误

        return ECL_CAN_DECODE_OK;  // 有效帧

    case ECL_CAN_TYPE_CONT:  // CONT
        out->type = ECL_CAN_TYPE_CONT;  // 设置类型
        out->seq = data[1];  // 读取 seq
        out->payload_len = 6;  // CONT 固定带 6 字节数据
        out->payload[0] = data[2];  // 写入 payload 字节 0
        out->payload[1] = data[3];  // 写入 payload 字节 1
        out->payload[2] = data[4];  // 写入 payload 字节 2
        out->payload[3] = data[5];  // 写入 payload 字节 3
        out->payload[4] = data[6];  // 写入 payload 字节 4
        out->payload[5] = data[7];  // 写入 payload 字节 5
        return ECL_CAN_DECODE_OK;  // 有效帧

    case ECL_CAN_TYPE_CTS:  // CTS
    case ECL_CAN_TYPE_ACK:  // ACK
        out->type = type;  // 设置类型
        out->next_seq = data[1];  // 读取 next_seq
        out->window = data[2];  // 读取窗口
        out->status = data[3];  // 读取状态

        if (out->window < 1 || out->window > 8 || out->status != 0)  // 校验窗口和状态
            return ECL_CAN_DECODE_BAD_FRAME;  // 帧错误

        return ECL_CAN_DECODE_OK;  // 有效帧

    case ECL_CAN_TYPE_NACK:  // NACK
        out->type = ECL_CAN_TYPE_NACK;  // 设置类型
        out->next_seq = data[1];  // 读取 next_seq
        out->window = data[2];  // 读取窗口
        out->status = data[3];  // 读取状态

        if (out->window < 1 || out->window > 8)  // 校验 NACK 窗口
            return ECL_CAN_DECODE_BAD_FRAME;  // 帧错误

        return ECL_CAN_DECODE_OK;  // 有效帧

    case ECL_CAN_TYPE_ABORT:  // ABORT
        out->type = ECL_CAN_TYPE_ABORT;  // 设置类型
        out->next_seq = data[1];  // 读取 next_seq
        out->window = data[2];  // 读取窗口
        out->status = data[3];  // 读取状态

        if (out->next_seq != 0 || out->window != 0)  // 校验 ABORT 字段
            return ECL_CAN_DECODE_BAD_FRAME;  // 帧错误

        return ECL_CAN_DECODE_OK;  // 有效帧

    default:  // 未知类型
        return ECL_CAN_DECODE_BAD_FRAME;  // 帧错误
    }
}

#endif /* _ECL_CAN_CODEC_H */  // 头文件结束
