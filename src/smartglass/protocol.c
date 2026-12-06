#include <ctype.h> /* isxdigit 检查十六进制地址字符。 */
#include <string.h> /* strlen/strcmp 用于固定格式参数。 */
#include <opus/opus.h> /* Opus 公共接口校验声道和包时长。 */
#include "protocol.h" /* 本模块的协议常量与声明。 */

/* 作用  检查蓝牙地址文本能否作为 CLI 输入。
 * 输入  待校验的地址字符串。
 * 输出  格式符合要求返回 1，否则返回 0。 */
int protocol_address_valid(const char *address)
{
    size_t i; /* 当前检查的地址字符下标。 */

    if (NULL == address || 17 != strlen(address)) /* 地址必须为六组两位十六进制。 */
        return 0; /* 格式错误时拒绝连接。 */
    for (i = 0; i < 17; i++) { /* 逐字符检查，不接受路径或空白字符。 */
        if (2 == i % 3) { /* 每组后面的分隔位置必须是冒号。 */
            if (':' != address[i]) /* 分隔字符不符合格式。 */
                return 0; /* 返回格式无效。 */
        } else if (!isxdigit((unsigned char)address[i])) { /* 其余位置必须是十六进制数字。 */
            return 0; /* 返回格式无效。 */
        }
    }
    return 1; /* 所有位置均通过检查。 */
}

/* 作用  把手动控制指令转换为协议字节。
 * 输入  命令文本 text 及接收字节的地址。
 * 输出  成功填入 command 并返回 0，未知指令返回 -1。 */
int protocol_control(const char *text, uint8_t *command)
{
    if (!strcmp(text, "start")) /* start 对应固件手动录音请求。 */
        *command = 0x30; /* 只发送实际协议字节，不发送字符串。 */
    else if (!strcmp(text, "stop")) /* stop 对应安全停止请求。 */
        *command = 0x31; /* 请求成功仍不代表设备已经保存完成。 */
    else if (!strcmp(text, "auto")) /* auto 恢复自动声纹模式。 */
        *command = 0x34; /* 自动模式依赖眼镜已有有效模板。 */
    else if (!strcmp(text, "standby")) /* standby 请求通讯待机。 */
        *command = 0x35; /* 不将此请求解释为深度睡眠。 */
    else /* 其余文本不是受支持的控制操作。 */
        return -1; /* 不静默发送兼容或未知命令。 */
    return 0; /* 命令名已经成功映射。 */
}

/* 作用  校验音频通知头并读取包序号。
 * 输入  通知字节、总长度以及序号接收地址。
 * 输出  成功返回 0 并填写 sequence，长度或分片头无效返回 -1。 */
int protocol_audio(const uint8_t *data, size_t size, uint16_t *sequence)
{
    int samples; /* Opus 包在 16kHz 下的样本数。 */

    if (4 > size || AUDIO_PACKET_MAX < size || 0 != data[2]) /* 校验包长和当前固定分片号。 */
        return -1; /* 非完整通知不能进入解码。 */
    if (1 != opus_packet_get_nb_channels(data + 3)) /* 固件应输出单声道 Opus。 */
        return -1; /* 不擅自混音或接受其他协议。 */
    samples = opus_packet_get_nb_samples(data + 3, (opus_int32)(size - 3), AUDIO_RATE); /* 查询时长，不分配解码器。 */
    if (AUDIO_SAMPLES != samples) /* 每条通知必须恰好对应 20ms。 */
        return -1; /* 包格式无效或时长不符时拒绝。 */
    *sequence = (uint16_t)(data[0] | ((uint16_t)data[1] << 8)); /* 按小端方式组装 16 位包号。 */
    return 0; /* 结构检查成功，深层解码仍可能发现损坏。 */
}

/* 作用  在 16 位序号回绕时区分顺序、缺包、重复和旧包。
 * 输入  上一包和当前包序号，以及缺包数地址。
 * 输出  返回 sequence_result 分类并填写 missing。 */
enum sequence_result protocol_sequence(uint16_t previous, uint16_t current, unsigned int *missing)
{
    uint16_t delta = (uint16_t)(current - previous); /* 无符号差值自然处理包号回绕。 */

    *missing = 0; /* 默认没有可量化的缺包。 */
    if (1 == delta) /* 正常前进，包括回绕。 */
        return SEQUENCE_NEXT; /* 继续同一连续片段。 */
    if (0 == delta) /* 同一个包号再次出现。 */
        return SEQUENCE_DUPLICATE; /* 防止重复音频。 */
    if (32768 <= delta) /* 半圈以外按过旧/倒序处理。 */
        return SEQUENCE_OLD; /* 不将旧连接的数据接回当前片段。 */
    *missing = delta - 1; /* 记录两次有效包之间缺少的包数。 */
    return SEQUENCE_GAP; /* 分段后保存当前新包。 */
}
