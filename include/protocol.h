#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h> /* size_t ��ʾ֪ͨ�ֽ����� */
#include <stdint.h> /* �̶�λ��������ӦЭ���ֶΡ� */

#define GLASS_SERVICE "19b10000-e8f2-537e-4f6c-d104768a1214" /* �۾��Զ������ */
#define GLASS_AUDIO "19b10001-e8f2-537e-4f6c-d104768a1214" /* Opus ֪ͨ������ */
#define GLASS_CODEC "19b10002-e8f2-537e-4f6c-d104768a1214" /* �������������� */
#define GLASS_CONTROL "19b10003-e8f2-537e-4f6c-d104768a1214" /* ���ֽڿ��������� */
#define AUDIO_PACKET_MAX 163 /* ���ֽ�ͷ����� 160 �ֽ� Opus�� */
#define AUDIO_RATE 16000 /* ��������ʣ���λ Hz�� */
#define AUDIO_SAMPLES 320 /* ÿ�� 20ms ��Ӧ�ĵ������������� */
#define AUDIO_MTU_MIN 166 /* ATT ͷ���ֽڼ����֪ͨ���ȡ� */

enum sequence_result {
    SEQUENCE_NEXT, /* ����ǰ��һ������Ҳ���� 65535 �� 0�� */
    SEQUENCE_GAP, /* ��ǰ���ţ���Ҫ�ֶβ���¼ȱʧ�� */
    SEQUENCE_DUPLICATE, /* �ظ����������ٴ�д����Ƶ�� */
    SEQUENCE_OLD /* �������ɰ�������ƴ�ص�ǰƬ�Ρ� */
};

int protocol_address_valid(const char *address); /* У�������е�ַ�����⹹��������·���� */
int protocol_control(const char *text, uint8_t *command); /* ����ȷ�Ĳ�����ת��ΪЭ���ֽڡ� */
int protocol_audio(const uint8_t *data, size_t size, uint16_t *sequence); /* У������֪ͨ�� */
enum sequence_result protocol_sequence(uint16_t previous, uint16_t current, unsigned int *missing); /* �жϰ��� */

#endif
