#include <stdio.h>  // printf 声明
#include <string.h>  // memset/memcmp 声明

#include "ecl_can_codec.h"  // 编解码接口

static int failures;  // 失败计数

static void check(int condition, const char *name)  // 断言辅助函数
{
    if (condition)  // 条件成立
    {
        printf("ok: %s\n", name);  // 打印通过
    }
    else  // 条件不成立
    {
        printf("FAIL: %s\n", name);  // 打印失败
        failures++;  // 失败计数加一
    }  // 结束 else
}  // 结束辅助函数

int main(void)  // 测试入口
{
    __u32 can_id;  // CAN ID
    __u8 node;  // 解析出的节点
    __u8 session;  // 解析出的会话
    __u8 direction;  // 解析出的方向
    __u8 data[8];  // 临时 8 字节数据
    __u8 payload[4] = {0x01, 0x02, 0x03, 0x04};  // 测试用前 4 字节 payload
    __u8 chunk[6] = {0x05, 0x06, 0x07, 0x08, 0x09, 0x0A};  // 测试用 CONT 数据
    struct ecl_can_decoded_frame decoded;  // 解码结果结构
    enum ecl_can_decode_result result;  // 解码返回码

    check(ecl_can_build_can_id(1, 3, 1, &can_id) == 0 && can_id == 0x617,  // 构造 node1/session3/dir1 的 ID
          "build CAN ID");  // 检查构造结果
    check(ecl_can_parse_can_id(0x617, &node, &session, &direction) == 0 &&  // 解析刚构造的 ID
          node == 1 && session == 3 && direction == 1,  // 检查节点/会话/方向
          "parse CAN ID");  // 检查解析结果
    check(ecl_can_parse_can_id(0x5FF, &node, &session, &direction) != 0,  // 小于 0x600 的 ID
          "reject CAN ID below 0x600");  // 应拒绝
    check(ecl_can_parse_can_id(0x700, &node, &session, &direction) != 0,  // 大于 0x6FF 的 ID
          "reject CAN ID above 0x6FF");  // 应拒绝
    check(ecl_can_parse_can_id(CAN_EFF_FLAG | 0x601, &node, &session,  // 带扩展帧标志的 ID
                               &direction) != 0,  // 应拒绝
          "reject CAN flags in ID");  // 检查 CAN flags

    memset(data, 0xAA, sizeof(data));  // 先填满临时数据
    check(ecl_can_build_first(data, 10, payload, 4) == 0 &&  // 构造 total_len=10 的 FIRST
          data[0] == ECL_CAN_TYPE_FIRST && data[1] == 0 &&  // 检查标志和 seq
          data[2] == 0 && data[3] == 10 &&  // 检查长度字段
          memcmp(data + 4, payload, 4) == 0,  // 检查前 4 字节 payload
          "encode FIRST");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 FIRST
    check(result == ECL_CAN_DECODE_OK &&  // 检查解码类型和字段
          decoded.type == ECL_CAN_TYPE_FIRST &&  // 检查节点/会话
          decoded.node == 1 && decoded.session == 3 &&  // 检查方向/seq
          decoded.direction == 1 && decoded.seq == 0 &&  // 检查长度/payload 长度
          decoded.total_len == 10 && decoded.payload_len == 4 &&  // 检查 payload 内容
          memcmp(decoded.payload, payload, 4) == 0,  // 检查解码结果
          "decode FIRST");  // 检查 FIRST 解码

    check(ecl_can_build_cont(data, 1, chunk, 6) == 0 &&  // 构造 CONT
          data[0] == ECL_CAN_TYPE_CONT && data[1] == 1 &&  // 检查标志和 seq
          memcmp(data + 2, chunk, 6) == 0,  // 检查 6 字节 payload
          "encode CONT");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 CONT
    check(result == ECL_CAN_DECODE_OK &&  // 检查解码类型
          decoded.type == ECL_CAN_TYPE_CONT &&  // 检查 seq 和 payload 长度
          decoded.seq == 1 && decoded.payload_len == 6 &&  // 检查 payload 内容
          memcmp(decoded.payload, chunk, 6) == 0,  // 检查解码结果
          "decode CONT");  // 检查 CONT 解码

    check(ecl_can_build_ctrl(data, ECL_CAN_TYPE_CTS, 1, 4, 0) == 0,  // 构造 CTS
          "encode CTS");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 CTS
    check(result == ECL_CAN_DECODE_OK &&  // 检查 CTS 类型
          decoded.type == ECL_CAN_TYPE_CTS &&  // 检查 next_seq/window
          decoded.next_seq == 1 && decoded.window == 4 &&  // 检查 status
          decoded.status == 0,  // 检查解码结果
          "decode CTS");  // 检查 CTS 解码

    check(ecl_can_build_ctrl(data, ECL_CAN_TYPE_ACK, 2, 4, 0) == 0,  // 构造 ACK
          "encode ACK");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 ACK
    check(result == ECL_CAN_DECODE_OK &&  // 检查 ACK 类型
          decoded.type == ECL_CAN_TYPE_ACK &&  // 检查 next_seq/window
          decoded.next_seq == 2 && decoded.window == 4,  // 检查解码结果
          "decode ACK");  // 检查 ACK 解码

    check(ecl_can_build_ctrl(data, ECL_CAN_TYPE_NACK, 2, 4, 2) == 0,  // 构造 NACK
          "encode NACK");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 NACK
    check(result == ECL_CAN_DECODE_OK &&  // 检查 NACK 类型
          decoded.type == ECL_CAN_TYPE_NACK &&  // 检查 next_seq/window
          decoded.next_seq == 2 && decoded.window == 4 &&  // 检查 status
          decoded.status == 2,  // 检查解码结果
          "decode NACK");  // 检查 NACK 解码

    check(ecl_can_build_ctrl(data, ECL_CAN_TYPE_ABORT, 0, 0, 5) == 0,  // 构造 ABORT
          "encode ABORT");  // 检查编码结果
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 ABORT
    check(result == ECL_CAN_DECODE_OK &&  // 检查 ABORT 类型
          decoded.type == ECL_CAN_TYPE_ABORT &&  // 检查 next_seq/window
          decoded.next_seq == 0 && decoded.window == 0 &&  // 检查 status
          decoded.status == 5,  // 检查解码结果
          "decode ABORT");  // 检查 ABORT 解码

    check(ecl_can_build_first(data, 3, payload, 3) == 0 &&  // 构造 total_len=3 的短帧
          ecl_can_decode_frame(0x617, data, 8, &decoded) ==  // 解码短帧
              ECL_CAN_DECODE_OK &&  // 检查解码成功
          decoded.total_len == 3 && decoded.payload_len == 4 &&  // 检查总长度和 payload 长度
          decoded.payload[2] == 0x03 && decoded.payload[3] == 0,  // 检查补零结果
          "short FIRST padding");  // 检查短帧解码

    data[0] = ECL_CAN_TYPE_FIRST;  // 设置 FIRST 类型
    data[1] = 0;  // 设置 seq 0
    data[2] = 0;  // 设置长度高字节
    data[3] = 10;  // 设置长度低字节
    result = ecl_can_decode_frame(0x617, data, 7, &decoded);  // DLC=7 应失败
    check(result == ECL_CAN_DECODE_BAD_LENGTH, "reject DLC != 8");  // 检查长度错误

    data[0] = 0x30;  // 未知帧类型
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码未知类型
    check(result == ECL_CAN_DECODE_BAD_FRAME, "reject unknown frame type");  // 检查帧错误

    data[0] = ECL_CAN_TYPE_FIRST;  // 设置 FIRST 类型
    data[1] = 0;  // 设置 seq 0
    data[2] = 0;  // 设置长度高字节
    data[3] = 0;  // 设置长度低字节 0
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 total_len=0
    check(result == ECL_CAN_DECODE_BAD_LENGTH, "reject total_len 0");  // 检查长度错误

    data[2] = 0x40;  // 设置总长度 = 0x4001
    data[3] = 0x01;  // 设置低字节
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码 total_len=16385
    check(result == ECL_CAN_DECODE_BAD_LENGTH, "reject total_len 16385");  // 检查长度错误

    data[2] = 0;  // 设置长度高字节
    data[3] = 10;  // 设置长度低字节 10
    data[1] = 1;  // 设置 seq=1
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码错误 seq
    check(result == ECL_CAN_DECODE_BAD_SEQUENCE, "reject FIRST seq != 0");  // 检查序号错误

    data[0] = ECL_CAN_TYPE_CTS;  // 设置 CTS 类型
    data[1] = 1;  // 设置 next_seq
    data[2] = 4;  // 设置 window
    data[3] = 1;  // 设置 status=1
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码非法 CTS
    check(result == ECL_CAN_DECODE_BAD_FRAME, "reject CTS status != 0");  // 检查帧错误

    data[2] = 0;  // 设置 window=0
    data[3] = 0;  // 设置 status=0
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码非法 CTS
    check(result == ECL_CAN_DECODE_BAD_FRAME, "reject CTS window 0");  // 检查帧错误

    data[0] = ECL_CAN_TYPE_NACK;  // 设置 NACK 类型
    data[1] = 2;  // 设置 next_seq
    data[2] = 9;  // 设置 window=9
    data[3] = 2;  // 设置 status
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码非法 NACK
    check(result == ECL_CAN_DECODE_BAD_FRAME, "reject NACK window 9");  // 检查帧错误

    data[0] = ECL_CAN_TYPE_ABORT;  // 设置 ABORT 类型
    data[1] = 1;  // 设置 next_seq=1
    data[2] = 0;  // 设置 window=0
    data[3] = 1;  // 设置 status
    result = ecl_can_decode_frame(0x617, data, 8, &decoded);  // 解码非法 ABORT
    check(result == ECL_CAN_DECODE_BAD_FRAME, "reject ABORT nonzero seq");  // 检查帧错误

    check(ecl_can_build_first(data, 0, payload, 0) != 0,  // 构造 total_len=0 的 FIRST
          "build FIRST rejects length 0");  // 应拒绝
    check(ecl_can_build_cont(data, 1, chunk, 0) != 0,  // 构造空 CONT
          "build CONT rejects empty chunk");  // 应拒绝
    check(ecl_can_build_ctrl(data, ECL_CAN_TYPE_ACK, 1, 9, 0) != 0,  // 构造 window=9 的 ACK
          "build ACK rejects window 9");  // 应拒绝
    check(ecl_can_build_can_id(16, 0, 0, &can_id) != 0,  // 构造 node=16 的 ID
          "build CAN ID rejects node 16");  // 应拒绝

    if (failures)  // 有失败项
    {
        printf("FAIL: %d codec checks failed\n", failures);  // 打印失败总数
        return 1;  // 返回失败
    }

    printf("PASS: all codec checks\n");  // 全部通过
    return 0;  // 返回成功
}
