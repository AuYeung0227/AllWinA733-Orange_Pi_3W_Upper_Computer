#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h> /* size_t 表示通知字节数。 */
#include <stdint.h> /* 固定位宽整数对应协议字段。 */

#define GLASS_SERVICE "19b10000-e8f2-537e-4f6c-d104768a1214" /* 眼镜自定义服务。 */
#define GLASS_AUDIO "19b10001-e8f2-537e-4f6c-d104768a1214" /* Opus 通知特征。 */
#define GLASS_CODEC "19b10002-e8f2-537e-4f6c-d104768a1214" /* 编码类型特征。 */
#define GLASS_CONTROL "19b10003-e8f2-537e-4f6c-d104768a1214" /* 单字节控制特征。 */
#define GLASS_SYNC "19b10004-e8f2-537e-4f6c-d104768a1214" /* 当前 OMI 固件的加密采集状态特征。 */
#define AUDIO_PACKET_MAX 163 /* 三字节头加最多 160 字节 Opus。 */
#define AUDIO_RATE 16000 /* 解码采样率，单位 Hz。 */
#define AUDIO_SAMPLES 320 /* 每包 20ms 对应的单声道样本数。 */
#define AUDIO_MTU_MIN 166 /* ATT 头三字节加最大通知长度。 */

enum sequence_result {
    SEQUENCE_NEXT, /* 正常前进一个包，也包括 65535 到 0。 */
    SEQUENCE_GAP, /* 向前跳号，需要分段并记录缺失。 */
    SEQUENCE_DUPLICATE, /* 重复包，不能再次写入音频。 */
    SEQUENCE_OLD /* 倒序或过旧包，不能拼回当前片段。 */
};

int protocol_address_valid(const char *address); /* 校验命令行地址，避免构造错误对象路径。 */
int protocol_control(const char *text, uint8_t *command); /* 将明确的操作名转换为协议字节。 */
int protocol_audio(const uint8_t *data, size_t size, uint16_t *sequence); /* 校验完整通知。 */
enum sequence_result protocol_sequence(uint16_t previous, uint16_t current, unsigned int *missing); /* 判断包序。 */

#endif
