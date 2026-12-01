#include <ctype.h> /* isxdigit ���ʮ�����Ƶ�ַ�ַ��� */
#include <string.h> /* strlen/strcmp ���ڹ̶���ʽ������ */
#include <opus/opus.h> /* Opus �����ӿ�У�������Ͱ�ʱ���� */
#include "protocol.h" /* ��ģ���Э�鳣���������� */

int protocol_address_valid(const char *address)
{
    size_t i; /* ��ǰ���ĵ�ַ�ַ��±ꡣ */

    if (NULL == address || 17 != strlen(address)) /* ��ַ����Ϊ������λʮ�����ơ� */
        return 0; /* ��ʽ����ʱ�ܾ����ӡ� */
    for (i = 0; i < 17; i++) { /* ���ַ���飬������·����հ��ַ��� */
        if (2 == i % 3) { /* ÿ�����ķָ�λ�ñ�����ð�š� */
            if (':' != address[i]) /* �ָ��ַ������ϸ�ʽ�� */
                return 0; /* ���ظ�ʽ��Ч�� */
        } else if (!isxdigit((unsigned char)address[i])) { /* ����λ�ñ�����ʮ���������֡� */
            return 0; /* ���ظ�ʽ��Ч�� */
        }
    }
    return 1; /* ����λ�þ�ͨ����顣 */
}

int protocol_control(const char *text, uint8_t *command)
{
    if (!strcmp(text, "start")) /* start ��Ӧ�̼��ֶ�¼������ */
        *command = 0x30; /* ֻ����ʵ��Э���ֽڣ��������ַ����� */
    else if (!strcmp(text, "stop")) /* stop ��Ӧ��ȫֹͣ���� */
        *command = 0x31; /* ����ɹ��Բ������豸�Ѿ�������ɡ� */
    else if (!strcmp(text, "auto")) /* auto �ָ��Զ�����ģʽ�� */
        *command = 0x34; /* �Զ�ģʽ�����۾�������Чģ�塣 */
    else if (!strcmp(text, "standby")) /* standby ����ͨѶ������ */
        *command = 0x35; /* �������������Ϊ���˯�ߡ� */
    else /* �����ı�������֧�ֵĿ��Ʋ����� */
        return -1; /* ����Ĭ���ͼ��ݻ�δ֪��� */
    return 0; /* �������Ѿ��ɹ�ӳ�䡣 */
}

int protocol_audio(const uint8_t *data, size_t size, uint16_t *sequence)
{
    int samples; /* Opus ���� 16kHz �µ��������� */

    if (4 > size || AUDIO_PACKET_MAX < size || 0 != data[2]) /* У������͵�ǰ�̶���Ƭ�š� */
        return -1; /* ������֪ͨ���ܽ�����롣 */
    if (1 != opus_packet_get_nb_channels(data + 3)) /* �̼�Ӧ��������� Opus�� */
        return -1; /* �����Ի������������Э�顣 */
    samples = opus_packet_get_nb_samples(data + 3, (opus_int32)(size - 3), AUDIO_RATE); /* ��ѯʱ����������������� */
    if (AUDIO_SAMPLES != samples) /* ÿ��֪ͨ����ǡ�ö�Ӧ 20ms�� */
        return -1; /* ����ʽ��Ч��ʱ������ʱ�ܾ��� */
    *sequence = (uint16_t)(data[0] | ((uint16_t)data[1] << 8)); /* ��С�˷�ʽ��װ 16 λ���š� */
    return 0; /* �ṹ���ɹ����������Կ��ܷ����𻵡� */
}

enum sequence_result protocol_sequence(uint16_t previous, uint16_t current, unsigned int *missing)
{
    uint16_t delta = (uint16_t)(current - previous); /* �޷��Ų�ֵ��Ȼ�������Ż��ơ� */

    *missing = 0; /* Ĭ��û�п�������ȱ���� */
    if (1 == delta) /* ����ǰ�����������ơ� */
        return SEQUENCE_NEXT; /* ����ͬһ����Ƭ�Ρ� */
    if (0 == delta) /* ͬһ�������ٴγ��֡� */
        return SEQUENCE_DUPLICATE; /* ��ֹ�ظ���Ƶ�� */
    if (32768 <= delta) /* ��Ȧ���ⰴ����/�������� */
        return SEQUENCE_OLD; /* ���������ӵ����ݽӻص�ǰƬ�Ρ� */
    *missing = delta - 1; /* ��¼������Ч��֮��ȱ�ٵİ����� */
    return SEQUENCE_GAP; /* �ֶκ󱣴浱ǰ�°��� */
}
