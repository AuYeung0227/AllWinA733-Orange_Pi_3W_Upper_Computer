#ifndef WAV_LAYOUT_H
#define WAV_LAYOUT_H
#include <stdio.h> /* 只读解析已打开的普通文件流。 */
#include <stdint.h> /* WAV 数据长度来自无符号 32 位字段。 */
int wav_layout(FILE *file,long *offset,uint32_t *length); /* 校验完整 RIFF 并返回单声道 16 kHz PCM16 的数据区。 */
#endif
