#ifndef RECORDING_H
#define RECORDING_H

#include <stddef.h> /* size_t ��ʾ���Ƶ��������� */
#include <stdint.h> /* ʱ�����֪ͨʹ�ù̶�λ�����͡� */

struct recording; /* ״ֻ̬�� recording.c ���壬�ļ���д���̶߳�ռ�� */

int64_t recording_clock_ms(int realtime); /* realtime=0 Ϊ����ʱ�ӣ�1 Ϊ����ʱ�ӡ� */
int recording_start(struct recording **result, const char *root); /* �����н���к�д���̡߳� */
int recording_post(struct recording *recording, const uint8_t *data, size_t size, int64_t mono_ms, int64_t real_ms); /* ֻ��������֪ͨ�� */
int recording_failed(struct recording *recording); /* �ڻ��Ᵽ���²�ѯ��̨ʧ��״̬�� */
int recording_stop(struct recording *recording, const char *reason, int incomplete); /* ֹͣ���պ��ſն��в�������Դ�� */

#endif
