#ifndef WAV_LAYOUT_H
#define WAV_LAYOUT_H
#include <stdio.h> /* 只读解析已打开的普通文件流。 */
#include <stdint.h> /* WAV 数据长度来自无符号 32 位字段。 */
/* 作用  在 RIFF/WAVE 文件中定位受支持的 PCM 数据块。
 * 输入  可定位的已打开文件流、偏移及字节数输出地址。
 * 输出  成功填入 PCM 起点和长度返回 0，结构、格式或读取有误返回 -1。 */
int wav_layout(FILE *file,long *offset,uint32_t *length); /* 校验完整 RIFF 并返回单声道 16 kHz PCM16 的数据区。 */
#endif
